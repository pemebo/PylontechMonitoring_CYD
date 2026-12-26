#include "py_log.h"
#include "config.h"
#include "py_parser_pwr.h"
#include "py_parser_bat.h"
#include "py_parser_stat.h"
#include "py_mqtt.h"
#include "py_mqtt_hub.h"
#include <WiFi.h>
#include <map>

/* ---------------------------------------------------------------------------
   GLOBAL STATE
   ---------------------------------------------------------------------------
   This file implements the MQTT publishing and Home Assistant discovery
   system for the Pylontech Monitor. It uses double-buffered parser data
   and a discovery state machine to ensure stable MQTT output.
--------------------------------------------------------------------------- */

static PyMqttHub py_mqtt_hub;

// Parser state flags
bool parserHasData        = false;
bool statParserHasData    = false;
int  statParserModuleIndex = 0;
bool batParserHasData     = false;

// Discovery triggers
bool discoveryPwrNeeded   = false;
bool discoveryBatNeeded   = false;
bool discoveryStatNeeded  = false;

// Discovery state machine
enum DiscoveryPhase {
    DISC_IDLE,
    DISC_STACK,
    DISC_PWR,
    DISC_BAT,
    DISC_STAT,
    DISC_DONE
};

static DiscoveryPhase discoveryPhase = DISC_IDLE;

// Discovery indices
static size_t discPwrIndex   = 0;
static size_t discBatModule  = 0;
static size_t discStatModule = 0;

// A connection attempt stops Task 2 (display and web), so it is short and an
// unreachable broker is retried less and less often.
static const uint32_t CONNECT_TIMEOUT_MS = 1000;
static const uint16_t REPLY_TIMEOUT_S    = 3;     // below the 5 s task watchdog: the library waits without yielding
static const unsigned long RETRY_WAIT_MS[] = {10000, 30000, 60000};
static const unsigned long RECONNECT_WAIT_MS = 3000;   // after losing a working connection

static unsigned long lastReconnectAttempt = 0;    // end of the last attempt
static unsigned long reconnectWait        = 0;    // 0 = try now
static uint8_t       failedAttempts       = 0;
static unsigned long wifiConnectedSince   = 0;

static String connectedSettings;       // settings of the last connection, empty if none
static bool   discoverySent = false;

static void retryNow() {
    reconnectWait  = 0;
    failedAttempts = 0;
}

static String brokerSettings() {
    const String sep = "\n";
    return config.mqtt.server + sep + String(config.mqtt.port) + sep + config.mqtt.user +
           sep + config.mqtt.pass + sep + config.mqtt.prefix;
}

// MQTT instance
PyMqtt py_mqtt;

int PyMqtt::precisionForUnit(const String& unit) {
    if (unit == "V")  return 3;
    if (unit == "A")  return 3;
    if (unit == "°C" || unit == "°F") return 1;
    if (unit == "Ah") return 2;
    if (unit == "%")  return 0;
    return 0;
}

bool PyMqtt::precisionDiffersFromDefault(const String& unit) {
    // HA default is always 0 decimal places
    int desired = precisionForUnit(unit);
    return desired != 0;
}

bool PyMqtt::publishDirect(const String& topic, const String& payload, bool retain) {
    if (config.remote.clientMode || !enabled || !mqttClient.connected()) return false;
    return mqttClient.publish(topic.c_str(), payload.c_str(), retain);
}


/* ---------------------------------------------------------------------------
   LOGGING HELPERS
   ---------------------------------------------------------------------------
   Unified logging wrapper to ensure consistent formatting and log levels.
--------------------------------------------------------------------------- */

static void logInfo(const String& msg)  { Log(LOG_INFO,  msg); }
static void logWarn(const String& msg)  { Log(LOG_WARN,  msg); }

/* ---------------------------------------------------------------------------
   BEGIN
   ---------------------------------------------------------------------------
   Initializes MQTT client and marks discovery as required.
--------------------------------------------------------------------------- */
void PyMqtt::begin() {
    // Client mode hides every MQTT view and disables the service even when the
    // stored MQTT configuration is enabled; the stored flag is preserved so
    // switching back to server/off re-enables it.
    enabled = config.mqtt.enabled && !config.remote.clientMode;

    if (!enabled) {
        if (mqttClient.connected()) mqttClient.disconnect();
        logInfo(config.remote.clientMode
                ? "MQTT disabled in client mode"
                : "MQTT disabled in configuration");
        return;
    }

    // New settings: leave the old broker and announce everything again
    if (connectedSettings.length() > 0 && connectedSettings != brokerSettings()) {
        if (mqttClient.connected()) mqttClient.disconnect();
        connectedSettings = "";
        if (discoverySent)
            discoveryPwrNeeded = discoveryBatNeeded = discoveryStatNeeded = true;
    }
    retryNow();

    wifiClient.setConnectionTimeout(CONNECT_TIMEOUT_MS);
    mqttClient.setSocketTimeout(REPLY_TIMEOUT_S);
    mqttClient.setServer(config.mqtt.server.c_str(), config.mqtt.port);
    mqttClient.setBufferSize(2048);

    // Discovery darf NICHT automatisch starten
    discoveryPhase = DISC_IDLE;
    discoveryActive = false;

    logInfo("MQTT: BufferSize set to 2048 bytes");
}


