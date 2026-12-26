#pragma once
#include "api_core.h"
#include <ArduinoJson.h>
#include "../py_wifimanager.h"
#include "../py_mqtt.h"
#include "../py_display.h"
#include "../config.h"

extern PyMqtt py_mqtt;

// ---------------------------------------------------------
// WiFi API
// ---------------------------------------------------------
static void apiWifiGet() {
    WifiStatus s = WiFiManagerModule::getStatus();

    JsonDocument doc;
    doc["connected"] = s.connected;
    doc["ssid"]      = s.ssid;
    doc["rssi"]      = s.rssi;
    doc["ip"]        = s.ip;
    doc["mac"]       = s.mac;
    doc["enabled"]   = config.wifiEnabled;

    String out;
    serializeJson(doc, out);
    apiJson(out);
}

static void apiWifiPost() {
    if (!server.hasArg("plain"))
        return apiError(400, F("Missing body"));

    JsonDocument req;
    if (deserializeJson(req, server.arg("plain")))
        return apiError(400, F("Invalid JSON"));

    String ssid = req["ssid"] | "";
    String pass = req["pass"] | "";

    if (ssid.isEmpty())
        return apiError(400, F("SSID missing"));

    WiFiManagerModule::connect(ssid, pass);
    apiText(F("Connecting…"));
}

static void apiWifiScan() {
    apiJson(WiFiManagerModule::scanJson());
}

// Enable / disable the WiFi radio. Disabling persists the flag, sends the
// response (so it reaches the browser) and only then defers the radio stop.
static void apiWifiSetEnabled() {
    if (!server.hasArg("plain"))
        return apiError(400, F("Missing body"));

    JsonDocument req;
    if (deserializeJson(req, server.arg("plain")))
        return apiError(400, F("Invalid JSON"));

    bool en = req["enabled"] | false;

    if (en) {
        WiFiManagerModule::enable();
    } else {
        config.wifiEnabled = false;
        config.save();
    }

    JsonDocument doc;
    doc["ok"]      = true;
    doc["enabled"] = en;

    String out;
    serializeJson(doc, out);
    apiJson(out);

    // Trigger the deferred stop only after the response is queued.
    if (!en) {
        WiFiManagerModule::requestDisable();
    }
}

// ---------------------------------------------------------
// ACCESS POINT API (optional AP password)
// ---------------------------------------------------------
// WPA2 passphrase: 8-63 printable ASCII characters.
static bool isValidApPassword(const String& pass) {
    if (pass.length() < 8 || pass.length() > 63) return false;
    for (size_t i = 0; i < pass.length(); i++) {
        if (pass[i] < 0x20 || pass[i] > 0x7E) return false;
    }
    return true;
}

static void apiApGet() {
    JsonDocument doc;
    doc["ssid"]            = config.apSSID;
    doc["passwordEnabled"] = config.apPassEnabled;
    doc["hasPassword"]     = config.apPass.length() > 0;   // never the value itself

    String out;
    serializeJson(doc, out);
    apiJson(out);
}

static void apiApPost() {
    if (!server.hasArg("plain"))
        return apiError(400, F("Missing body"));

    JsonDocument req;
    if (deserializeJson(req, server.arg("plain")))
        return apiError(400, F("Invalid JSON"));

    // A present field of the wrong type (null included) must fail: silently
    // ignoring it would report a security change that never happened.
    if (!req.is<JsonObject>() ||
        (req["passwordEnabled"].is<JsonVariant>() && !req["passwordEnabled"].is<bool>()) ||
        (req["password"].is<JsonVariant>() && !req["password"].is<const char*>()))
        return apiError(400, F("Invalid JSON"));

    bool       enabled = req["passwordEnabled"] | config.apPassEnabled;
    JsonString rawPass = req["password"].as<JsonString>();
    String     pass    = req["password"] | "";

    // An embedded NUL would truncate the password without notice.
    if (rawPass.size() != pass.length())
        return apiError(400, F("AP password must be 8-63 printable ASCII characters"));

    // An empty password keeps the stored one, like the MQTT password.
    if (pass.isEmpty()) pass = config.apPass;
    else if (!isValidApPassword(pass))
        return apiError(400, F("AP password must be 8-63 printable ASCII characters"));

    if (enabled && pass.isEmpty())
        return apiError(400, F("AP password required"));

    // Restarting the AP drops its clients: only do it when the effective
    // security really changes.
    bool restartAp = (enabled != config.apPassEnabled) ||
                     (enabled && pass != config.apPass);

    config.apPassEnabled = enabled;
    config.apPass        = pass;
    config.save();

    apiText(F("Access point saved"));
    if (restartAp) WiFiManagerModule::requestApRestart();
}

// ---------------------------------------------------------
// MQTT API
// ---------------------------------------------------------
static void apiMqttGet() {
    if (config.remote.clientMode)
        return apiError(409, F("MQTT is disabled in client mode"));

    JsonDocument doc;

    doc["enabled"] = config.mqtt.enabled;
    doc["server"]  = config.mqtt.server;
    doc["port"]    = config.mqtt.port;
    doc["user"]    = config.mqtt.user;
    doc["topic"]   = config.mqtt.prefix;

    String out;
    serializeJson(doc, out);
    apiJson(out);
}

