#pragma once

#include <Arduino.h>
#include <WiFiClient.h>

// Polls a remote Pylontech data server and feeds the existing Task 2 display
// and shared cell-store paths. All methods must be called from Task 2 only.
class RemoteMonitor {
public:
    void loop();
    bool clientConnected() const { return connected; }

private:
    bool fetchAndApply(int cellsModule);
    bool probeConnectivity();

    WiFiClient client;
    bool connected = false;
    unsigned long lastPollMs = 0;
    bool lastScreenOn = true;
    int lastCellsModule = 0;   // module whose cells the last request asked for
};

extern RemoteMonitor remoteMonitor;