/* ---------------------------------------------------------------------------
   CONNECT
   ---------------------------------------------------------------------------
   Attempts to connect to the MQTT broker and sets the wait until the next
   attempt. loop() calls it once WiFi has been stable for 10 seconds.
--------------------------------------------------------------------------- */
bool PyMqtt::connect() {
    if (!enabled) return false;
    if (WiFi.status() != WL_CONNECTED) return false;

    String clientId = "PylontechMonitor-" + String((uint32_t)ESP.getEfuseMac());

    bool ok = mqttClient.connect(
        clientId.c_str(),
        config.mqtt.user.c_str(),
        config.mqtt.pass.c_str()
    );

    lastReconnectAttempt = millis();

    if (ok) {
        failedAttempts    = 0;
        reconnectWait     = RECONNECT_WAIT_MS;
        connectedSettings = brokerSettings();
        logInfo("MQTT connected as " + clientId);
    } else {
        const uint8_t last = sizeof(RETRY_WAIT_MS) / sizeof(RETRY_WAIT_MS[0]) - 1;
        reconnectWait = RETRY_WAIT_MS[failedAttempts < last ? failedAttempts : last];
        if (failedAttempts < last) failedAttempts++;
        logWarn("MQTT connection failed, next attempt in " + String(reconnectWait / 1000) + " s");
    }

    return ok;
}

/* ---------------------------------------------------------------------------
   LOOP (Task 2)
   ---------------------------------------------------------------------------
   Main MQTT loop:
   - Handles reconnects
   - Publishes PWR/BAT/STAT data
   - Runs discovery state machine
--------------------------------------------------------------------------- */
void PyMqtt::loop() {
    // Client mode disables the MQTT service immediately: drop any broker
    // connection and return. On switching back to server/off, sync with the
    // stored config flag so an enabled broker resumes without a reboot.
    if (config.remote.clientMode) {
        if (mqttClient.connected()) mqttClient.disconnect();
        enabled = false;
        return;
    }

    if (!enabled && config.mqtt.enabled) {
        begin();
    } else if (enabled && !config.mqtt.enabled) {
        begin();
        return;
    }

    if (!enabled) return;

    // Double-buffer
    PwrBuffer* pwr  = pwrUseA  ? &pwrA  : &pwrB;
    BatBuffer* bat  = batUseA  ? &batA  : &batB;
    StatBuffer* stat = statUseA ? &statA : &statB;

    // WiFi check
    if (WiFi.status() != WL_CONNECTED) {
        wifiConnectedSince = 0;
        retryNow();
        return;
    }
    if (wifiConnectedSince == 0) wifiConnectedSince = millis();

    // MQTT reconnect, 10 seconds after WiFi connects at the earliest
    if (!mqttClient.connected()) {
        if (millis() - wifiConnectedSince >= 10000 &&
            millis() - lastReconnectAttempt >= reconnectWait)
            connect();
        return;
    }

    // ---------------------------------------------------------
    // DISCOVERY TRIGGER (NEU: startet IMMER, wenn Flag gesetzt)
    // ---------------------------------------------------------
    if (discoveryPwrNeeded || discoveryBatNeeded || discoveryStatNeeded) {

        logInfo("MQTT: Discovery start requested");

        discoveryPhase = DISC_STACK;
        discoveryActive = true;
        discoverySent = true;

        discoveryPwrNeeded  = false;
        discoveryBatNeeded  = false;
        discoveryStatNeeded = false;
    }

    // ---------------------------------------------------------
    // PUBLISH PWR (Stack mode vs Hub mode)
    // ---------------------------------------------------------

    if (parserHasData) {

        if (g_batteryMode == BatteryMode::STACK) {
            // Original behavior
            publishStack(pwr->stack);

            for (const auto& mod : pwr->modules) {
                if (!mod.present) continue;
                publishBat(mod.index, mod);
            }
        }
        else if (g_batteryMode == BatteryMode::HUB) {
            // NEW: Hub publishing
            py_mqtt_hub.publishHubStacks(lastParsedHub);
            py_mqtt_hub.publishHubModules(pwr->modules);
        }

        parserHasData = false;
    }

    // ---------------------------------------------------------
    // PUBLISH BAT CELLS
    // ---------------------------------------------------------
    if (batParserHasData) {
        // Re-read the front buffer here (it may have toggled since the top of the
        // loop) and publish under the frame's own module index, not a shared one.
        bat = batUseA ? &batA : &batB;
        publishBatCells(bat->moduleIndex, bat->cells, bat->header);
        batParserHasData = false;
    }

    // ---------------------------------------------------------
    // PUBLISH STAT
    // ---------------------------------------------------------
    if (statParserHasData) {
        publishStat(statParserModuleIndex, stat->stat);
        statParserHasData = false;
    }

    // ---------------------------------------------------------
    // DISCOVERY STATE MACHINE
    // ---------------------------------------------------------
    handleDiscoveryStep(*pwr, *bat, *stat);

    mqttClient.loop();
}


