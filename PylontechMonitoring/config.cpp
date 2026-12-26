#include "config.h"
#include "py_log.h"
#include <ArduinoJson.h>
#include <FS.h>
#include <SPIFFS.h>



AppConfig config;


static const size_t CHUNK_SIZE = 1500;

HealthStatus health;
std::mutex healthMutex;
// Keeps saving and wiping the stored history apart; both write to NVS, so they
// must not hold healthMutex meanwhile. Always taken before healthMutex.
static std::mutex healthStoreMutex;

// Per-module cell "today" extremes (web Health + TFT CELLS screen)
CellDayStats cellDayStats[MAX_MODULES + 1];

// SD Card configuration instance
AppConfig::SdCardConfig sdCardConfig;


// ----------------------------------------------------
//  Long texts in NVS, split into chunks
//
//  The text lives in "<prefix>_<n>", as in every earlier firmware. A save first
//  writes a complete copy to "<prefix>b_<n>", marks it with "<prefix>_new", and
//  only then rewrites the text from it. After a power cut the marked copy is the
//  valid one and the next load or save finishes the job.
// ----------------------------------------------------
static const int MAX_CHUNKS = 50;

static String chunkKey(const char* prefix, bool copy, int index) {
    return String(prefix) + (copy ? "b_" : "_") + String(index);
}

static String readChunks(Preferences& p, const char* prefix, bool copy) {
    String text;
    for (int i = 0; i < MAX_CHUNKS; i++) {
        String key = chunkKey(prefix, copy, i);
        if (!p.isKey(key.c_str())) break;
        text += p.getString(key.c_str(), "");
    }
    return text;
}

static bool writeChunk(Preferences& p, const char* prefix, bool copy, int index, const String& part) {
    return part.length() > 0 &&
           p.putString(chunkKey(prefix, copy, index).c_str(), part) == part.length();
}

static void removeChunks(Preferences& p, const char* prefix, bool copy) {
    for (int i = 0; i < MAX_CHUNKS; i++) {
        String key = chunkKey(prefix, copy, i);
        if (p.isKey(key.c_str())) p.remove(key.c_str());
    }
}

// Rewrite the text from a marked copy, then drop the copy. Returns false when the
// copy has to stay as the valid text. Does nothing after a normal save.
static bool finishChunkedSave(Preferences& p, const char* prefix) {
    String marker = String(prefix) + "_new";

    if (p.isKey(marker.c_str())) {
        removeChunks(p, prefix, false);
        for (int i = 0; i < MAX_CHUNKS; i++) {
            String key = chunkKey(prefix, true, i);
            if (!p.isKey(key.c_str())) break;
            if (!writeChunk(p, prefix, false, i, p.getString(key.c_str(), ""))) {
                removeChunks(p, prefix, false);   // no truncated text, no wasted space
                return false;
            }
        }
        p.remove(marker.c_str());
        if (p.isKey(marker.c_str())) return false;
    }

    removeChunks(p, prefix, true);
    return true;
}

void AppConfig::saveJsonChunked(const char* ns, const char* prefix, const String& json) {
    Preferences p;
    p.begin(ns, false);

    // Normally the text is valid and the copy is written. If there was no room to
    // finish an earlier save, the copy is valid and the text is written instead.
    bool copyIsValid = !finishChunkedSave(p, prefix);
    if (readChunks(p, prefix, copyIsValid) == json) {
        p.end();
        return;
    }
    removeChunks(p, prefix, !copyIsValid);

    bool ok = json.length() <= MAX_CHUNKS * CHUNK_SIZE;
    int index = 0;
    for (size_t start = 0; ok && start < json.length(); start += CHUNK_SIZE, index++) {
        size_t end = start + CHUNK_SIZE;
        if (end > json.length()) end = json.length();
        String part = json.substring(start, end);
        ok = part.length() == end - start && writeChunk(p, prefix, !copyIsValid, index, part);
    }

    if (ok) {
        // The marker switches from one to the other in a single write
        String marker = String(prefix) + "_new";
        if (copyIsValid) p.remove(marker.c_str());
        else             p.putUChar(marker.c_str(), 1);
        ok = p.isKey(marker.c_str()) != copyIsValid;
    }
    finishChunkedSave(p, prefix);   // also drops whatever is not valid
    p.end();

    if (ok) {
        Log(LOG_INFO, String("NVS-CHUNK: saved '") + prefix + "', " + String((int)json.length()) +
                      " bytes in " + String(index) + " chunks");
    } else {
        Log(LOG_ERROR, String("NVS-CHUNK: could not save '") + prefix + "', previous data kept");
    }
}

