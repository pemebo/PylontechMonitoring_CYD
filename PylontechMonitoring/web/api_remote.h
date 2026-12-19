#pragma once

#include "api_core.h"
#include <ArduinoJson.h>
#include "../config.h"
#include "../py_parser_pwr.h"
#include "../py_cellstore.h"
#include "../py_mqtt.h"

extern AppConfig config;
extern HealthStatus health;
extern PyMqtt py_mqtt;

static bool isValidIPv4(const String& value) {
    int part = 0;
    int octet = 0;
    int digits = 0;

    for (size_t i = 0; i <= value.length(); i++) {
        if (i == value.length() || value[i] == '.') {
            if (digits == 0 || part >= 4) return false;
            if (octet < 0 || octet > 255) return false;
            part++;
            octet = 0;
            digits = 0;
        } else if (value[i] >= '0' && value[i] <= '9') {
            octet = octet * 10 + (value[i] - '0');
            if (octet > 255) return false;
            digits++;
        } else {
            return false;
        }
    }

    return part == 4;
}

static void apiRemoteGet() {
    StaticJsonDocument<256> doc;

    doc["serverMode"] = config.remote.serverMode;
    doc["clientMode"] = config.remote.clientMode;
    doc["serverIp"] = config.remote.serverIp;
    doc["intervalSec"] = config.remote.intervalSec;

    String out;
    serializeJson(doc, out);
    apiJson(out);
}