/* ---------------------------------------------------------------------------
   DISCOVERY STATE MACHINE
   ---------------------------------------------------------------------------
   Steps through the Home Assistant discovery entities for stack, PWR, BAT and
   STAT one per call, driven by the discovery*Needed flags.
--------------------------------------------------------------------------- */
void PyMqtt::handleDiscoveryStep(
    const PwrBuffer& pwr,
    const BatBuffer& bat,
    const StatBuffer& stat
) {
    if (!enabled || !mqttClient.connected()) return;
    // ---------------------------------------------------------
    // HUB DISCOVERY OVERRIDE
    // ---------------------------------------------------------
    if (g_batteryMode == BatteryMode::HUB) {
        // Only when requested: this runs on every pass of the loop
        if (discoveryPhase == DISC_IDLE || discoveryPhase == DISC_DONE) return;

        py_mqtt_hub.publishHubDiscovery(lastParsedHub);

        // Mark discovery as finished
        discoveryPhase = DISC_DONE;
        discoveryActive = false;

        return;
    }


    switch (discoveryPhase) {

        case DISC_IDLE:
        case DISC_DONE:
            return;

        case DISC_STACK:
            publishDiscoveryStack();
            discoveryPhase = DISC_PWR;
            discPwrIndex = 0;
            return;

        case DISC_PWR:
            if (discPwrIndex >= pwr.modules.size()) {
                discoveryPhase = DISC_BAT;
                discBatModule = 0;
                return;
            }
            if (!pwr.modules[discPwrIndex].present) {
                discPwrIndex++;
                return;
            }
            publishDiscoveryPwrModule(pwr.modules[discPwrIndex].index);
            discPwrIndex++;
            return;

        case DISC_BAT:
            if (discBatModule >= pwr.modules.size()) {
                discoveryPhase = DISC_STAT;
                discStatModule = 0;
                return;
            }
            if (!pwr.modules[discBatModule].present) {
                discBatModule++;
                return;
            }
            for (size_t i = 0; i < bat.cells.size(); i++) {
                publishDiscoveryBatCell(pwr.modules[discBatModule].index, i);
                vTaskDelay(5);
            }
            discBatModule++;
            return;

        case DISC_STAT:
            if (discStatModule >= pwr.modules.size()) {
                discoveryPhase = DISC_DONE;
                return;
            }
            if (!pwr.modules[discStatModule].present) {
                discStatModule++;
                return;
            }
            publishDiscoveryStatModule(pwr.modules[discStatModule].index);
            discStatModule++;
            return;
    }
}

/* ---------------------------------------------------------------------------
   NAME NORMALIZATION
   ---------------------------------------------------------------------------
   Converts display names into safe MQTT/JSON identifiers:
   - Removes spaces and special characters
   - Converts to CamelCase
   - Ensures Home Assistant compatibility
--------------------------------------------------------------------------- */
String PyMqtt::normalizeName(const String& in) {
    String out;
    bool upperNext = true;

    for (char c : in) {
        if (c == ' ' || c == '_' || c == '-' || c == '.') {
            upperNext = true;
            continue;
        }
        if (!isalnum(c)) continue;

        if (upperNext) {
            out += (char)toupper(c);
            upperNext = false;
        } else {
            out += (char)c;
        }
    }
    return out;
}

