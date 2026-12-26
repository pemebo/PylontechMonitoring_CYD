#include <WiFi.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <ArduinoOTA.h>
#include <ESPmDNS.h>
#include <time.h>
#include "esp_sntp.h"

#include "py_wifimanager.h"
#include "config.h"
#include "py_log.h"

using namespace WiFiManagerModule;

// ----------------------------------------------------
// Internal state
// ----------------------------------------------------
static Preferences prefs;

static bool apActive          = false;
static bool staConnecting     = false;
static unsigned long staStartTime = 0;

static unsigned long apDisableTimer    = 0;
static unsigned long apDisableDuration = 0;

static unsigned long staLostTime = 0;
static unsigned long lastRetry   = 0;

static bool mdnsStarted      = false;

// ArduinoOTA (Arduino IDE network port), optional and off by default
static bool otaRunning       = false;
static bool pendingOtaApply  = false;

// Radio enable state + deferred disable (disable must run after the HTTP
// response has been flushed, so it is pended and executed in loop()).
static bool enabled             = true;
static bool pendingDisable      = false;
static unsigned long pendingDisableAt = 0;

// Delay between requestDisable() and the actual radio shutdown. Long enough
// for the HTTP response to reach the browser before the AP/STA disappears.
static const unsigned long DISABLE_DELAY_MS = 700;

// Deferred AP restart: changing the AP password drops its clients, so it also
// waits for the HTTP response to be flushed.
static bool pendingApRestart    = false;
static unsigned long pendingApRestartAt = 0;

// NTP / time handling
static bool ntpInitialSynced     = false;
static unsigned long lastNtpResyncMillis = 0;
static String ntpServerName[2];         // name given to SNTP + spare slot
static uint8_t ntpServerSlot     = 0;    // slot in use

// Periodic AP self-check
static unsigned long lastAPCheck = 0;

// ----------------------------------------------------
// Helpers
// ----------------------------------------------------

// Check if STA has a valid IP
static bool hasValidIP() {
    return WiFi.localIP() != IPAddress(0, 0, 0, 0);
}

// Start Access Point
static void startAP() {
    // Callers poll this from loop(): space out the retries after a failure.
    static const unsigned long AP_RETRY_MS = 30000;
    static bool startFailed = false;
    static unsigned long failedAt = 0;

    if (!enabled) return;
    if (apActive) return;
    if (startFailed && millis() - failedAt < AP_RETRY_MS) return;

    // Never log the password.
    bool secured = config.apPassEnabled && config.apPass.length() > 0;
    Log(LOG_INFO, secured ? "WiFiManager: starting AP (password protected)"
                          : "WiFiManager: starting AP (open)");
    if (!WiFi.softAP(config.apSSID.c_str(), secured ? config.apPass.c_str() : nullptr)) {
        Log(LOG_ERROR, "WiFiManager: AP start failed, retrying in " + String(AP_RETRY_MS / 1000) + " s");
        // Never leave a half-configured (possibly open) AP on the air.
        WiFi.softAPdisconnect(true);
        startFailed = true;
        failedAt    = millis();
        return;
    }
    startFailed = false;
    apActive = true;

    Log(LOG_INFO, "WiFiManager: AP IP = " + WiFi.softAPIP().toString());
}

// Stop Access Point
static void stopAP() {
    if (!apActive) return;

    Log(LOG_INFO, "WiFiManager: stopping AP");
    WiFi.softAPdisconnect(false);
    apActive = false;
}

bool WiFiManagerModule::parseIPv4(const String& text, uint32_t& value) {
    int part = 0;
    int octet = 0;
    int digits = 0;
    uint32_t result = 0;

    for (size_t i = 0; i <= text.length(); i++) {
        if (i == text.length() || text[i] == '.') {
            if (digits == 0 || part >= 4) return false;
            result = (result << 8) | (uint32_t)octet;
            part++;
            octet = 0;
            digits = 0;
        } else if (text[i] >= '0' && text[i] <= '9') {
            octet = octet * 10 + (text[i] - '0');
            if (octet > 255) return false;
            digits++;
        } else {
            return false;
        }
    }

    if (part != 4) return false;
    value = result;
    return true;
}

