#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <vector>
#include <esp_heap_caps.h>

#include "nvs_flash.h"
#include "py_systemmanager.h"
#include "py_log.h"          // Log()
#include "py_wifimanager.h"  // WiFi reset
#include "config.h"          // zentrale Konfig

// ----------------------------------------------------
// CPU load
// ----------------------------------------------------

// Load of each core in percent over the last sampling interval; -1 until there
// are two samples. Only Task 2 uses it. Needs an ESP32 core with run time stats
// (3.3.11 has them, 2.0.17 and 3.0.7 do not).
static int cpuLoad[2] = { -1, -1 };

static void sampleCpuLoad() {
    static bool     hasPrevious = false;
    static uint32_t prevTime    = 0;
    static uint32_t prevIdle[2] = { 0, 0 };

    // 32-bit microsecond counters that wrap every ~71 minutes: use differences.
    uint32_t now     = portGET_RUN_TIME_COUNTER_VALUE();
    uint32_t elapsed = now - prevTime;
    if (hasPrevious && elapsed == 0) return;

    for (int core = 0; core < 2; core++) {
        uint32_t idle      = ulTaskGetIdleRunTimeCounterForCore(core);
        uint32_t idleDelta = idle - prevIdle[core];
        prevIdle[core] = idle;
        if (!hasPrevious) continue;

        if (idleDelta > elapsed) idleDelta = elapsed;
        cpuLoad[core] = (int)((uint64_t)(elapsed - idleDelta) * 100 / elapsed);
    }

    prevTime    = now;
    hasPrevious = true;
}

// ----------------------------------------------------
// Configuration
// ----------------------------------------------------
static const uint8_t BUTTON_PIN = 0;   // BOOT-Button
static const unsigned long LONG_PRESS_TIME = 15000;   // >15s → factory reset
static const unsigned long MEDIUM_PRESS_TIME = 5000;  // >=5s → WiFi reset
static const unsigned long SHORT_PRESS_MAX = 1000;    // <1s → short press
static const unsigned long MULTI_PRESS_TIMEOUT = 1000; // 1s pause between short presses

// ----------------------------------------------------
// Interne Variablen
// ----------------------------------------------------
static unsigned long buttonPressStart = 0;
static unsigned long lastButtonRelease = 0;
static int shortPressCount = 0;
static bool buttonWasPressed = false;

// Boot-Counter
static Preferences prefs;
static int bootCounter = 0;

// ----------------------------------------------------
// Initialisierung
// ----------------------------------------------------
void SystemManager::begin() {
    pinMode(BUTTON_PIN, INPUT_PULLUP);

    prefs.begin("system", false);
    bootCounter = prefs.getInt("bootcount", 0);
    bootCounter++;
    prefs.putInt("bootcount", bootCounter);
    prefs.end();

    Log(LOG_INFO, "SystemManager: BootCounter = " + String(bootCounter));
}

// ----------------------------------------------------
// Button-Handling
// ----------------------------------------------------
void SystemManager::loop() {
    handleButton();
    checkScheduledReboot();

    static unsigned long lastCpuSample = 0;
    if (millis() - lastCpuSample > 5000) {
        lastCpuSample = millis();
        sampleCpuLoad();
        printCpuStats();
    }
}

// ----------------------------------------------------
// Automatic scheduled reboot
// Reboot at rbt_hour:rbt_min every rbt_days days. The anchor rbt_last (the
// last scheduled reboot timestamp) lives in NVS so the schedule survives
// manual reboots and crashes: a reboot fires once the time-of-day matches AND
// either no anchor exists yet (first run) or the whole days elapsed since the
// anchor reach the configured interval.
// ----------------------------------------------------
void SystemManager::checkScheduledReboot() {
    static unsigned long lastCheck = 0;
    unsigned long now = millis();

    if (now - lastCheck < 1000) return;
    lastCheck = now;

    if (!config.autoReboot || !config.isSystemTimeValid()) return;

    int cur = config.getCurrentMinutesOfDay();
    int target = config.rebootHour * 60 + config.rebootMin;
    if (cur != target) return;

    Preferences p;
    p.begin("config", false);

    uint32_t last = p.getULong("rbt_last", 0);
    time_t nowT  = time(nullptr);

    // No anchor yet (first run after enabling): the first matching window must
    // reboot, not merely anchor, otherwise the first scheduled restart is
    // deferred by one whole interval. Treat a missing anchor as eligible.
    uint32_t elapsedDays = (last == 0)
        ? config.rebootEveryDays
        : (uint32_t)(nowT - (time_t)last) / 86400UL;

    if (elapsedDays >= config.rebootEveryDays) {
        // Write the anchor BEFORE restarting so the next tick sees a fresh
        // anchor and cannot trigger a reboot loop.
        p.putULong("rbt_last", (uint32_t)nowT);
        p.end();

        Log(LOG_WARN, "Scheduled automatic reboot (every " +
            String(config.rebootEveryDays) + " day(s) at " +
            String(config.rebootHour) + ":" + String(config.rebootMin) + ")");
        delay(200);
        ESP.restart();
    }

    p.end();
}