/* ---------------------------------------------------------------------------
   ID SANITIZER
   ---------------------------------------------------------------------------
   Builds Home Assistant safe identifiers:
   - lowercase
   - only [a-z0-9_]
   - spaces and separators → underscore
--------------------------------------------------------------------------- */
static String sanitizeId(const String& in) {
    String out;
    out.reserve(in.length());
    for (char c : in) {
        if (c >= 'A' && c <= 'Z') {
            out += char(c + 32); // tolower
        } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            out += c;
        } else if (c == '_' || c == '-' || c == ' ' || c == '/' || c == '.') {
            out += '_';
        } else {
            // ignore other characters
        }
    }
    return out;
}

/* ---------------------------------------------------------------------------
   HOME ASSISTANT TEMPLATE
   ---------------------------------------------------------------------------
   Reads the value with that JSON key. The key can come from the user or the
   battery: value_json.Name is not valid with spaces, dots or a first digit.
--------------------------------------------------------------------------- */
static String valueTemplate(String key) {
    key.replace("\\", "\\\\");
    key.replace("'", "\\'");
    return "{{ value_json['" + key + "'] }}";
}

/* ---------------------------------------------------------------------------
   DECIMAL PRECISION BASED ON UNIT
--------------------------------------------------------------------------- */
int PyMqtt::decimalsForUnit(const String& unit) {
    if (unit == "V")  return 3;   // voltage
    if (unit == "A")  return 3;   // current
    if (unit == "°C" || unit == "°F") return 1;   // temperature
    if (unit == "%")  return 0;   // percentage
    if (unit == "Ah") return 3;   // capacity
    return 0;                     // default
}

/* ---------------------------------------------------------------------------
   FAHRENHEIT OPTION
   ---------------------------------------------------------------------------
   Values and discovery must agree: convert and label only through these two.
--------------------------------------------------------------------------- */
String PyMqtt::publishedUnit(const String& unit) {
    return (unit == "°C" && config.battery.useFahrenheit) ? String("°F") : unit;
}

float PyMqtt::publishedTemperature(float celsius) {
    if (!config.battery.useFahrenheit) return celsius;
    return roundf((celsius * 1.8f + 32.0f) * 10.0f) / 10.0f;
}

/* ---------------------------------------------------------------------------
   DEVICE CLASS BASED ON UNIT
--------------------------------------------------------------------------- */
String PyMqtt::deviceClassForUnit(const String& unit) {
    if (unit == "V")  return "voltage";
    if (unit == "A")  return "current";
    if (unit == "°C" || unit == "°F") return "temperature";
    if (unit == "%")  return "battery";
    return "";
}

/* ---------------------------------------------------------------------------
   COMPUTE VALUE (NUMERIC OR TEXT)
--------------------------------------------------------------------------- */
String PyMqtt::computeValue(const String& raw, const FieldConfig& fc) {

    // Time fields → always text
    if (fc.factor == "date" || fc.unit == "timestamp")
        return raw;

    // Text fields → unchanged
    if (fc.factor == "text")
        return raw;

    // Numeric conversion
    float factor = fc.factor.toFloat();
    float valueC = raw.toFloat() * factor;

    // Time fields → convert "YYYY-MM-DD HH:MM:SS" → "YYYY-MM-DDTHH:MM:SS"
    if (fc.factor == "date" || fc.unit == "timestamp") {
        String iso = raw;
        iso.replace(" ", "T");
        return iso;
    }


    if (fc.unit == "°C")
        return String(publishedTemperature(valueC), decimalsForUnit(fc.unit));

    return String(valueC, decimalsForUnit(fc.unit));
}

String getStackHealthState() {
    HealthLock lock(healthMutex);
    if (!health.errorModules.empty()) return "ERROR";
    if (!health.warnModules.empty())  return "WARN";
    return "OK";
}

String getModuleStatusString() {
    HealthLock lock(healthMutex);
    String out = "";
    for (auto &m : health.modules) {
        if (m.status == "Error")       out += "2";
        else if (m.status == "Warning") out += "1";
        else                            out += "0";
    }
    return out;
}


/* ---------------------------------------------------------------------------
   PUBLISH STACK JSON
--------------------------------------------------------------------------- */
void PyMqtt::publishStack(const BatteryStack& stack) {
    if (!enabled || !mqttClient.connected() || !parserHasData) return;

    String topic = config.mqtt.prefix + "/" + config.mqtt.topicStack;

    JsonDocument doc;
    doc["StackVoltAvg"] = stack.avgVoltage_mV / 1000.0f;
    doc["StackCurrSum"] = stack.totalCurrent_mA / 1000.0f;
    doc["StackTempMax"] = publishedTemperature(stack.temperature / 1000.0f);
    doc["BatteryCount"] = stack.batteryCount;

    // Health-State
    doc["HealthState"] = getStackHealthState();

    // Compact module status
    doc["ModuleState"] = getModuleStatusString();

    String payload;
    serializeJson(doc, payload);

    mqttClient.publish(topic.c_str(), payload.c_str());
}