const char* WiFiManagerModule::staticIpError(const String& ip, const String& mask,
                                             const String& gateway, const String& dns) {
    uint32_t a, m, g, d;

    // /8 to /30: WiFi.config() takes a mask that does not start with 255 for a
    // different order of its parameters
    if (!parseIPv4(mask, m) || (m >> 24) != 255 || (~m & (~m + 1)) != 0 || ~m < 3)
        return "Invalid subnet mask";

    // A usable host address: unicast, not the network nor its broadcast
    auto isHost = [m](uint32_t x) {
        uint32_t first = x >> 24;
        uint32_t host  = x & ~m;
        return first >= 1 && first <= 223 && first != 127 && host != 0 && host != ~m;
    };

    if (!parseIPv4(ip, a) || !isHost(a)) return "Invalid IP address";
    if (!parseIPv4(gateway, g) || !isHost(g) || g == a || (g & m) != (a & m))
        return "The gateway must be another address of the same network";
    if (dns.length() > 0 && (!parseIPv4(dns, d) || (d >> 24) < 1 || (d >> 24) > 223))
        return "Invalid DNS server";
    return nullptr;
}

// Fixed address or DHCP, as configured. Called before every connection, because
// turning the radio off forgets it.
static void applyIpSettings() {
    static bool fixedApplied = false;

    if (config.useStaticIP) {
        const char* error = staticIpError(config.ipAddr, config.subnetMask,
                                          config.gateway, config.dns);
        if (!error) {
            auto address = [](const String& text) {
                uint32_t v = 0;
                parseIPv4(text, v);
                return IPAddress(v >> 24, (v >> 16) & 255, (v >> 8) & 255, v & 255);
            };
            IPAddress gw = address(config.gateway);

            fixedApplied = true;
            if (WiFi.config(address(config.ipAddr), gw, address(config.subnetMask),
                            config.dns.length() > 0 ? address(config.dns) : gw)) {
                Log(LOG_INFO, "WiFiManager: fixed IP " + config.ipAddr);
                return;
            }
            error = "rejected by the network interface";
        }
        Log(LOG_ERROR, String("WiFiManager: fixed IP not used, DHCP instead: ") + error);
    }

    if (fixedApplied) {
        IPAddress none(0, 0, 0, 0);
        WiFi.config(none, none, none);   // starts the DHCP client again
        fixedApplied = false;
    }
}

// Start STA with given credentials
static void startSTA(const String& ssid, const String& pass) {
    if (!enabled) return;
    Log(LOG_INFO, "WiFiManager: STA connecting to " + ssid);
    staConnecting = true;
    staStartTime  = millis();
    applyIpSettings();
    WiFi.begin(ssid.c_str(), pass.c_str());
}

// Load STA credentials from NVS or config and start STA
static void startSTAFromPrefsOrSecrets() {
    if (!enabled) return;

    prefs.begin("wifi", true);
    String ssid = prefs.getString("ssid", config.wifiSSID);
    String pass = prefs.getString("pass", config.wifiPass);
    prefs.end();

    if (ssid.length() == 0 || pass.length() < 8) {
        Log(LOG_WARN, "WiFiManager: no valid credentials → AP only");
        startAP();
        staConnecting = false;
        return;
    }

    startSTA(ssid, pass);
}

// Start mDNS (device host name)
static void startMdns() {
    if (MDNS.begin(config.hostname.c_str())) {
        Log(LOG_INFO, "WiFiManager: mDNS started: " + config.hostname);
    } else {
        Log(LOG_WARN, "WiFiManager: mDNS start failed");
    }
    mdnsStarted = true;
}