String AppConfig::loadJsonChunked(const char* ns, const char* prefix) {
    Preferences p;
    p.begin(ns, false);
    bool finished = finishChunkedSave(p, prefix);
    String json = readChunks(p, prefix, !finished);
    p.end();
    return json;
}

// ----------------------------------------------------
//  Generate hostname from MAC address
// ----------------------------------------------------
static String hostnameFrom(uint16_t number) {
    char buf[32];
    snprintf(buf, sizeof(buf), "pylontech-%04X", number);
    return String(buf);
}

// The last two bytes of the MAC, in the order they are printed. The first ones
// belong to the manufacturer and are the same in many devices.
String AppConfig::generateHostname() {
    uint64_t mac = ESP.getEfuseMac();   // first byte of the MAC in the lowest bits
    return hostnameFrom(((mac >> 32) & 0xFF) << 8 | ((mac >> 40) & 0xFF));
}

// Name given up to version 0.97, made of the manufacturer bytes
static String oldHostname() {
    return hostnameFrom(ESP.getEfuseMac() & 0xFFFF);
}

// ----------------------------------------------------
//  Generate Time
// ----------------------------------------------------
// Fill timeinfo from the current system time. The timezone (including DST) is
// already applied by the POSIX TZ configured via setenv()/tzset(), so
// localtime_r() alone yields the correct local time. Returns false until the
// system time is valid.
static bool fillLocalTime(struct tm &timeinfo) {
    time_t now = time(nullptr);
    if (now < 1700000000) {
        return false; // No valid time yet
    }

    localtime_r(&now, &timeinfo);
    return true;
}

String AppConfig::getCurrentTimeString() {
    struct tm timeinfo;
    if (!fillLocalTime(timeinfo)) return "";

    char buf[32];
    strftime(buf, sizeof(buf), "%H:%M", &timeinfo);

    return String(buf);
}

// Date + time, used by the Health event history (events span days)
String AppConfig::getCurrentDateTimeString() {
    struct tm timeinfo;
    if (!fillLocalTime(timeinfo)) return "";

    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &timeinfo);

    return String(buf);
}

// YYYYMMDD of the local calendar day (DST-aware). -1 while time invalid.
int AppConfig::getCurrentDayKey() {
    struct tm timeinfo;
    if (!fillLocalTime(timeinfo)) return -1;

    return (timeinfo.tm_year + 1900) * 10000 + (timeinfo.tm_mon + 1) * 100 + timeinfo.tm_mday;
}

// Minutes since local midnight (DST-aware). -1 while time invalid.
int AppConfig::getCurrentMinutesOfDay() {
    struct tm timeinfo;
    if (!fillLocalTime(timeinfo)) return -1;

    return timeinfo.tm_hour * 60 + timeinfo.tm_min;
}

bool AppConfig::isSystemTimeValid() {
    time_t now;
    time(&now);
    return (now > 1700000000); // > 2023-01-01
}