/* ---------------------------------------------------------------------------
   PUBLISH PWR MODULE JSON
--------------------------------------------------------------------------- */
void PyMqtt::publishBat(int index, const BatteryModule& mod) {
    if (!enabled || !mqttClient.connected() || !parserHasData || !mod.present)
        return;

    String subtopic = config.mqtt.topicPwr;
    String topic = config.mqtt.prefix + "/" + subtopic + "/" + String(index);

    JsonDocument doc;

    for (auto &kv : config.battery.fieldsPwr) {
        const String& fieldName = kv.first;
        const FieldConfig& fc = kv.second;

        if (!fc.mqtt) continue;

        const String *raw = mod.fields.get(fieldName);
        if (!raw) continue;

        String display = normalizeName(fc.display);
        String value = computeValue(*raw, fc);

        doc[display] = value.c_str();

    }

    config.lastMqttContact = config.getCurrentTimeString();

    if (doc.isNull()) return;   // no marked fields

    String payload;
    serializeJson(doc, payload);

    if (!mqttClient.publish(topic.c_str(), payload.c_str()))
        logWarn("MQTT publish failed: " + topic);
}

/* ---------------------------------------------------------------------------
   PUBLISH BAT CELLS JSON
--------------------------------------------------------------------------- */
void PyMqtt::publishBatCells(int moduleIndex, const std::vector<BatData>& batCells, const std::vector<String>& header) {
    if (!enabled || !mqttClient.connected()) return;
    if (batCells.empty()) return;

    String subtopic = config.mqtt.topicBat;

    for (const auto& cell : batCells) {

        JsonDocument doc;

        for (size_t i = 0; i < header.size() && i < cell.values.size(); i++) {
            if (!config.battery.fieldsBat.count(header[i])) continue;
            const FieldConfig &fc = config.battery.fieldsBat[header[i]];
            if (!fc.mqtt) continue;

            // IMPORTANT:
            // Discovery uses fc.display as JSON key → publisher must do the same
            String key   = fc.display;
            String value = computeValue(cell.values[i], fc);

            doc[key] = value;
        }

        if (doc.isNull()) continue;   // no marked fields

        String payload;
        serializeJson(doc, payload);

        // Cells are 1-based everywhere users see them (web C1..CN, TFT, Health,
        // SD export); MQTT/HA follow the same convention.
        String topic =
            config.mqtt.prefix + "/" + subtopic + "/" +
            String(moduleIndex) + "/" +
            config.mqtt.cellPrefix + String(cell.cellIndex + 1);

        mqttClient.publish(topic.c_str(), payload.c_str());
    }
}

/* ---------------------------------------------------------------------------
   PUBLISH STAT JSON
--------------------------------------------------------------------------- */
void PyMqtt::publishStat(int moduleIndex, const StatData& stat) {
    if (!enabled || !mqttClient.connected()) return;
    if (!config.battery.enableStat) return;
    if (stat.fields.empty()) return;

    String subtopic = config.mqtt.topicStat;
    String topic = config.mqtt.prefix + "/" + subtopic + "/" + String(moduleIndex);

    JsonDocument doc;

    for (auto &f : stat.fields) {

        if (!config.battery.fieldsStat.count(f.name)) continue;
        const FieldConfig &fc = config.battery.fieldsStat[f.name];
        if (!fc.mqtt) continue;

        String display = normalizeName(fc.display);
        String value = computeValue(f.raw, fc);

        doc[display] = value.c_str();

    }

    if (doc.isNull()) return;   // no marked fields

    String payload;
    serializeJson(doc, payload);

    if (!mqttClient.publish(topic.c_str(), payload.c_str()))
        logWarn("MQTT publish failed: " + topic);
}
/* ---------------------------------------------------------------------------
   ADD DISCOVERY METADATA (unit, device_class, precision)
--------------------------------------------------------------------------- */
void PyMqtt::addDiscoveryMeta(
    JsonDocument& doc,
    const FieldConfig& fc
) {
    // Time fields → no metadata
    if (fc.factor == "date" || fc.unit == "timestamp")
        return;

    // Numeric fields
    String unit = publishedUnit(fc.unit);
    int dec = decimalsForUnit(unit);
    String devClass = deviceClassForUnit(unit);

    if (devClass.length() > 0)
        doc["device_class"] = devClass;

    if (unit.length() > 0)
        doc["unit_of_measurement"] = unit;

    doc["state_class"] = "measurement";
    doc["suggested_display_precision"] = dec;
}