// Start the ArduinoOTA listener. It always asks for the web password.
static void startOta() {
    static const uint16_t OTA_PORT = 3232;

    // mDNS is managed here: otherwise ArduinoOTA.end() would also stop the
    // device host name.
    ArduinoOTA.setMdnsEnabled(false);
    ArduinoOTA.setPort(OTA_PORT);
    ArduinoOTA.setPassword(config.configPassword.c_str());
    ArduinoOTA.begin();
    MDNS.enableArduino(OTA_PORT, true);
    otaRunning = true;
    Log(LOG_INFO, "WiFiManager: ArduinoOTA enabled");
}

static void stopOta() {
    if (!otaRunning) return;
    MDNS.disableArduino();
    ArduinoOTA.end();
    otaRunning = false;
    Log(LOG_INFO, "WiFiManager: ArduinoOTA stopped");
}

// Fully stop the radio (AP + STA). Called by the deferred disable path.
static void stopRadio() {
    Log(LOG_WARN, "WiFiManager: disabling WiFi radio");

    // Tear down OTA + mDNS before the radio goes off, otherwise their UDP
    // listeners/sockets survive the radio-off and a later re-enable would
    // restart on top of stale state.
    stopOta();
    MDNS.end();

    WiFi.disconnect(true, true);   // disconnect STA + turn radio off
    WiFi.softAPdisconnect(true);   // stop AP
    WiFi.mode(WIFI_OFF);

    apActive      = false;
    staConnecting = false;
    enabled       = false;

    // Clear stale state so a later re-enable starts clean.
    apDisableDuration = 0;
    apDisableTimer    = 0;
    staLostTime       = 0;
    pendingApRestart  = false;
    mdnsStarted       = false;   // loop() re-runs MDNS.begin() after re-enable
}


WifiStatus WiFiManagerModule::getStatus() {
    WifiStatus s;

    bool sta = (WiFi.status() == WL_CONNECTED && hasValidIP());

    if (sta) {
        s.mode = "STA";
        s.connected = true;
    } else if (apActive) {
        s.mode = "AP";
        s.connected = false;
    } else {
        s.mode = "none";
        s.connected = false;
    }

    s.ssid = WiFi.SSID();
    s.rssi = WiFi.RSSI();
    s.ip   = WiFi.localIP().toString();
    s.mac  = WiFi.macAddress();

    return s;
}

// Apply the timezone; its POSIX rule includes daylight saving
static void applyTimezoneFromConfig() {
    // Rule of the last zone read, so the file is only read when the zone changes
    static String zone;
    static String rule = "UTC0";

    if (zone != config.timezone) {
        String posix;
        if (findPosixForTimezone(config.timezone, posix)) {
            zone = config.timezone;
            rule = posix;
        } else {
            Log(LOG_ERROR, "WiFiManager: /timezone.json cannot be read, " +
                           config.timezone + " not applied");
        }
    }

    setenv("TZ", rule.c_str(), 1);
    tzset();

    Log(LOG_INFO, "WiFiManager: timezone set to " + (zone.length() > 0 ? zone : String("UTC")) +
                  " (TZ=" + rule + ")");
}


// Trigger NTP sync via configTime (non-blocking). Never changes config.ntpServer:
// that is the user's own server, kept while another one is in use.
static void triggerNtpSync() {

    // Manual time mode → no NTP
    if (config.manual_mode) {
        Log(LOG_INFO, "WiFiManager: manual time mode → skipping NTP sync");
        return;
    }

    String name = "pool.ntp.org";
    if (config.use_gateway_ntp) {
        IPAddress gw = WiFi.gatewayIP();
        if (gw != IPAddress(0,0,0,0)) {
            name = gw.toString();
        } else {
            Log(LOG_WARN, "WiFiManager: gateway not available → fallback to pool.ntp.org");
        }
    } else if (config.manual_ntp) {
        name = config.ntpServer;
    }

    // SNTP keeps the pointer and may still be reading the current name, so a
    // new one goes into the other slot.
    if (name != ntpServerName[ntpServerSlot]) {
        ntpServerSlot ^= 1;
        ntpServerName[ntpServerSlot] = name;
    }

    // Get NTP time FIRST, then apply timezone
    configTime(0, 0, ntpServerName[ntpServerSlot].c_str());
    applyTimezoneFromConfig();
    lastNtpResyncMillis = millis();

    Log(LOG_INFO, "WiFiManager: NTP sync requested, server=" + name);
}