static void apiMqttPost() {
    if (config.remote.clientMode)
        return apiError(409, F("MQTT is disabled in client mode"));

    if (!server.hasArg("plain"))
        return apiError(400, F("Missing body"));

    JsonDocument req;
    if (deserializeJson(req, server.arg("plain")))
        return apiError(400, F("Invalid JSON"));

    config.mqtt.enabled = req["enabled"] | false;
    config.mqtt.server  = req["server"]  | "";
    config.mqtt.port    = req["port"]    | 1883;
    config.mqtt.user    = req["user"]    | "";

    String pass = req["pass"] | "";
    if (!pass.isEmpty()) config.mqtt.pass = pass;

    config.mqtt.prefix = req["topic"] | "Pylontech";

    config.save();
    py_mqtt.begin();

    apiText(F("MQTT saved"));
}

// ---------------------------------------------------------
// TIME / NTP API
// ---------------------------------------------------------
static void apiTimeGet() {
    JsonDocument doc;

    doc["manual_mode"]     = config.manual_mode;
    doc["manual_date"]     = config.manual_date;
    doc["manual_time"]     = config.manual_time;

    doc["use_gateway_ntp"] = config.use_gateway_ntp;
    doc["manual_ntp"]      = config.manual_ntp;
    doc["server"]          = config.ntpServer;
    doc["server_in_use"]   = WiFiManagerModule::ntpServerInUse();

    doc["timezone"]        = config.timezone;

    String out;
    serializeJson(doc, out);
    apiJson(out);
}

static void apiTimePost() {
    if (!server.hasArg("plain"))
        return apiError(400, F("Missing body"));

    JsonDocument req;
    if (deserializeJson(req, server.arg("plain")))
        return apiError(400, F("Invalid JSON"));

    config.manual_mode     = req["manual_mode"]     | false;
    config.manual_date     = req["manual_date"]     | "";
    config.manual_time     = req["manual_time"]     | "";

    config.use_gateway_ntp = req["use_gateway_ntp"] | false;
    config.manual_ntp      = req["manual_ntp"]      | true;
    String ntp             = req["server"]          | config.ntpServer;
    ntp.trim();
    config.ntpServer       = ntp.length() > 0 ? ntp : String("pool.ntp.org");

    config.timezone        = req["timezone"]        | "Africa/Casablanca";

    config.save();

    // Before the manual clock, which is read in the new timezone
    WiFiManagerModule::applyTimeSettings();

    // Apply the manual clock immediately when manual mode is enabled and a
    // complete date + time were supplied (the UI sends YYYY-MM-DD / HH:MM).
    // Without this the clock stays unset and NTP is skipped in manual mode.
    if (config.manual_mode &&
        config.manual_date.length() > 0 &&
        config.manual_time.length() > 0) {
        int y, mo, d, h, mi;
        if (sscanf(config.manual_date.c_str(), "%d-%d-%d", &y, &mo, &d) == 3 &&
            sscanf(config.manual_time.c_str(), "%d:%d", &h, &mi) == 2) {
            WiFiManagerModule::setManualTime(y, mo, d, h, mi);
        }
    }

    apiText(F("Time saved"));
}

// ---------------------------------------------------------
// NETWORK API
// ---------------------------------------------------------
static void apiNetworkGet() {
    JsonDocument doc;

    doc["dhcp"] = !config.useStaticIP;
    doc["ip"]   = config.ipAddr;
    doc["mask"] = config.subnetMask;
    doc["gw"]   = config.gateway;
    doc["dns"]  = config.dns;

    String out;
    serializeJson(doc, out);
    apiJson(out);
}

static void apiNetworkPost() {
    if (!server.hasArg("plain"))
        return apiError(400, F("Missing body"));

    JsonDocument req;
    if (deserializeJson(req, server.arg("plain")))
        return apiError(400, F("Invalid JSON"));

    bool useStatic = !(req["dhcp"] | true);
    String ip      = req["ip"]   | "";
    String mask    = req["mask"] | "";
    String gateway = req["gw"]   | "";
    String dns     = req["dns"]  | "";
    ip.trim();
    mask.trim();
    gateway.trim();
    dns.trim();

    if (useStatic) {
        const char* error = WiFiManagerModule::staticIpError(ip, mask, gateway, dns);
        if (error) return apiError(400, error);
    }

    // Takes effect on the next WiFi connection, so this page is not cut off
    config.useStaticIP = useStatic;
    config.ipAddr      = ip;
    config.subnetMask  = mask;
    config.gateway     = gateway;
    config.dns         = dns;

    config.save();
    apiText(F("Network saved"));
}

// ---------------------------------------------------------
// ARDUINO OTA API (Arduino IDE network port)
// ---------------------------------------------------------
static void apiArduinoOtaGet() {
    JsonDocument doc;
    doc["enabled"] = config.arduinoOtaEnabled;

    String out;
    serializeJson(doc, out);
    apiJson(out);
}