// ----------------------------------------------------
//  Set default values (without deleting, without reboot)
// ----------------------------------------------------
void AppConfig::factoryDefaults() {

    // Battery intervals
    battery.intervalPwr  = 60000;
    battery.intervalBat  = 300000;
    battery.intervalStat = 1800000;

    battery.enableBat  = true;
    battery.enableStat = true;
    battery.useFahrenheit = false;

    // MQTT defaults
    mqtt.enabled = false;
    mqtt.server  = "";
    mqtt.port    = 1883;
    mqtt.user    = "";
    mqtt.pass    = "";

    mqtt.prefix     = "Pylontech";
    mqtt.topicStack = "Stack";
    mqtt.topicPwr   = "pwr";
    mqtt.topicBat   = "bat";
    mqtt.topicStat  = "stat";

    // Hostname / AP
    hostname = generateHostname();
    apSSID   = hostname;
    // The first setup happens over the AP, so the factory state is an open AP
    apPassEnabled = false;
    apPass        = "";

    arduinoOtaEnabled = false;

    // WiFi radio enabled
    wifiEnabled = true;

    // NTP
    ntpServer = "pool.ntp.org";
    // Manual time mode
    manual_mode = false;
    manual_date = "";
    manual_time = "";

    use_gateway_ntp = false;   // factory default: manual NTP server
    manual_ntp      = true;

    // Remote monitoring defaults
    remote.serverMode = false;
    remote.clientMode = false;
    remote.serverIp   = "";
    remote.intervalSec = 10;

    // Default PWR fields
    battery.fieldsPwr.clear();

    auto add = [&](std::map<String, FieldConfig>& map, String key, String label, String factor, String unit, bool active){
        FieldConfig f;
            f.label = label;
            f.display = label;   // NEW: default display name = label
            f.factor = factor;
            f.unit = unit;
            f.mqtt = active;
            f.send = active;

            map[key] = f;

    };

    add(battery.fieldsPwr, "Volt",    "Voltage",     "0.001", "V",  true);
    add(battery.fieldsPwr, "Curr",    "Current",     "0.001", "A",  true);
    add(battery.fieldsPwr, "Tempr",   "Temperature", "0.001", "°C", true);
    add(battery.fieldsPwr, "Coulomb", "SOC",         "1",     "%",  true);

    // BAT + STAT empty by default
    battery.fieldsBat.clear();
    battery.fieldsStat.clear();

    lastPwrUpdate   = "";
    detectedModules = 0;
    lastMqttContact = "";

    configPassword = DEFAULT_CONFIG_PASSWORD;

    // Automatic scheduled reboot
    autoReboot      = false;
    rebootHour      = 3;
    rebootMin       = 0;
    rebootEveryDays = 1;

    Log(LOG_INFO, "factoryDefaults(): default fields set");
}

// ----------------------------------------------------
//  Reset the scheduled-reboot anchor
// ----------------------------------------------------
void AppConfig::resetRebootAnchor() {
    Preferences p;
    p.begin("config", false);
    p.remove("rbt_last");
    p.end();
}

// ----------------------------------------------------
//  Load ONLY system configuration
// ----------------------------------------------------
bool AppConfig::loadSystemConfig() {
    Preferences p;
    p.begin("config", true);

    hostname   = p.getString("hostname", hostname);
    wifiSSID   = p.getString("wifi_ssid", wifiSSID);
    wifiPass   = p.getString("wifi_pass", wifiPass);
    apSSID     = p.getString("ap_ssid", apSSID);
    apPass     = p.getString("ap_pass", apPass);
    apPassEnabled = p.getBool("ap_pass_en", apPassEnabled);
    arduinoOtaEnabled = p.getBool("aota_en", arduinoOtaEnabled);
    wifiEnabled = p.getBool("wifi_en", wifiEnabled);

    language = p.getString("lang", language);
    if (language != "es") language = "en";   // only en/es are supported

    useStaticIP = p.getBool("net_static", useStaticIP);
    ipAddr      = p.getString("net_ip", ipAddr);
    subnetMask  = p.getString("net_mask", subnetMask);
    gateway     = p.getString("net_gw", gateway);
    dns         = p.getString("net_dns", dns);

    ntpServer         = p.getString("ntp_srv", ntpServer);
    timezone          = p.getString("tz_name", timezone);
    ntpResyncInterval = p.getULong("ntp_resync", ntpResyncInterval);
    // Manual time mode
    manual_mode = p.getBool("manual_mode", false);
    manual_date = p.getString("manual_date", "");
    manual_time = p.getString("manual_time", "");

    // NTP modes
    use_gateway_ntp = p.getBool("use_gateway_ntp", false);
    manual_ntp      = p.getBool("manual_ntp", true);

    mqtt.enabled = p.getBool("mqtt_en", mqtt.enabled);
    mqtt.server  = p.getString("mqtt_srv", mqtt.server);
    mqtt.port    = p.getUShort("mqtt_port", mqtt.port);
    mqtt.user    = p.getString("mqtt_user", mqtt.user);
    mqtt.pass    = p.getString("mqtt_pass", mqtt.pass);

    mqtt.prefix     = p.getString("mqtt_prefix", mqtt.prefix);
    mqtt.topicStack = p.getString("mqtt_t_stack", mqtt.topicStack);
    mqtt.topicPwr   = p.getString("mqtt_t_pwr",   mqtt.topicPwr);
    mqtt.topicBat   = p.getString("mqtt_t_bat",   mqtt.topicBat);
    mqtt.topicStat  = p.getString("mqtt_t_stat",  mqtt.topicStat);
    mqtt.cellPrefix = p.getString("mqtt_cellprefix", mqtt.cellPrefix);

    lastPwrUpdate   = p.getString("pwr_last", lastPwrUpdate);
    detectedModules = p.getUShort("pwr_mods", detectedModules);
    lastMqttContact = p.getString("mqtt_last", lastMqttContact);

    configPassword = p.getString("cfg_pass", DEFAULT_CONFIG_PASSWORD);

    autoReboot      = p.getBool("rbt_en", autoReboot);
    rebootHour      = p.getUChar("rbt_hour", rebootHour);
    rebootMin       = p.getUChar("rbt_min", rebootMin);
    rebootEveryDays = p.getUShort("rbt_days", rebootEveryDays);

    logInfo  = p.getBool("log_info",  true);
    logWarn  = p.getBool("log_warn",  true);
    logError = p.getBool("log_error", true);
    // Not stored on purpose: debug logging uses memory the device is short of and
    // can make it unstable, so every start switches it off.
    logDebug = false;

    p.end();

    // Nothing stored yet: factory defaults. load() stores them.
    if (hostname.length() == 0 || apSSID.length() == 0) {
        Log(LOG_WARN, "Config empty → applying factory defaults");
        factoryDefaults();
        return true;
    }

    // Replace a stored old name; it is written with the next change of settings
    if (hostname == oldHostname()) hostname = generateHostname();
    if (apSSID == oldHostname())   apSSID   = generateHostname();
    return false;
}