void WiFiManagerModule::applyTimeSettings() {
    applyTimezoneFromConfig();

    if (config.manual_mode) {
        // SNTP keeps polling on its own and would overwrite the manual time
        if (esp_sntp_enabled()) esp_sntp_stop();
    } else if (WiFi.status() == WL_CONNECTED && hasValidIP()) {
        triggerNtpSync();
    }
}

String WiFiManagerModule::ntpServerInUse() {
    return config.manual_mode ? String("") : ntpServerName[ntpServerSlot];
}

// Handle NTP initial sync + periodic resync
static void handleNtpLogic() {
    // Initial sync: wait until system time becomes valid
    if (!ntpInitialSynced && config.isSystemTimeValid()) {
        ntpInitialSynced = true;

        // Now apply TZ first
        applyTimezoneFromConfig();

        // Fetch time again (now with DST)
        String t = config.getCurrentTimeString();

        Log(LOG_INFO, "WiFiManager: NTP initial sync → " + t);
    }

    // Periodic resync every ntpResyncInterval seconds
    if (ntpInitialSynced &&
        (millis() - lastNtpResyncMillis > config.ntpResyncInterval * 1000UL)) {

        Log(LOG_INFO, "WiFiManager: NTP periodic resync");
        triggerNtpSync();
    }
}

// ----------------------------------------------------
// Public API
// ----------------------------------------------------
void WiFiManagerModule::begin() {
    // Radio disabled in config: leave WiFi off and stay inert until a Boot
    // button gesture or the web toggle re-enables it.
    if (!config.wifiEnabled) {
        Log(LOG_INFO, "WiFiManager: WiFi disabled in config → radio off");
        WiFi.mode(WIFI_OFF);
        apActive      = false;
        staConnecting = false;
        enabled       = false;
        return;
    }

    Log(LOG_INFO, "WiFiManager: init dual mode (WIFI_AP_STA)");
    enabled = true;
    WiFi.mode(WIFI_AP_STA);
    delay(100);

    // Make sure AP is OFF at start, we control it manually
    WiFi.softAPdisconnect(true);
    apActive = false;
    Log(LOG_INFO, "WiFiManager: forced AP OFF at startup");

    // Start STA from stored credentials or config
    startSTAFromPrefsOrSecrets();
}