// ----------------------------------------------------
// Button evaluation
// ----------------------------------------------------
void SystemManager::handleButton() {
    bool pressed = (digitalRead(BUTTON_PIN) == LOW);
    unsigned long now = millis();

    // --- Button pressed ---
    if (pressed && !buttonWasPressed) {
        buttonWasPressed = true;
        buttonPressStart = now;
    }

    // --- Button released ---
    if (!pressed && buttonWasPressed) {
        buttonWasPressed = false;
        unsigned long pressDuration = now - buttonPressStart;

        // Long press → factory reset
        if (pressDuration > LONG_PRESS_TIME) {
            Log(LOG_WARN, "SystemManager: LONG PRESS → FACTORY RESET");
            triggerFactoryReset();
            return;
        }

        // Sustained press → WiFi reset. Without this, 1s..15s was a dead zone.
        // The 5x short-press sequence below is the other way to trigger it.
        if (pressDuration >= MEDIUM_PRESS_TIME) {
            Log(LOG_WARN, "SystemManager: SUSTAINED PRESS → WIFI RESET");
            triggerWiFiReset();
            return;
        }

        // Short press → count
        if (pressDuration < SHORT_PRESS_MAX) {
            shortPressCount++;
            lastButtonRelease = now;
        }
    }

    // --- Evaluate short presses ---
    if (shortPressCount > 0 && (now - lastButtonRelease > MULTI_PRESS_TIMEOUT)) {

        if (shortPressCount == 1) {
            Log(LOG_INFO, "SystemManager: 1x short press → AP TEMPORARY");
            triggerAPTemporary();
        }

        if (shortPressCount >= 5) {
            Log(LOG_WARN, "SystemManager: 5x short press → WIFI RESET");
            triggerWiFiReset();
        }

        shortPressCount = 0;
    }
}

// ----------------------------------------------------
// Event functions
// ----------------------------------------------------
void SystemManager::triggerAPTemporary() {
    if (onAPTemporary) onAPTemporary();
}

void SystemManager::triggerWiFiReset() {
    if (onWiFiReset) onWiFiReset();
}

void SystemManager::triggerFactoryReset() {

    Log(LOG_ERROR, "SystemManager: FACTORY RESET initiated");
    delay(200);

    // ----------------------------------------------------
    // Delete ALL saved data
    // ----------------------------------------------------
    Preferences p;

    Log(LOG_WARN, "SystemManager: FULL NVS ERASE");
    nvs_flash_erase();
    nvs_flash_init();

    Log(LOG_WARN, "SystemManager: all data cleared → restarting...");
    delay(500);

    ESP.restart();
}

void SystemManager::printCpuStats() {
    if (cpuLoad[0] < 0 || cpuLoad[1] < 0) return;
    Log(LOG_DEBUG, "CPU: load0=" + String(cpuLoad[0]) + "% load1=" + String(cpuLoad[1]) + "%");
}

String SystemManager::buildCpuJson() {
    auto load = [](int core) {
        return cpuLoad[core] >= 0 ? String(cpuLoad[core]) : String("\"n/a\"");
    };

    String json = F("\"cpu\":{");
    json += "\"load0\":" + load(0);
    json += ",\"load1\":" + load(1);
    json += ",\"tasks\":[]}";   // always empty; kept for existing API clients
    return json;
}

String SystemManager::buildMemJson() {
    String json = F("\"mem\":{");

    // MALLOC_CAP_8BIT, not ESP.getFreeHeap(): the ESP.* helpers report
    // MALLOC_CAP_INTERNAL, which also covers IRAM. On this chip IRAM is 32-bit
    // only and can never serve a String/std::vector/char allocation, so an
    // "internal" free block can be large and still useless to the sketch --
    // exactly the 34,804 B block that once made the heap look healthy while
    // 8-bit allocations were failing.
    int32_t heapTotal = (int32_t)heap_caps_get_total_size(MALLOC_CAP_8BIT);
    int32_t heapFree  = (int32_t)heap_caps_get_free_size(MALLOC_CAP_8BIT);
    json += "\"heap_total\":" + String(heapTotal) + ",";
    json += "\"heap_free\":" + String(heapFree) + ",";
    json += "\"heap_used\":" + String(heapTotal - heapFree > 0 ? heapTotal - heapFree : 0) + ",";
    json += "\"heap_min_free\":" + String((int32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT)) + ",";
    json += "\"heap_largest\":"  + String((int32_t)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));

    if (psramFound()) {
        int32_t psramTotal = ESP.getPsramSize();
        int32_t psramFree  = ESP.getFreePsram();
        json += ",\"psram_total\":" + String(psramTotal) + ",";
        json += "\"psram_free\":" + String(psramFree) + ",";
        json += "\"psram_used\":" + String(psramTotal - psramFree > 0 ? psramTotal - psramFree : 0) + ",";
        json += "\"psram_min_free\":" + String(ESP.getMinFreePsram()) + ",";
        json += "\"psram_largest\":" + String(ESP.getMaxAllocPsram());
    }

    json += "}";
    return json;
}

// ----------------------------------------------------
// Read-only getters (TFT STATUS screen)
// ----------------------------------------------------
uint32_t SystemManager::getFreeHeap() {
    // MALLOC_CAP_8BIT, matching buildMemJson(): ESP.getFreeHeap() reports
    // MALLOC_CAP_INTERNAL, which also counts IRAM that 8-bit allocations can
    // never use.
    return (uint32_t)heap_caps_get_free_size(MALLOC_CAP_8BIT);
}

void SystemManager::getCpuLoads(int &core0, int &core1) {
    core0 = cpuLoad[0];
    core1 = cpuLoad[1];
}

// ----------------------------------------------------
// Callback-Variablen
// ----------------------------------------------------
std::function<void()> SystemManager::onAPTemporary = nullptr;
std::function<void()> SystemManager::onWiFiReset = nullptr;