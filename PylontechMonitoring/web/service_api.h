#pragma once
#include <WebServer.h>
#include <Update.h>
#include "nvs.h"
#include "nvs_flash.h"
#include "service.h"
#include "auth.h"
#include "../config.h"
#include "../py_systemmanager.h"

// Firmware upload state: set by the upload callback, answered by the finish
// handler, which runs once the whole request has been received.
static const int   OTA_UPLOAD_RUNNING = 0;
static int         otaUploadCode = 400;
static const char* otaUploadMsg  = "Missing file";

static void otaUploadResult(int code, const char* msg) {
    otaUploadCode = code;
    otaUploadMsg  = msg;
}
// End of firmware upload state

void registerServiceAPI(WebServer &server) {

    // ---------------------------------------------------------
    // SERVICE PAGE
    // ---------------------------------------------------------
    server.on("/service", HTTP_GET, [&]() {
        if (!authOk()) return authFail();

        // If the layout exists in SPIFFS, serve it (the layout auto-loads the
        // Update view). Otherwise fall back to the standalone PROGMEM page
        // (e.g. first provisioning over the AP with empty SPIFFS).
        if (SPIFFS.exists("/layout.html")) {
            File f = SPIFFS.open("/layout.html");
            if (f) {
                String html = f.readString();
                f.close();
                html.replace("__LANG__", config.language);
                server.send(200, F("text/html"), html);
                return;
            }
        }

        server.setContentLength(strlen_P(SERVICE_PAGE));
        server.send(200, F("text/html"), "");
        server.sendContent_P(SERVICE_PAGE);
        server.sendContent("");
    });

    // ---------------------------------------------------------
    // RESTART
    // ---------------------------------------------------------
    server.on("/api/restart", HTTP_POST, [&]() {
        if (!authOk()) return authFail();
        Log(LOG_WARN, F("Restart"));
        server.send(200, F("text/plain"), F("Restarting"));
        delay(200);
        ESP.restart();
    });

    // ---------------------------------------------------------
    // FACTORY RESET
    // ---------------------------------------------------------
    server.on("/api/factoryreset", HTTP_POST, [&]() {
        if (!authOk()) return authFail();
        Log(LOG_ERROR, F("FactoryReset"));
        server.send(200, F("text/plain"), F("Factory reset"));
        delay(200);
        SystemManager::triggerFactoryReset();
    });

    // ---------------------------------------------------------
    // WIFI RESET
    // ---------------------------------------------------------
    server.on("/api/wifireset", HTTP_POST, [&]() {
        if (!authOk()) return authFail();
        Log(LOG_WARN, F("WiFiReset"));
        server.send(200, F("text/plain"), F("WiFi reset"));
        delay(200);
        SystemManager::triggerWiFiReset();
    });

    // ---------------------------------------------------------
    // OTA UPLOAD
    // ---------------------------------------------------------
    server.on("/api/ota", HTTP_POST,

        // OTA FINISH: the only place that answers. Restarts only after a
        // complete and valid image; otherwise the device keeps running.
        [&]() {
            int         code = otaUploadCode;
            const char* msg  = otaUploadMsg;
            otaUploadResult(400, "Missing file");   // for a request without a file

            if (!authOk()) return authFail();
            server.send(code, "text/plain", msg);
            if (code != 200) return;

            delay(200);
            ESP.restart();
        },

        // OTA UPLOAD CALLBACK
        [&]() {
            if (!isMultipartRequest()) return;
            HTTPUpload &u = server.upload();
            static size_t total = 0;

            // Stop at the first problem: the rest of the upload is ignored.
            auto fail = [](int code, const char* msg) {
                Log(LOG_ERROR, String("OTA failed: ") + msg);
                Update.abort();
                otaUploadResult(code, msg);
            };

            if (u.status == UPLOAD_FILE_START) {

                if (!authOk()) return otaUploadResult(401, "Unauthorized");

                total = 0;
                otaUploadResult(OTA_UPLOAD_RUNNING, "");
                Log(LOG_INFO, F("OTA Start"));

                String name = u.filename;
                if (!name.endsWith(".bin") || name.indexOf("Pylontech") < 0)
                    return fail(400, "Invalid file (.bin + 'Pylontech' required)");

                if (!Update.begin(UPDATE_SIZE_UNKNOWN))
                    return fail(500, "OTA error");
            }

            else if (u.status == UPLOAD_FILE_ABORTED) {
                // The finish handler does not run after a cut connection.
                Log(LOG_WARN, F("OTA Abort"));
                Update.abort();
                otaUploadResult(400, "Missing file");
            }

            else if (otaUploadCode != OTA_UPLOAD_RUNNING) {
                return;
            }

            else if (u.status == UPLOAD_FILE_WRITE) {

                total += u.currentSize;

                if (Update.write(u.buf, u.currentSize) != u.currentSize) {
                    // The limit is the app partition itself.
                    if (Update.getError() == UPDATE_ERROR_SPACE)
                        return fail(400, "Firmware file too large");
                    return fail(500, "OTA error");
                }
            }

            else if (u.status == UPLOAD_FILE_END) {

                const size_t MIN_SIZE = 100 * 1024;
                if (total < MIN_SIZE)
                    return fail(400, "Firmware file too small");

                if (!Update.end(true))
                    return fail(500, "OTA error");

                Log(LOG_INFO, F("OTA OK"));
                otaUploadResult(200, "OK");
            }
        }
    );

    // ---------------------------------------------------------
    // VERSION
    // ---------------------------------------------------------
    server.on("/api/version", HTTP_GET, [&]() {
        if (!authOk()) return authFail();
        server.send(200, F("text/plain"), config.firmwareVersion);
    });

    // ---------------------------------------------------------
    // STORAGE INFO
    // ---------------------------------------------------------
    server.on("/api/storageinfo", HTTP_GET, [&]() {
        if (!authOk()) return authFail();

        size_t spiffsTotal = SPIFFS.totalBytes();
        size_t spiffsUsed  = SPIFFS.usedBytes();
        size_t spiffsFree  = spiffsTotal - spiffsUsed;

        nvs_stats_t st;
        nvs_get_stats(NULL, &st);

        String json = "{";
        json += "\"spiffs_total\":" + String(spiffsTotal) + ",";
        json += "\"spiffs_used\":"  + String(spiffsUsed)  + ",";
        json += "\"spiffs_free\":"  + String(spiffsFree)  + ",";
        json += "\"nvs_total\":"    + String(st.total_entries) + ",";
        json += "\"nvs_used\":"     + String(st.used_entries)  + ",";
        json += "\"nvs_free\":"     + String(st.free_entries);
        json += "}";

        server.send(200, F("application/json"), json);
    });
}
