#pragma once
#include "api_core.h"
#include "auth.h"
#include "../py_uart.h"
#include "../py_scheduler.h"

extern PyUart py_uart;
extern PyScheduler py_scheduler;

inline void registerConsoleAPI() {

    apiPostAuth("/req", []() {
        String command = server.arg("code");
        command.trim();
        if (command.length() == 0) {
            return apiError(400, F("Command cannot be empty"));
        }

        // Client-mode devices have no local battery; commands would be dropped
        // by the scheduler gate, so fail loudly instead of pretending success.
        if (config.remote.clientMode) {
            return apiError(409, F("Battery commands are disabled in client mode"));
        }

        py_uart.expectResponse(command);
        py_scheduler.enqueue(command);
        apiText("OK");
    });

    apiGetAuth("/api/lastframe", []() {
        if (config.remote.clientMode)
            return apiError(409, F("Console is disabled in client mode"));

        if (!server.hasArg("cmd"))
            return apiText(py_uart.getLastRawFrame());

        // Never wait here: this task also runs the display, MQTT and WiFi
        String response;
        if (py_uart.takeResponse(server.arg("cmd"), response))
            apiText(response);
        else
            server.send(204, "text/plain", "");
    });
}