// ----------------------------------------------------
//  Save ONLY system configuration
// ----------------------------------------------------
void AppConfig::saveSystemConfig() {
    Preferences p;
    p.begin("config", false);

    p.putString("hostname", hostname);
    p.putString("wifi_ssid", wifiSSID);
    p.putString("wifi_pass", wifiPass);
    p.putString("ap_ssid", apSSID);
    p.putString("ap_pass", apPass);
    p.putBool("ap_pass_en", apPassEnabled);
    p.putBool("aota_en", arduinoOtaEnabled);
    p.putBool("wifi_en", wifiEnabled);
    p.putString("lang", language);

    p.putBool("net_static", useStaticIP);
    p.putString("net_ip", ipAddr);
    p.putString("net_mask", subnetMask);
    p.putString("net_gw", gateway);
    p.putString("net_dns", dns);

    p.putString("ntp_srv", ntpServer);
    p.putString("tz_name", timezone);
    p.putULong("ntp_resync", ntpResyncInterval);
    // Manual time mode
    p.putBool("manual_mode", manual_mode);
    p.putString("manual_date", manual_date);
    p.putString("manual_time", manual_time);
    p.remove("manual_dst");   // purge legacy key: DST now comes from the timezone rules

    // NTP modes
    p.putBool("use_gateway_ntp", use_gateway_ntp);
    p.putBool("manual_ntp", manual_ntp);

    p.putBool("mqtt_en", mqtt.enabled);
    p.putString("mqtt_srv", mqtt.server);
    p.putUShort("mqtt_port", mqtt.port);
    p.putString("mqtt_user", mqtt.user);
    p.putString("mqtt_pass", mqtt.pass);

    p.putString("mqtt_prefix", mqtt.prefix);
    p.putString("mqtt_t_stack", mqtt.topicStack);
    p.putString("mqtt_t_pwr",   mqtt.topicPwr);
    p.putString("mqtt_t_bat",   mqtt.topicBat);
    p.putString("mqtt_t_stat",  mqtt.topicStat);
    p.putString("mqtt_cellprefix", mqtt.cellPrefix);

    p.putString("pwr_last", lastPwrUpdate);
    p.putUShort("pwr_mods", detectedModules);
    p.putString("mqtt_last", lastMqttContact);

    p.putString("cfg_pass", configPassword);

    p.putBool("rbt_en", autoReboot);
    p.putUChar("rbt_hour", rebootHour);
    p.putUChar("rbt_min", rebootMin);
    p.putUShort("rbt_days", rebootEveryDays);

    p.putBool("log_info",  logInfo);
    p.putBool("log_warn",  logWarn);
    p.putBool("log_error", logError);

    p.end();
}

