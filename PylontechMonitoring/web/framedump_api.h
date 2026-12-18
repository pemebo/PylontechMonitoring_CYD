#pragma once
#include "api_core.h"
#include "auth.h"
#include "../py_uart.h"

extern PyUart py_uart;

inline void registerFramedumpApi() {
    apiGetAuth("/api/framedump", []() {
        if (config.remote.clientMode)
            return apiError(409, F("Frame dump is disabled in client mode"));
        apiText(py_uart.getLastRawFrame());
    });
}