/* ---------------------------------------------------------------------------
   DISCOVERY: STACK
--------------------------------------------------------------------------- */
void PyMqtt::publishDiscoveryStack() {
    if (!enabled || !mqttClient.connected()) return;

    String prefix = config.mqtt.prefix;
    String sub    = config.mqtt.topicStack;
    String stateTopic = prefix + "/" + sub;

    // Cleaned prefix for IDs
    String prefixId = sanitizeId(prefix);

    JsonDocument docStack;
    docStack["StackVoltAvg"] = lastParsedStack.avgVoltage_mV / 1000.0f;
    docStack["StackCurrSum"] = lastParsedStack.totalCurrent_mA / 1000.0f;
    docStack["StackTempMax"] = lastParsedStack.temperature / 1000.0f;
    docStack["BatteryCount"] = lastParsedStack.batteryCount;

    for (JsonPair kv : docStack.as<JsonObject>()) {

        String key = kv.key().c_str();   // e.g. "StackVoltAvg"
        String fullName = key;           // Display name in HA

        // Build unique_id from cleaned prefix + key
        String uniqueId = prefixId + "_stack_" + sanitizeId(key);

        String discTopic = "homeassistant/sensor/" + uniqueId + "/config";

        JsonDocument doc;

        // Visible name in HA (unchanged)
        doc["name"]   = fullName;
        doc["uniq_id"] = uniqueId;
        doc["default_entity_id"] = "sensor." + uniqueId;

        doc["state_topic"]    = stateTopic;
        doc["value_template"] = "{{ value_json." + key + " }}";

        // Unit detection
        String unit = "";
        if (key == "StackVoltAvg") unit = "V";
        else if (key == "StackCurrSum") unit = "A";
        else if (key == "StackTempMax") unit = publishedUnit("°C");
        else if (key == "BatteryCount") unit = "";

        // Suggested precision only if different from HA default (0)
        if (precisionDiffersFromDefault(unit)) {
            doc["suggested_display_precision"] = precisionForUnit(unit);
        }

        // Device class + unit
        if (unit == "V") {
            doc["device_class"] = "voltage";
            doc["unit_of_measurement"] = "V";
        }
        else if (unit == "A") {
            doc["device_class"] = "current";
            doc["unit_of_measurement"] = "A";
        }
        else if (unit == "°C" || unit == "°F") {
            doc["device_class"] = "temperature";
            doc["unit_of_measurement"] = unit;
        }

        doc["state_class"] = "measurement";

        JsonObject dev = doc["dev"].to<JsonObject>();
        dev["ids"]  = prefixId;          // Device ID also cleaned
        dev["name"] = prefix + " Stack"; // visible name unchanged

        String payload;
        serializeJson(doc, payload);

        mqttClient.publish(discTopic.c_str(), payload.c_str(), true);

        vTaskDelay(5);
    }
// ---------------------------------------------------------
// DISCOVERY: HealthState
// ---------------------------------------------------------
{
    String key = "HealthState";
    String uniqueId = prefixId + "_stack_healthstate";
    String discTopic = "homeassistant/sensor/" + uniqueId + "/config";

    JsonDocument doc;
    doc["name"] = "Health State";
    doc["uniq_id"] = uniqueId;
    doc["default_entity_id"] = "sensor." + uniqueId;

    doc["state_topic"] = stateTopic;
    doc["value_template"] = "{{ value_json.HealthState }}";

    doc["icon"] = "mdi:heart-pulse";
    doc["dev"]["ids"] = prefixId;
    doc["dev"]["name"] = prefix + " Stack";

    String payload;
    serializeJson(doc, payload);
    mqttClient.publish(discTopic.c_str(), payload.c_str(), true);
}

// ---------------------------------------------------------
// DISCOVERY: ModuleState
// ---------------------------------------------------------
{
    String key = "ModuleState";
    String uniqueId = prefixId + "_stack_modulestate";
    String discTopic = "homeassistant/sensor/" + uniqueId + "/config";

    JsonDocument doc;
    doc["name"] = "Module State";
    doc["uniq_id"] = uniqueId;
    doc["default_entity_id"] = "sensor." + uniqueId;

    doc["state_topic"] = stateTopic;
    doc["value_template"] = "{{ value_json.ModuleState }}";

    doc["icon"] = "mdi:battery-heart-variant";
    doc["dev"]["ids"] = prefixId;
    doc["dev"]["name"] = prefix + " Stack";

    String payload;
    serializeJson(doc, payload);
    mqttClient.publish(discTopic.c_str(), payload.c_str(), true);
}
}