// ----------------------------------------------------
//  PWR CONFIG
// ----------------------------------------------------
void AppConfig::loadPwrConfig() {
    Preferences p;
    p.begin("battery_pwr", true);

    battery.intervalPwr = p.getULong("interval", battery.intervalPwr);
    if (battery.intervalPwr < MIN_INTERVAL_PWR_MS) battery.intervalPwr = MIN_INTERVAL_PWR_MS;
    battery.enableBat   = p.getBool("enabled", battery.enableBat);
    battery.useFahrenheit = p.getBool("fahrenheit", battery.useFahrenheit);

    // NEW: Load thresholds
    battery.cellDiffWarn  = p.getFloat("cellDiffWarn",  battery.cellDiffWarn);
    battery.cellDiffError = p.getFloat("cellDiffError", battery.cellDiffError);

    p.end();
}

void AppConfig::savePwrConfig() {
    Preferences p;
    p.begin("battery_pwr", false);

    p.putULong("interval", battery.intervalPwr);
    p.putBool("enabled", battery.enableBat);
    p.putBool("fahrenheit", battery.useFahrenheit);

    // NEW: Save thresholds
    p.putFloat("cellDiffWarn", battery.cellDiffWarn);
    p.putFloat("cellDiffError", battery.cellDiffError);

    p.end();
}

// ----------------------------------------------------
//  FIELDS (PWR, BAT and STAT)
//
//  Each field is packed as "name|display|factor|unit|mqtt|send". PWR and BAT are
//  stored as {"fields":[...]}, STAT as one field per line, built and parsed by
//  hand on purpose: an ArduinoJson document for 51 fields needs several KB,
//  which does not exist on the fragmented heap.
// ----------------------------------------------------
// The separators cannot be part of a value: the field would be read wrong.
static void removeSeparators(String& s) {
    s.replace("|", "");
    s.replace("\n", "");
    s.replace("\r", "");
}

static void appendPackedField(String& out, String name, const FieldConfig& fc) {
    removeSeparators(name);
    out += name;       out += "|";
    out += fc.display; out += "|";
    out += fc.factor;  out += "|";
    out += fc.unit;    out += "|";
    out += (fc.mqtt ? "1|" : "0|");
    out += (fc.send ? "1" : "0");
}

static void readPackedField(const String& packed, std::map<String, FieldConfig>& fields) {
    int p[5];
    int from = 0;
    for (int i = 0; i < 5; i++) {
        p[i] = packed.indexOf('|', from);
        if (p[i] < 0) return;
        from = p[i] + 1;
    }

    String name = packed.substring(0, p[0]);
    if (name.length() == 0) return;

    FieldConfig fc;
    fc.display = packed.substring(p[0] + 1, p[1]);
    fc.label   = fc.display;
    fc.factor  = packed.substring(p[1] + 1, p[2]);
    fc.unit    = packed.substring(p[2] + 1, p[3]);
    fc.mqtt    = (packed[p[3] + 1] == '1');
    fc.send    = (packed[p[4] + 1] == '1');
    fields[name] = fc;
}

void AppConfig::saveFields(const char* ns, const char* prefix,
                           std::map<String, FieldConfig>& fields, bool asJson) {
    // Cleaned in memory too, so that the values in use are the stored ones
    for (auto &kv : fields) {
        removeSeparators(kv.second.display);
        removeSeparators(kv.second.factor);
        removeSeparators(kv.second.unit);
    }

    String text;
    if (asJson) {
        JsonDocument doc;
        JsonArray arr = doc["fields"].to<JsonArray>();
        for (auto &kv : fields) {
            String packed;
            packed.reserve(80);
            appendPackedField(packed, kv.first, kv.second);
            arr.add(packed);
        }
        text.reserve(measureJson(doc) + 1);
        serializeJson(doc, text);
    } else {
        text.reserve(fields.size() * 48 + 8);
        for (auto &kv : fields) {
            appendPackedField(text, kv.first, kv.second);
            text += "\n";
        }
    }
    saveJsonChunked(ns, prefix, text);
}