void WiFiManagerModule::loop() {

    // ----------------------------------------------------
    // Deferred disable: the HTTP response must reach the
    // browser before the radio is turned off.
    // ----------------------------------------------------
    if (pendingDisable && millis() - pendingDisableAt >= DISABLE_DELAY_MS) {
        pendingDisable = false;
        stopRadio();
    }

    // Radio off → none of the auto-revival paths may run.
    if (!enabled) return;

    if (pendingApRestart && millis() - pendingApRestartAt >= DISABLE_DELAY_MS) {
        pendingApRestart = false;
        if (apActive) {
            stopAP();
            startAP();
        }
    }

    // ----------------------------------------------------
    // Monitor STA connection attempts
    // ----------------------------------------------------
    if (staConnecting) {
        wl_status_t st = WiFi.status();

        if (st == WL_CONNECTED && hasValidIP()) {
            Log(LOG_INFO, "WiFiManager: STA connected, IP=" + WiFi.localIP().toString());
            staConnecting = false;
            staLostTime   = 0;

            // If AP is active, schedule shutdown in 90s
            if (apActive) {
                apDisableTimer    = millis();
                apDisableDuration = 90000;
                Log(LOG_INFO, "WiFiManager: AP will stop in 90s (STA connected)");
            }

            // Trigger NTP sync on successful STA connect
            triggerNtpSync();
        }

        // Connection timeout → AP fallback
        if (millis() - staStartTime > 15000 && st != WL_CONNECTED) {
            Log(LOG_WARN, "WiFiManager: STA connect timeout → AP fallback");
            staConnecting = false;
            startAP();
        }
    }

    // ----------------------------------------------------
    // STA lost → AP after 15s, periodic retry
    // ----------------------------------------------------
    if (!staConnecting && WiFi.status() != WL_CONNECTED) {

        if (staLostTime == 0)
            staLostTime = millis();

        // After 15s without STA → AP fallback
        if (!apActive && millis() - staLostTime > 15000) {
            Log(LOG_WARN, "WiFiManager: STA lost >15s → AP fallback");
            startAP();
            apDisableDuration = 0; // keep AP until STA is back
        }

        // Retry STA every 30s
        if (millis() - lastRetry > 30000) {
            lastRetry = millis();
            Log(LOG_INFO, "WiFiManager: retry STA");
            startSTAFromPrefsOrSecrets();
        }
    }

    // ----------------------------------------------------
    // AP auto-disable after timer
    // ----------------------------------------------------
    if (apActive && apDisableDuration > 0) {
        if (millis() - apDisableTimer > apDisableDuration) {
            Log(LOG_INFO, "WiFiManager: AP timer expired → stop AP");
            stopAP();
            apDisableDuration = 0;
        }
    }

    // ----------------------------------------------------
    // AP self-check every 5 minutes
    // ----------------------------------------------------
    if (millis() - lastAPCheck > 300000) { // 5 minutes
        lastAPCheck = millis();

        bool staConnected = (WiFi.status() == WL_CONNECTED && hasValidIP());

        // If STA is connected and AP is still on → schedule shutdown in 90s. An AP
        // that already has a time limit keeps it (temporary AP of the button).
        if (staConnected && apActive && apDisableDuration == 0) {
            apDisableTimer    = millis();
            apDisableDuration = 90000;
            Log(LOG_INFO, "WiFiManager: AP scheduled to stop in 90s (periodic check)");
        }

        // If STA is not connected and AP is off → turn AP on
        if (!staConnected && !apActive) {
            Log(LOG_WARN, "WiFiManager: STA not connected → AP ON (periodic check)");
            startAP();
        }
    }

    // ----------------------------------------------------
    // OTA + NTP handling
    // ----------------------------------------------------
    if (pendingOtaApply) {
        pendingOtaApply = false;
        stopOta();   // started again below with the current settings
    }

    if (WiFi.status() == WL_CONNECTED) {
        // Checked here and not only when a connection attempt succeeds: the
        // STA can also connect after that attempt has timed out.
        if (!mdnsStarted && hasValidIP()) startMdns();
        if (config.arduinoOtaEnabled && mdnsStarted && !otaRunning) startOta();
        if (otaRunning) ArduinoOTA.handle();
        handleNtpLogic();
    }
}

// ----------------------------------------------------
// Set WLAN credentials and connect
// ----------------------------------------------------
void WiFiManagerModule::connect(const String& ssid, const String& pass) {

    if (ssid.length() == 0 || pass.length() < 8) {
        Log(LOG_WARN, "WiFiManager: invalid credentials → abort");
        return;
    }

    prefs.begin("wifi", false);
    prefs.putString("ssid", ssid);
    prefs.putString("pass", pass);
    prefs.end();

    Log(LOG_INFO, "WiFiManager: new credentials saved: " + ssid);

    startSTA(ssid, pass);
}