/* ---------------------------------------------------------------------------
   DISCOVERY: PWR MODULE
   ---------------------------------------------------------------------------
   - Visible names (doc["name"]) remain exactly as user entered them
   - unique_id, default_entity_id, dev.ids are sanitized for HA compatibility
   - JSON keys use normalizeName(fc.display) exactly like publishBat()
   - Text + Date fields send NO metadata (HA would reject them otherwise)
--------------------------------------------------------------------------- */
void PyMqtt::publishDiscoveryPwrModule(int moduleIndex) {
    if (!enabled || !mqttClient.connected()) return;

    String prefix      = config.mqtt.prefix;        // visible
    String prefixId    = sanitizeId(prefix);        // HA-safe
    String subtopic    = config.mqtt.topicPwr;      // visible
    String subtopicId  = sanitizeId(subtopic);      // HA-safe
    String stateTopic  = prefix + "/" + subtopic + "/" + String(moduleIndex);

    for (auto &kv : config.battery.fieldsPwr) {

        const FieldConfig& fc   = kv.second;

        if (!fc.mqtt) continue;

        // JSON key used by publisher
        String displayKey = normalizeName(fc.display);

        // Visible name in HA
        String friendly = fc.display;

        // Build unique_id (HA-safe)
        String uniqueId =
            prefixId + "_" +
            subtopicId + "_" +
            String(moduleIndex) + "_" +
            sanitizeId(displayKey);

        // Discovery topic
        String discTopic =
            "homeassistant/sensor/" + uniqueId + "/config";

        JsonDocument doc;

        // Visible name in HA (unchanged)
        doc["name"]    = friendly;
        doc["uniq_id"] = uniqueId;
        doc["default_entity_id"] = "sensor." + uniqueId;

        // State topic
        doc["state_topic"] = stateTopic;

        // Template must match publisher JSON key
        doc["value_template"] =
            valueTemplate(displayKey);

        /* ---------------------------------------------------------
           TEXT FIELDS → no metadata at all
        --------------------------------------------------------- */
        if (fc.factor == "text") {
            // No device_class, no unit, no precision, no state_class
        }

        /* ---------------------------------------------------------
           DATE/TIMESTAMP → treat as text
           (Publisher already converts " " → "T")
        --------------------------------------------------------- */
        else if (fc.factor == "date" || fc.unit == "timestamp") {
            // Also no metadata
        }

        /* ---------------------------------------------------------
           NUMERIC FIELDS → normal metadata
        --------------------------------------------------------- */
        else {
            addDiscoveryMeta(doc, fc);
        }

        // Device block
        JsonObject dev = doc["dev"].to<JsonObject>();
        dev["ids"]  = prefixId + "_pwr_" + String(moduleIndex);
        dev["name"] = prefix + " PWR " + String(moduleIndex);

        // Publish retained
        String payload;
        serializeJson(doc, payload);
        mqttClient.publish(discTopic.c_str(), payload.c_str(), true);

        vTaskDelay(5);
    }
}
/* ---------------------------------------------------------------------------
   DISCOVERY: BAT CELL FIELD
--------------------------------------------------------------------------- */
/* ---------------------------------------------------------------------------
   DISCOVERY: BAT CELL FIELD
   ---------------------------------------------------------------------------
   - Visible names (doc["name"]) remain exactly as user entered them
   - unique_id, default_entity_id, dev.ids are sanitized for HA compatibility
   - JSON keys use fc.display exactly like publishBatCells()
--------------------------------------------------------------------------- */
void PyMqtt::publishDiscoveryBatCell(int moduleIndex, int cellIndex) {
    if (!enabled || !mqttClient.connected()) return;

    String prefix      = config.mqtt.prefix;        // visible
    String prefixId    = sanitizeId(prefix);        // HA-safe
    String subtopic    = config.mqtt.topicBat;      // visible
    String subtopicId  = sanitizeId(subtopic);      // HA-safe

    String stateTopic =
        prefix + "/" + subtopic + "/" +
        String(moduleIndex) + "/" +
        config.mqtt.cellPrefix + String(cellIndex + 1);

    for (auto &kv : config.battery.fieldsBat) {

        const FieldConfig& fc   = kv.second;
        if (!fc.mqtt) continue;

        // JSON key used by publisher (BAT uses fc.display directly)
        String key = fc.display;

        // Visible name in HA
        String friendly = "Cell " + String(cellIndex + 1) + " " + fc.display;

        // Build unique_id (HA-safe)
        String uniqueId =
            prefixId + "_" +
            subtopicId + "_" +
            String(moduleIndex) + "_cell" +
            String(cellIndex + 1) + "_" +
            sanitizeId(key);

        // Discovery topic
        String discTopic =
            "homeassistant/sensor/" + uniqueId + "/config";

        JsonDocument doc;

        // Visible name in HA (unchanged)
        doc["name"]    = friendly;
        doc["uniq_id"] = uniqueId;
        doc["default_entity_id"] = "sensor." + uniqueId;

        // State topic
        doc["state_topic"] = stateTopic;

        // Template must match publisher JSON key
        doc["value_template"] =
            valueTemplate(key);

        // Unit + device_class + precision
        bool isNumeric =
            !(fc.factor == "text" ||
              fc.factor == "date" ||
              fc.unit   == "timestamp");

        if (isNumeric) {
            if (precisionDiffersFromDefault(fc.unit))
                doc["suggested_display_precision"] = precisionForUnit(fc.unit);

            if (fc.unit == "V")  doc["device_class"] = "voltage";
            if (fc.unit == "A")  doc["device_class"] = "current";
            if (fc.unit == "°C") doc["device_class"] = "temperature";
            if (fc.unit == "%")  doc["device_class"] = "battery";
            // No device_class for "Ah": Home Assistant has none for that unit

            if (fc.unit.length() > 0)
                doc["unit_of_measurement"] = publishedUnit(fc.unit);

            doc["state_class"] = "measurement";
        }

        // Device block
        JsonObject dev = doc["dev"].to<JsonObject>();
        dev["ids"]  = prefixId + "_bat_" + String(moduleIndex);
        dev["name"] = prefix + " BAT " + String(moduleIndex);

        // Publish retained
        String payload;
        serializeJson(doc, payload);
        mqttClient.publish(discTopic.c_str(), payload.c_str(), true);

        vTaskDelay(5);
    }
}
/* ---------------------------------------------------------------------------
   DISCOVERY: STAT FIELD
--------------------------------------------------------------------------- */
/* ---------------------------------------------------------------------------
   DISCOVERY: STAT MODULE
   ---------------------------------------------------------------------------
   - Visible names (doc["name"]) remain exactly as user entered them
   - unique_id, default_entity_id, dev.ids are sanitized for HA compatibility
   - JSON keys use normalizeName(fc.display) exactly like publishStat()
--------------------------------------------------------------------------- */
void PyMqtt::publishDiscoveryStatModule(int moduleIndex) {
    if (!enabled || !mqttClient.connected()) return;
    if (!config.battery.enableStat) return;

    String prefix      = config.mqtt.prefix;        // visible
    String prefixId    = sanitizeId(prefix);        // HA-safe
    String subtopic    = config.mqtt.topicStat;     // visible
    String subtopicId  = sanitizeId(subtopic);      // HA-safe

    String stateTopic =
        prefix + "/" + subtopic + "/" + String(moduleIndex);

    for (auto &kv : config.battery.fieldsStat) {

        const FieldConfig& fc   = kv.second;
        if (!fc.mqtt) continue;

        // JSON key used by publisher
        String displayKey = normalizeName(fc.display);

        // Visible name in HA
        String friendly = fc.display;

        // Build unique_id (HA-safe)
        String uniqueId =
            prefixId + "_" +
            subtopicId + "_" +
            String(moduleIndex) + "_" +
            sanitizeId(displayKey);

        // Discovery topic
        String discTopic =
            "homeassistant/sensor/" + uniqueId + "/config";

        JsonDocument doc;

        // Visible name in HA (unchanged)
        doc["name"]    = friendly;
        doc["uniq_id"] = uniqueId;
        doc["default_entity_id"] = "sensor." + uniqueId;

        // State topic
        doc["state_topic"] = stateTopic;

        // Template must match publisher JSON key
        doc["value_template"] =
            valueTemplate(displayKey);

        // Unit + device_class + precision
        addDiscoveryMeta(doc, fc);

        // Device block
        JsonObject dev = doc["dev"].to<JsonObject>();
        dev["ids"]  = prefixId + "_stat_" + String(moduleIndex);
        dev["name"] = prefix + " STAT " + String(moduleIndex);

        // Publish retained
        String payload;
        serializeJson(doc, payload);
        mqttClient.publish(discTopic.c_str(), payload.c_str(), true);

        vTaskDelay(5);
    }
}