// Public, read-only battery snapshot for remote clients. Every request builds
// its own document from the current double buffers; no per-client state is kept.
// `?module=N` additionally returns that module's cell payload and cell summary
// (last min/max/delta + today's extremes); without it no cell data is sent so a
// client that is not on the CELLS view never transfers it.
static void apiRemoteData() {
    if (!config.remote.serverMode) {
        return apiError(503, F("Server mode disabled"));
    }

    int cellsModule = 0;
    if (server.hasArg("module")) {
        const String moduleArg = server.arg("module");
        bool digitsOnly = moduleArg.length() > 0;
        for (size_t i = 0; i < moduleArg.length(); i++) {
            if (moduleArg[i] < '0' || moduleArg[i] > '9') {
                digitsOnly = false;
                break;
            }
        }
        if (digitsOnly) {
            const long m = moduleArg.toInt();
            if (m >= 1 && m <= MAX_MODULES) cellsModule = (int)m;
        }
    }

    DynamicJsonDocument doc(16384);
    PwrBuffer *pwr = pwrUseA ? &pwrA : &pwrB;

    JsonObject stack = doc.createNestedObject("stack");
    stack["soc"] = pwr->stack.soc;
    stack["status"] = pwr->stack.status;
    stack["voltage_mV"] = pwr->stack.avgVoltage_mV;
    stack["current_mA"] = pwr->stack.totalCurrent_mA;
    stack["temperature"] = pwr->stack.temperature;
    stack["batteryCount"] = pwr->stack.batteryCount;
    stack["last_update"] = config.lastPwrUpdate;

    JsonArray modules = doc.createNestedArray("modules");
    for (const auto &m : pwr->modules) {
        if (!m.present) continue;

        JsonObject o = modules.createNestedObject();
        o["index"] = m.index;
        o["soc"] = m.soc;
        o["voltage_mV"] = m.voltage_mV;
        o["current_mA"] = m.current_mA;
        o["temperature_mC"] = m.temperature;
        o["present"] = m.present;

        // Cell delta for the MODULES view: PWR reports each module's Vlow and
        // Vhigh (mV), so the min/max cell voltage and their difference come
        // straight from the general module info.
        int cellMin = -1, cellMax = -1, cellDiff = -1;
        const String vlow = m.fields.asString("Vlow");
        const String vhigh = m.fields.asString("Vhigh");
        if (vlow != "-" && vhigh != "-") {
            const int low = vlow.toInt();
            const int high = vhigh.toInt();
            if (low > 1000 && low < 5000 && high > 1000 && high < 5000 &&
                high >= low) {
                cellMin = low;
                cellMax = high;
                cellDiff = high - low;
            }
        }
        o["cellMin_mV"] = cellMin;
        o["cellMax_mV"] = cellMax;
        o["cellDiff_mV"] = cellDiff;
    }

    if (cellsModule > 0) {
        if ((size_t)cellsModule < cellStore.size() && cellStore[cellsModule].have) {
            const ModuleCellStore &store = cellStore[cellsModule];
            JsonArray cells = doc.createNestedArray("cells");
            JsonObject o = cells.createNestedObject();
            o["module"] = store.moduleIndex > 0 ? store.moduleIndex : cellsModule;

            JsonArray values = o.createNestedArray("cells");
            for (const auto &cell : store.cells) {
                JsonObject value = values.createNestedObject();
                value["v"] = cell.volt_mV;
                value["soc"] = cell.soc;
            }
        }

        // Per-module cell summary for the CELLS view: instant min/max/delta and
        // today's extremes (with cell numbers/times only when BAT polling feeds
        // them). Day-validity is decided server-side against its own clock.
        const CellDayStats &st = cellDayStats[cellsModule];
        const bool bat = config.battery.enableBat;
        const int dayKey = config.getCurrentDayKey();
        const bool todayValid = (dayKey >= 0 && st.dayKey == dayKey);

        JsonObject stats = doc.createNestedObject("stats");
        stats["module"] = cellsModule;
        stats["lastMax_mV"] = st.lastMax_mV;
        stats["lastMaxCell"] = bat ? st.lastMaxCell : 0;
        stats["lastMin_mV"] = st.lastMin_mV;
        stats["lastMinCell"] = bat ? st.lastMinCell : 0;
        stats["lastDelta_mV"] = st.lastDelta_mV;
        stats["todayValid"] = todayValid;
        stats["todayMax_mV"] = todayValid ? st.todayMax_mV : -1;
        stats["todayMaxCell"] = (todayValid && bat) ? st.todayMaxCell : 0;
        stats["todayMaxMin"] = (todayValid && bat) ? st.todayMaxMin : -1;
        stats["todayMin_mV"] = todayValid ? st.todayMin_mV : -1;
        stats["todayMinCell"] = (todayValid && bat) ? st.todayMinCell : 0;
        stats["todayMinMin"] = (todayValid && bat) ? st.todayMinMin : -1;
        stats["todayDelta_mV"] = todayValid ? st.todayDelta_mV : -1;
        stats["todayDeltaMin"] = (todayValid && bat) ? st.todayDeltaMin : -1;
    }

    // Established convention (same as /api/dashboard and /api/health): report
    // the event count directly. The endpoint keeps NO state between requests,
    // so several clients can poll it concurrently without interfering.
    doc["events"] = (int)health.events.size();

    String out;
    serializeJson(doc, out);
    apiJson(out);
}

static void apiRemotePost() {
    if (!server.hasArg("plain"))
        return apiError(400, F("Missing body"));

    StaticJsonDocument<256> req;
    if (deserializeJson(req, server.arg("plain")))
        return apiError(400, F("Invalid JSON"));

    bool serverMode = req["serverMode"] | config.remote.serverMode;
    bool clientMode = req["clientMode"] | config.remote.clientMode;
    String serverIp = req["serverIp"] | config.remote.serverIp;

    if (req["intervalSec"].is<uint16_t>() == false)
        return apiError(400, F("Interval must be at least 10 seconds"));

    uint16_t intervalSec = req["intervalSec"] | config.remote.intervalSec;

    if (serverMode && clientMode)
        return apiError(400, F("Server and client mode are mutually exclusive"));

    if (clientMode && !isValidIPv4(serverIp))
        return apiError(400, F("Invalid server IP"));

    if (intervalSec < 10)
        return apiError(400, F("Interval must be at least 10 seconds"));

    config.remote.serverMode = serverMode;
    config.remote.clientMode = clientMode;
    config.remote.serverIp = serverIp;
    config.remote.intervalSec = intervalSec;

    config.save();
    // Sync MQTT immediately with the new remote mode: client mode disables and
    // disconnects, server/off restores the stored-enabled service.
    py_mqtt.begin();
    apiText(F("Remote saved"));
}