// Accepts both forms: earlier versions stored STAT as JSON as well.
void AppConfig::loadFields(const char* ns, const char* prefix,
                           std::map<String, FieldConfig>& fields) {
    String data = loadJsonChunked(ns, prefix);
    if (data.length() == 0) return;

    if (data[0] == '{') {
        JsonDocument doc;
        if (deserializeJson(doc, data)) return;
        JsonArray arr = doc["fields"];
        if (arr.isNull()) return;
        fields.clear();
        for (JsonVariant v : arr) {
            const char* packed = v.as<const char*>();
            if (packed) readPackedField(packed, fields);
        }
        return;
    }

    fields.clear();
    const int len = data.length();
    int pos = 0;
    while (pos < len) {
        int nl = data.indexOf('\n', pos);
        String line = (nl < 0) ? data.substring(pos) : data.substring(pos, nl);
        pos = (nl < 0) ? len : nl + 1;
        line.trim();
        if (line.length() > 0) readPackedField(line, fields);
    }
}

void AppConfig::saveBatConfig() {
    Preferences p;
    p.begin("battery_bat", false);

    p.putULong("interval", battery.intervalBat);
    p.putBool("enabled", battery.enableBat);

    p.end();
}

// ----------------------------------------------------
//  BAT CONFIG
// ----------------------------------------------------
void AppConfig::loadBatConfig() {
    Preferences p;
    p.begin("battery_bat", true);

    battery.intervalBat = p.getULong("interval", battery.intervalBat);
    // Floor matches the Cells page minimum (10 s): a stored value below it is
    // bumped on load, so the API, the UI and a boot cannot disagree.
    if (battery.intervalBat < 10000UL) battery.intervalBat = 10000UL;
    battery.enableBat   = p.getBool("enabled", battery.enableBat);

    p.end();
}

// ----------------------------------------------------
//  STAT CONFIG
// ----------------------------------------------------
void AppConfig::loadStatConfig() {
    Preferences p;
    p.begin("battery_stat", true);

    battery.intervalStat = p.getULong("interval", battery.intervalStat);
    if (battery.intervalStat < MIN_INTERVAL_STAT_MS) battery.intervalStat = MIN_INTERVAL_STAT_MS;
    battery.enableStat   = p.getBool("enabled", battery.enableStat);

    p.end();
}

void AppConfig::saveStatConfig() {
    Preferences p;
    p.begin("battery_stat", false);

    p.putULong("interval", battery.intervalStat);
    p.putBool("enabled", battery.enableStat);

    p.end();
}

// ----------------------------------------------------
//  SD CARD CONFIG
// ----------------------------------------------------
void AppConfig::loadSdCardConfig() {
    Preferences p;
    p.begin("sdcard", true);

    sdCardConfig.enabled        = p.getBool("enabled", sdCardConfig.enabled);
    sdCardConfig.logPwr         = p.getBool("logPwr", sdCardConfig.logPwr);
    sdCardConfig.logBat         = p.getBool("logBat", sdCardConfig.logBat);
    sdCardConfig.recordsPerFile = p.getULong("recPerFile", sdCardConfig.recordsPerFile);
    sdCardConfig.exportTimeoutMs = p.getULong("expTimeout", sdCardConfig.exportTimeoutMs);

    p.end();
}

void AppConfig::saveSdCardConfig() {
    Preferences p;
    p.begin("sdcard", false);

    p.putBool("enabled", sdCardConfig.enabled);
    p.putBool("logPwr", sdCardConfig.logPwr);
    p.putBool("logBat", sdCardConfig.logBat);
    p.putULong("recPerFile", sdCardConfig.recordsPerFile);
    p.putULong("expTimeout", sdCardConfig.exportTimeoutMs);

    p.end();
}