static void apiArduinoOtaPost() {
    if (!server.hasArg("plain"))
        return apiError(400, F("Missing body"));

    JsonDocument req;
    if (deserializeJson(req, server.arg("plain")) || !req["enabled"].is<bool>())
        return apiError(400, F("Invalid JSON"));

    bool en = req["enabled"].as<bool>();
    if (en != config.arduinoOtaEnabled) {
        config.arduinoOtaEnabled = en;
        config.save();
        WiFiManagerModule::requestOtaApply();
    }

    apiArduinoOtaGet();
}

// ---------------------------------------------------------
// PASSWORD API
// ---------------------------------------------------------
// Tells whether the factory password is still in use; never its value.
static void apiPasswordGet() {
    JsonDocument doc;
    doc["isDefault"] = (config.configPassword == DEFAULT_CONFIG_PASSWORD);

    String out;
    serializeJson(doc, out);
    apiJson(out);
}

static void apiPasswordPost() {
    if (!server.hasArg("plain"))
        return apiError(400, F("Missing body"));

    JsonDocument req;
    if (deserializeJson(req, server.arg("plain")))
        return apiError(400, F("Invalid JSON"));

    // Wrong types must fail instead of answering "Password unchanged".
    if (!req.is<JsonObject>() ||
        (req["password"].is<JsonVariant>() && !req["password"].is<const char*>()))
        return apiError(400, F("Invalid JSON"));

    JsonString rawPass = req["password"].as<JsonString>();
    String     pass    = req["password"] | "";

    // An embedded NUL would truncate the password without notice.
    if (rawPass.size() != pass.length())
        return apiError(400, F("Only alphanumeric characters (A-Z a-z 0-9)"));

    pass.trim();

    if (pass.length() == 0)
        return apiText(F("Password unchanged"));

    // Only new passwords are checked: a shorter stored one keeps working.
    if (pass.length() < 8)
        return apiError(400, F("Min 8 characters"));

    if (pass.length() > 20)
        return apiError(400, F("Max 20 characters"));

    for (size_t i = 0; i < pass.length(); i++) {
        if (!isalnum((unsigned char)pass[i]))
            return apiError(400, F("Only alphanumeric characters (A-Z a-z 0-9)"));
    }

    config.configPassword = pass;
    config.save();
    WiFiManagerModule::requestOtaApply();   // ArduinoOTA uses this password too
    apiText(F("Password saved"));
}

// ---------------------------------------------------------
// AUTOMATIC REBOOT API
// ---------------------------------------------------------
static void apiAutorebootGet() {
    JsonDocument doc;

    char time[6];
    snprintf(time, sizeof(time), "%02u:%02u", config.rebootHour, config.rebootMin);

    doc["enabled"] = config.autoReboot;
    doc["time"]    = time;
    doc["days"]    = config.rebootEveryDays;

    String out;
    serializeJson(doc, out);
    apiJson(out);
}

static void apiAutorebootPost() {
    if (!server.hasArg("plain"))
        return apiError(400, F("Missing body"));

    JsonDocument req;
    if (deserializeJson(req, server.arg("plain")))
        return apiError(400, F("Invalid JSON"));

    String time = req["time"] | "";
    int   hour  = -1, min = -1;

    if (time.length() == 5 && time[2] == ':') {
        hour = time.substring(0, 2).toInt();
        min  = time.substring(3, 5).toInt();
    }

    if (hour < 0 || hour > 23 || min < 0 || min > 59)
        return apiError(400, F("Time must be in HH:MM format (00-23 / 00-59)"));

    int days = req["days"] | 1;
    if (days < 1 || days > 365)
        return apiError(400, F("Days must be between 1 and 365"));

    config.autoReboot      = req["enabled"] | false;
    config.rebootHour      = (uint8_t)hour;
    config.rebootMin       = (uint8_t)min;
    config.rebootEveryDays = (uint16_t)days;

    config.save();

    // Clear the schedule anchor so the next matching window reboots; the
    // interval is then counted from that first reboot.
    config.resetRebootAnchor();

    apiText(F("Automatic restart saved"));
}

// ---------------------------------------------------------
// LANGUAGE API
// ---------------------------------------------------------
static void apiLanguageGet() {
    JsonDocument doc;
    doc["language"] = config.language;

    String out;
    serializeJson(doc, out);
    apiJson(out);
}

static void apiLanguagePost() {
    if (!server.hasArg("plain"))
        return apiError(400, F("Missing body"));

    JsonDocument req;
    if (deserializeJson(req, server.arg("plain")))
        return apiError(400, F("Invalid JSON"));

    String lang = req["language"] | "";
    if (lang != "en" && lang != "es")
        return apiError(400, F("Unsupported language"));

    config.language = lang;
    config.save();
    display.setLanguage(lang);

    JsonDocument doc;
    doc["ok"]       = true;
    doc["language"] = lang;

    String out;
    serializeJson(doc, out);
    apiJson(out);
}
