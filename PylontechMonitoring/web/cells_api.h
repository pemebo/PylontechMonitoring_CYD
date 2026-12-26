#pragma once
#include <ArduinoJson.h>
#include <vector>
#include "api_core.h"
#include "auth.h"
#include "../config.h"
#include "../py_parser_pwr.h"
#include "../py_cellstore.h"
#include "../py_scheduler.h"

extern AppConfig config;
extern PyScheduler py_scheduler;

// "Cell voltages" / "Cell SOCs" section of the Modules page.
// Public read-only view of the per-module cell snapshot fed from BAT frames.
inline void registerCellsAPI() {

    // ---------------------------------------------------------
    // GET /api/cells
    // ---------------------------------------------------------
    apiGet("/api/cells", []() {
        if (config.remote.clientMode)
            return apiError(409, F("Cells view is disabled in client mode"));

        JsonDocument doc;
        doc["enableBat"] = config.battery.enableBat;
        doc["intervalBat"] = config.battery.intervalBat;
        doc["batLoading"] = py_scheduler.isBatLoading();

        JsonArray mods = doc["modules"].to<JsonArray>();
        for (auto &m : currentPwrModules()) {
            if (!m.present) continue;

            JsonObject o = mods.add<JsonObject>();
            o["index"]  = m.index;

            JsonArray volts = o["voltages"].to<JsonArray>();
            JsonArray socs  = o["socs"].to<JsonArray>();

            if ((size_t)m.index < cellStore.size() && cellStore[m.index].have) {
                for (auto &c : cellStore[m.index].cells) {
                    volts.add(c.volt_mV);
                    socs.add(c.soc);
                }
            }
        }

        String out;
        serializeJson(doc, out);
        apiJson(out);
    });

    // ---------------------------------------------------------
    // POST /api/cells/load  (send "bat N" per present module)
    // ---------------------------------------------------------
    // Public, but only for the device's own pages and non-browser clients.
    apiPost("/api/cells/load", []() {
        if (isForeignRequest()) return authFail();
        if (config.remote.clientMode) {
            return apiError(409, F("Cells view is disabled in client mode"));
        }
        if (config.battery.enableBat) {
            return apiError(409, F("BAT polling is managed by the scheduler"));
        }

        std::vector<String> commands;
        for (auto &m : currentPwrModules()) {
            if (!m.present) continue;
            commands.push_back("bat " + String(m.index));
        }
        if (commands.empty()) return apiError(400, F("No modules available"));
        if (!py_scheduler.tryEnqueueBatBatch(commands)) {
            return apiError(409, F("BAT batch already loading"));
        }
        apiText(F("OK"));
    });
}
