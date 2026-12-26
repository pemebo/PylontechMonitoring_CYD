#pragma once
#include <Arduino.h>

struct WifiStatus {
    String mode;
    bool connected;
    String ssid;
    int rssi;
    String ip;
    String mac;
};


namespace WiFiManagerModule {

    void begin();
    void loop();

    void enable();
    void requestDisable();

    void connect(const String& ssid, const String& pass);
    void resetWiFi();

    // Dotted IPv4 address to a number, first octet highest. False if malformed.
    bool parseIPv4(const String& text, uint32_t& value);

    // nullptr if the fixed address settings are usable, else the reason. An
    // empty DNS server is valid: the gateway is used.
    const char* staticIpError(const String& ip, const String& mask,
                              const String& gateway, const String& dns);

    void startTemporaryAP(unsigned long durationMs);

    // Re-create a running AP so new password settings take effect (deferred,
    // the HTTP response must flush first). No-op while the AP is off.
    void requestApRestart();

    // Apply a change of the ArduinoOTA switch or of the web password, which
    // protects it. Executed in loop().
    void requestOtaApply();

    String scanJson();

    // Put saved time settings into effect: timezone at once, NTP if connected.
    void applyTimeSettings();

    // Server given to SNTP; empty before the first sync and in manual time mode.
    String ntpServerInUse();

    void setManualTime(int year, int month, int day, int hour, int minute);

    WifiStatus getStatus();

}