// ----------------------------------------------------
//  SCREEN CONFIG
// ----------------------------------------------------
void AppConfig::loadScreenConfig() {
    Preferences p;
    p.begin("screen", true);

    screen.enabled    = p.getBool("enabled", screen.enabled);
    screen.touch      = p.getBool("touch", screen.touch);
    screen.brightness = p.getUChar("bright", screen.brightness);
    screen.offHour    = p.getUChar("off_h", screen.offHour);
    screen.offMin     = p.getUChar("off_m", screen.offMin);
    screen.onHour     = p.getUChar("on_h", screen.onHour);
    screen.onMin      = p.getUChar("on_m", screen.onMin);
    screen.refreshSec = p.getUChar("refresh_sec", screen.refreshSec);
    screen.darkMode   = p.getBool("dark", screen.darkMode);
    screen.autoOff    = p.getBool("autoOff", screen.autoOff);
    screen.autoOffSec = p.getUShort("autoOffSec", screen.autoOffSec);

    // Single "sched" flag. Migrate from the old layout (two independent toggles).
    if (p.isKey("sched")) {
        screen.scheduled = p.getBool("sched", screen.scheduled);
    } else {
        bool tOff = p.getBool("timed_off", false);
        bool tOn  = p.getBool("timed_on", false);
        screen.scheduled = tOff || tOn;
    }

    p.end();
}

void AppConfig::saveScreenConfig() {
    Preferences p;
    p.begin("screen", false);

    p.putBool("enabled", screen.enabled);
    p.putBool("touch", screen.touch);
    p.putUChar("bright", screen.brightness);
    p.putBool("sched", screen.scheduled);
    p.putUChar("off_h", screen.offHour);
    p.putUChar("off_m", screen.offMin);
    p.putUChar("on_h", screen.onHour);
    p.putUChar("on_m", screen.onMin);
    p.putUChar("refresh_sec", screen.refreshSec);
    p.putBool("dark", screen.darkMode);
    p.putBool("autoOff", screen.autoOff);
    p.putUShort("autoOffSec", screen.autoOffSec);

    // Drop the legacy independent-toggled keys now stored under "sched".
    if (p.isKey("timed_off")) p.remove("timed_off");
    if (p.isKey("timed_on"))  p.remove("timed_on");

    p.end();
}

// ----------------------------------------------------
//  REMOTE MONITORING CONFIG
// ----------------------------------------------------
void AppConfig::loadRemoteConfig() {
    Preferences p;
    p.begin("remote", true);

    remote.serverMode  = p.getBool("server", remote.serverMode);
    remote.clientMode  = p.getBool("client", remote.clientMode);
    remote.serverIp    = p.getString("ip", remote.serverIp);
    remote.intervalSec = p.getUShort("interval", remote.intervalSec);

    p.end();
}

void AppConfig::saveRemoteConfig() {
    Preferences p;
    p.begin("remote", false);

    p.putBool("server", remote.serverMode);
    p.putBool("client", remote.clientMode);
    p.putString("ip", remote.serverIp);
    p.putUShort("interval", remote.intervalSec);

    p.end();
}

// ----------------------------------------------------
//  HEALTH HISTORY (persistent across reboots, NVS chunks)
//  Only the event list is stored; the transition state
//  (modAlarmState/modThreshState) is RAM-only.
// ----------------------------------------------------
void AppConfig::saveHealthHistory() {
    std::lock_guard<std::mutex> store(healthStoreMutex);

    JsonDocument doc;
    JsonArray ev = doc["events"].to<JsonArray>();
    {
        HealthLock lock(healthMutex);
        for (auto &e : health.events) {
            JsonObject o = ev.add<JsonObject>();
            o["t"] = e.time;
            o["m"] = e.module;
            o["x"] = e.text;
        }
    }
    String json;
    serializeJson(doc, json);
    saveJsonChunked("config", "hev", json);
}

void AppConfig::loadHealthHistory() {
    String json = loadJsonChunked("config", "hev");
    if (json.length() == 0) {
        HealthLock lock(healthMutex);
        health.events.clear();
        return;
    }

    JsonDocument doc;
    if (deserializeJson(doc, json)) return;

    HealthLock lock(healthMutex);
    health.events.clear();
    JsonArray ev = doc["events"];
    for (JsonObject o : ev) {
        HealthEvent e;
        e.time   = o["t"] | "";
        e.module = o["m"] | 0;
        e.text   = o["x"] | "";
        health.events.push_back(e);
    }
}