// ----------------------------------------------------
// WiFi reset (clear credentials, AP only)
// ----------------------------------------------------
void WiFiManagerModule::resetWiFi() {
    prefs.begin("wifi", false);
    prefs.clear();
    prefs.end();

    Log(LOG_WARN, "WiFiManager: WiFi reset → AP only");

    WiFi.disconnect(true);
    WiFi.mode(WIFI_AP_STA);
    delay(100);

    apDisableDuration = 0;
    startAP();
}

// ----------------------------------------------------
// Start temporary AP for given duration
// ----------------------------------------------------
void WiFiManagerModule::startTemporaryAP(unsigned long durationMs) {
    Log(LOG_INFO, "WiFiManager: temporary AP for " + String(durationMs) + " ms");

    startAP();
    apDisableTimer    = millis();
    apDisableDuration = durationMs;
}

// ----------------------------------------------------
// Apply new ArduinoOTA settings (deferred to loop())
// ----------------------------------------------------
void WiFiManagerModule::requestOtaApply() {
    pendingOtaApply = true;
}

// ----------------------------------------------------
// Apply new AP password settings to a running AP (deferred)
// ----------------------------------------------------
void WiFiManagerModule::requestApRestart() {
    if (!apActive) return;   // the next startAP() reads the new settings
    pendingApRestart   = true;
    pendingApRestartAt = millis();
}

// ----------------------------------------------------
// Defer the radio shutdown (HTTP response must flush first)
// ----------------------------------------------------
void WiFiManagerModule::requestDisable() {
    Log(LOG_INFO, "WiFiManager: disable requested (deferred)");
    pendingDisable   = true;
    pendingDisableAt = millis();
}

// ----------------------------------------------------
// Enable WiFi (no-op when already on). Disabling is a separate deferred
// path: the web API persists the flag, flushes the response, then calls
// requestDisable().
// ----------------------------------------------------
void WiFiManagerModule::enable() {
    // Cancel any armed deferred shutdown: re-enabling during the pending
    // window must win, otherwise the stop would fire and kill the radio.
    pendingDisable = false;

    if (!enabled) {
        Log(LOG_INFO, "WiFiManager: enabling WiFi");
        WiFi.mode(WIFI_AP_STA);
        enabled = true;
        startSTAFromPrefsOrSecrets();
    }

    // Always converge the persisted flag, even if the radio was still on
    // during the pending window (so the UI state is restored).
    if (!config.wifiEnabled) {
        config.wifiEnabled = true;
        config.save();
    }
}

// ----------------------------------------------------
// WiFi scan result as JSON
// ----------------------------------------------------
String WiFiManagerModule::scanJson() {
    int n = WiFi.scanNetworks();
    JsonDocument doc;
    JsonArray arr = doc["nets"].to<JsonArray>();

    for (int i = 0; i < n; i++) {
        JsonObject o = arr.add<JsonObject>();
        o["ssid"] = WiFi.SSID(i);
        o["rssi"] = WiFi.RSSI(i);
        o["enc"]  = WiFi.encryptionType(i);
    }

    String out;
    serializeJson(doc, out);
    return out;
}

void WiFiManagerModule::setManualTime(int year, int month, int day, int hour, int minute) {
    struct tm t;
    memset(&t, 0, sizeof(t));
    t.tm_year = year - 1900;
    t.tm_mon  = month - 1;
    t.tm_mday = day;
    t.tm_hour = hour;
    t.tm_min  = minute;
    t.tm_sec  = 0;
    // Let the configured timezone rules decide the DST offset; the wall-clock
    // hour is used exactly as entered.
    t.tm_isdst = -1;

    time_t ts = mktime(&t);
    struct timeval now = { .tv_sec = ts, .tv_usec = 0 };
    settimeofday(&now, nullptr);

    ntpInitialSynced = true;

    applyTimezoneFromConfig();

    String cur = config.getCurrentTimeString();
    config.save();

    Log(LOG_WARN, "WiFiManager: manual time set → " + cur);
}