void AppConfig::wipeHealthHistory() {
    std::lock_guard<std::mutex> store(healthStoreMutex);

    Preferences p;
    p.begin("config", false);
    if (p.isKey("hev_new")) p.remove("hev_new");
    removeChunks(p, "hev", false);
    removeChunks(p, "hev", true);
    p.end();

    HealthLock lock(healthMutex);
    health.events.clear();
}

// ----------------------------------------------------
//  Main load() and save()
// ----------------------------------------------------
void AppConfig::load() {
    const bool factory = loadSystemConfig();

    loadPwrConfig();
    loadFields("battery_pwr", "pwr", battery.fieldsPwr);

    loadBatConfig();
    loadFields("battery_bat", "bat", battery.fieldsBat);

    loadStatConfig();
    loadFields("battery_stat", "stat", battery.fieldsStat);

    loadScreenConfig();

    loadRemoteConfig();

    loadSdCardConfig();

    // First start: store every section now. The next start only sets the
    // factory defaults again if the system section is missing.
    if (factory) save();

    // Persistent Health History (survives reboots; only Reset clears it)
    loadHealthHistory();

    // ---------------------------------------------------------
    // One-time migration: per-module "today" cell stats on the display require
    // BAT polling for every present module. The web toggle was off on devices
    // that never enabled it, so only the initial "bat 1" ever ran and only
    // module 1 showed cell/day data. Force enableBat=true exactly once; after
    // the marker is written the web checkbox is authoritative again.
    // ---------------------------------------------------------
    {
        Preferences m;
        m.begin("config", false);
        if (!m.getBool("mig_cellstats", false)) {
            m.putBool("mig_cellstats", true);
            battery.enableBat = true;

            Preferences bp;
            bp.begin("battery_pwr", false);
            bp.putBool("enabled", true);
            bp.end();

            Preferences bb;
            bb.begin("battery_bat", false);
            bb.putBool("enabled", true);
            bb.end();

            Log(LOG_INFO, "Migration: enableBat forced to true (per-module day stats)");
        }
        m.end();
    }
}

void AppConfig::save() {
    saveSystemConfig();

    savePwrConfig();
    saveFields("battery_pwr", "pwr", battery.fieldsPwr, true);

    saveBatConfig();
    saveFields("battery_bat", "bat", battery.fieldsBat, true);

    saveStatConfig();
    saveFields("battery_stat", "stat", battery.fieldsStat, false);

    saveScreenConfig();

    saveRemoteConfig();

    saveSdCardConfig();
}


bool findPosixForTimezone(const String& tzName, String& posix) {

    File f = SPIFFS.open("/timezone.json", "r");
    if (!f) return false;

    // The default waits 1 s for more data at the end of the file
    f.setTimeout(0);

    // One zone at a time: the whole document needs more than 10 KB.
    // { "Region": [ {"city": "", "tz": "", "posix": ""}, ... ], ... }
    JsonDocument entry;
    bool any = false;
    posix = "UTC0";

    while (f.find("[")) {
        do {
            if (deserializeJson(entry, f)) return false;
            any = true;
            if (entry["tz"] == tzName.c_str()) {
                posix = entry["posix"].as<String>();
                return true;
            }
        } while (f.findUntil(",", "]"));
    }

    return any;
}

// ----------------------------------------------------
//  Uptime helper
// ----------------------------------------------------
String AppConfig::uptimeString() {
    unsigned long ms = millis();
    unsigned long s  = ms / 1000;
    unsigned long m  = s / 60;
    unsigned long h  = m / 60;
    unsigned long d  = h / 24;

    char buf[64];
    snprintf(buf, sizeof(buf), "%lu d %02lu:%02lu:%02lu",
             d, h % 24, m % 60, s % 60);

    return String(buf);
}

// Buffer

PwrBuffer pwrA;
PwrBuffer pwrB;
volatile bool pwrUseA = true;
volatile uint32_t pwrFrameSeq = 0;

BatBuffer batA;
BatBuffer batB;
volatile bool batUseA = true;
volatile uint32_t batFrameSeq = 0;

StatBuffer statA;
StatBuffer statB;
volatile bool statUseA = true;

BatteryMode g_batteryMode = BatteryMode::UNKNOWN;
