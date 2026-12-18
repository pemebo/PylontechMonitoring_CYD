#include "py_remote.h"

#include <ArduinoJson.h>
#include <ctype.h>
#include <errno.h>
#include <lwip/sockets.h>

#include "config.h"
#include "py_cellstore.h"
#include "py_display.h"
#include "py_log.h"
#include "py_wifimanager.h"

RemoteMonitor remoteMonitor;

namespace {

// Body cap: the server snapshot (stack + up to MAX_MODULES modules with their
// cell tables) is a few KB; a response at or above this cap is treated as
// corrupt/oversized instead of being buffered.
constexpr size_t kResponseCapacity = 32 * 1024;

// Bounded read phase for status line + headers + body. The poller runs in
// Task 2, so the whole fetch (connect + read) must stay within a few seconds.
constexpr unsigned long kReadDeadlineMs = 3000;
constexpr int kConnectTimeoutMs = 2000;
constexpr uint16_t kServerPort = 80;
constexpr size_t kMaxLineLen = 128;

// Blocks until the socket is readable (data or EOF pending) or the deadline
// expires. WiFiClient reads are non-blocking on this core (its rx buffer uses
// MSG_DONTWAIT), so waiting goes through select(): it parks the task instead
// of polling with delay(). Returns 1 when readable, 0 when the deadline
// expired, -1 on a socket error.
int waitForReadable(WiFiClient &client, unsigned long deadlineMs) {
    for (;;) {
        const long remainMs = (long)deadlineMs - (long)millis();
        if (remainMs <= 0) return 0;

        const int fd = client.fd();
        if (fd < 0) return -1;

        fd_set readSet;
        FD_ZERO(&readSet);
        FD_SET(fd, &readSet);
        struct timeval tv;
        tv.tv_sec = remainMs / 1000;
        tv.tv_usec = (remainMs % 1000) * 1000;

        const int res = select(fd + 1, &readSet, nullptr, nullptr, &tv);
        if (res > 0) return 1;
        if (res < 0 && errno == EINTR) continue;
        if (res < 0) return -1;
        // select timed out: the loop re-checks the deadline (now expired).
    }
}

// Reads one CRLF-terminated line into buf (NUL-terminated, CR stripped).
// Returns false on deadline, socket error, EOF or an over-long line.
// Caller must not busy-wait: every step blocks in select() until data arrives.
bool readResponseLine(WiFiClient &client, char *buf, size_t cap,
                      unsigned long deadlineMs) {
    size_t len = 0;
    for (;;) {
        if (waitForReadable(client, deadlineMs) != 1) return false;
        if (client.available() <= 0) return false;  // EOF/error: no complete line
        const int c = client.read();
        if (c < 0) return false;
        if (c == '\n') {
            buf[len] = '\0';
            return true;
        }
        if (c != '\r') {
            if (len + 1 >= cap) return false;  // over-long line: malformed
            buf[len++] = (char)c;
        }
    }
}

// Case-insensitive header-name prefix match (RFC 7230: names are
// case-insensitive). Returns true when `line` starts with `name`.
bool headerStartsWith(const char *line, const char *name) {
    while (*name) {
        const char a = *line++;
        if (a == '\0') return false;
        if (tolower((unsigned char)a) != tolower((unsigned char)*name++))
            return false;
    }
    return true;
}

// Parses one integer field; leaves `value` untouched when absent or not an
// integer (the server only emits integers, so floats/strings are rejected).
bool parseIntField(JsonObjectConst object, const char *name, int &value) {
    JsonVariantConst field = object[name];
    if (!field.is<int>()) return false;
    value = field.as<int>();
    return true;
}

// Drops one module's cached remote cell payload and triggers the existing
// repaint path. Task 2 only.
void clearRemoteCells(int moduleIndex) {
    if (moduleIndex < 1 || moduleIndex > MAX_MODULES) return;
    if (cellStore.size() <= (size_t)moduleIndex) return;

    ModuleCellStore &store = cellStore[moduleIndex];
    if (!store.have && store.cells.empty()) return;
    store.have = false;
    store.cells.clear();
    display.updateCells(moduleIndex);
}

// Copies the server-reported per-module cell summary into the shared day
// store so the CELLS view shows the server's last extremes/delta and today's
// extremes with their capture times. Task 2 only.
void applyCellStats(JsonObjectConst stats, int moduleIndex) {
    if (moduleIndex < 1 || moduleIndex > MAX_MODULES) return;

    CellDayStats &st = cellDayStats[moduleIndex];
    int v = 0;
    if (parseIntField(stats, "lastMax_mV", v)) st.lastMax_mV = v;
    if (parseIntField(stats, "lastMaxCell", v)) st.lastMaxCell = v;
    if (parseIntField(stats, "lastMin_mV", v)) st.lastMin_mV = v;
    if (parseIntField(stats, "lastMinCell", v)) st.lastMinCell = v;
    if (parseIntField(stats, "lastDelta_mV", v)) st.lastDelta_mV = v;

    bool todayValid = false;
    JsonVariantConst tv = stats["todayValid"];
    if (tv.is<bool>()) todayValid = tv.as<bool>();

    if (todayValid) {
        const int dayKey = config.getCurrentDayKey();
        // 0 is the client-only fallback when the local clock is unsynced;
        // drawCellScreen() accepts it so the server's validated stats still show.
        st.dayKey = (dayKey >= 0) ? dayKey : 0;
        if (parseIntField(stats, "todayMax_mV", v)) st.todayMax_mV = v;
        if (parseIntField(stats, "todayMaxCell", v)) st.todayMaxCell = v;
        if (parseIntField(stats, "todayMaxMin", v)) st.todayMaxMin = v;
        if (parseIntField(stats, "todayMin_mV", v)) st.todayMin_mV = v;
        if (parseIntField(stats, "todayMinCell", v)) st.todayMinCell = v;
        if (parseIntField(stats, "todayMinMin", v)) st.todayMinMin = v;
        if (parseIntField(stats, "todayDelta_mV", v)) st.todayDelta_mV = v;
        if (parseIntField(stats, "todayDeltaMin", v)) st.todayDeltaMin = v;
    } else {
        st.dayKey = -1;
        st.todayMax_mV = -1;
        st.todayMaxCell = 0;
        st.todayMaxMin = -1;
        st.todayMin_mV = -1;
        st.todayMinCell = 0;
        st.todayMinMin = -1;
        st.todayDelta_mV = -1;
        st.todayDeltaMin = -1;
    }
}

// Applies one server snapshot to the Task 2 display/cell-store state. Every
// write stays on Task 2 (this is only ever called from RemoteMonitor::loop).
// cellsModule > 0 means the request asked for that module's cell payload
// (`?module=N`); every other request carries only the general snapshot.
bool applyResponse(const String &body, int cellsModule) {
    DynamicJsonDocument doc(16384);
    DeserializationError error = deserializeJson(doc, body);
    if (error) {
        Log(LOG_WARN, String("Remote: invalid JSON: ") + error.c_str());
        return false;
    }

    JsonObjectConst stack = doc["stack"].as<JsonObjectConst>();
    if (stack.isNull()) return false;

    int voltage = 0;
    int current = 0;
    int temperature = 0;
    int soc = 0;
    String status = stack["status"] | String("");

    parseIntField(stack, "voltage_mV", voltage);
    parseIntField(stack, "current_mA", current);
    parseIntField(stack, "temperature", temperature);
    parseIntField(stack, "soc", soc);

    display.updatePwr(voltage, current, temperature, soc, status);

    std::vector<DisplayModule> modules;
    JsonArrayConst remoteModules = doc["modules"].as<JsonArrayConst>();
    if (!remoteModules.isNull()) {
        modules.reserve(remoteModules.size());
        for (JsonObjectConst item : remoteModules) {
            DisplayModule module;
            int index = 0;
            if (!parseIntField(item, "index", index)) continue;
            if (index < 1 || index > MAX_MODULES) continue;
            module.index = index;

            parseIntField(item, "soc", module.soc);
            parseIntField(item, "voltage_mV", module.volt_mV);
            parseIntField(item, "current_mA", module.curr_mA);
            parseIntField(item, "temperature_mC", module.temp_mC);

            // Server-provided cell delta (PWR Vhigh - Vlow); fall back to the
            // min/max pair when only those are present.
            int cellMin = -1, cellMax = -1, cellDiff = -1;
            parseIntField(item, "cellMin_mV", cellMin);
            parseIntField(item, "cellMax_mV", cellMax);
            parseIntField(item, "cellDiff_mV", cellDiff);
            if (cellDiff < 0 && cellMin > 0 && cellMax >= cellMin)
                cellDiff = cellMax - cellMin;
            module.cellDiff_mV = cellDiff;
            module.status = 0;
            modules.push_back(module);
        }
    }
    // An empty or absent modules array is valid: it means the server has no
    // present module. Clearing the cached list keeps MODULES on its existing
    // placeholder rows instead of retaining the previous remote snapshot.
    display.updateModules(modules);

    // Cell payload + summary only for the module currently shown in CELLS.
    if (cellsModule >= 1 && cellsModule <= MAX_MODULES) {
        if (cellStore.size() <= (size_t)MAX_MODULES)
            cellStore.resize(MAX_MODULES + 1);
        ModuleCellStore &store = cellStore[cellsModule];

        bool reported = false;
        JsonArrayConst remoteCells = doc["cells"].as<JsonArrayConst>();
        if (!remoteCells.isNull()) {
            for (JsonObjectConst item : remoteCells) {
                int moduleIndex = 0;
                if (!parseIntField(item, "module", moduleIndex)) continue;
                if (moduleIndex != cellsModule) continue;

                reported = true;
                store.have = true;
                store.moduleIndex = cellsModule;
                store.cells.clear();

                JsonArrayConst values = item["cells"].as<JsonArrayConst>();
                if (values.isNull()) break;
                store.cells.reserve(values.size());
                for (JsonObjectConst value : values) {
                    WebCell cell;
                    parseIntField(value, "v", cell.volt_mV);
                    parseIntField(value, "soc", cell.soc);
                    if (cell.soc < 0) cell.soc = -1;
                    if (cell.soc > 100) cell.soc = 100;
                    store.cells.push_back(cell);
                }
                break;
            }
        }
        if (!reported) {
            store.have = false;
            store.cells.clear();
        }
        // updateCells() is the existing repaint path; it also returns the view
        // to its "--" placeholders when the server has no cells for the module.
        display.updateCells(cellsModule);

        // Apply the server summary after updateCells()'s local stat update so
        // the server's values win (the client has no battery of its own).
        JsonObjectConst stats = doc["stats"].as<JsonObjectConst>();
        if (!stats.isNull()) applyCellStats(stats, cellsModule);
    }

    JsonVariantConst events = doc["events"];
    if (!events.isNull() && events.is<int>()) {
        display.setEventCount(events.as<int>());
    }

    return true;
}

}  // namespace
void RemoteMonitor::loop() {
    if (!config.remote.clientMode) {
        // Not polling. Refresh the STATUS role row (server device or both
        // modes off) and, if a previous client session fed remote state into
        // the display, drop it once so the screens render like a device
        // without a battery. updateRemote()/remoteLinkLost() are change
        // detected, so calling them every Task 2 pass is cheap.
        const bool wasConnected = connected;
        connected = false;
        lastScreenOn = display.isScreenOn();
        lastCellsModule = 0;
        if (wasConnected) display.remoteLinkLost();
        display.updateRemote(config.remote.serverMode,
                             config.remote.clientMode,
                             false);
        return;
    }

    if (!WiFiManagerModule::getStatus().connected) {
        const bool wasConnected = connected;
        connected = false;
        lastScreenOn = display.isScreenOn();
        lastCellsModule = 0;
        display.updateRemote(config.remote.serverMode,
                             config.remote.clientMode,
                             false);
        if (wasConnected) display.remoteLinkLost();
        return;
    }

    const unsigned long now = millis();
    const unsigned long intervalMs = (unsigned long)config.remote.intervalSec * 1000UL;
    const bool screenOn = display.isScreenOn();

    // Cell payloads are only requested while the CELLS view is actually on
    // screen (master switch and backlight on); other screens use 0 = none.
    const int cellsModule = (screenOn && display.cellsViewActive())
                                ? display.cellsViewModule() : 0;

    if (screenOn != lastScreenOn) {
        lastScreenOn = screenOn;
        // Screen woke: resume full data polling on this pass. Screen went
        // dark: switch immediately to the periodic link-only probe.
        lastPollMs = 0;
    }

    if (cellsModule != lastCellsModule) {
        lastCellsModule = cellsModule;
        if (cellsModule > 0) {
            // A tap into a module's CELLS view fetches immediately instead of
            // waiting for intervalSec; drop stale cells so placeholders show
            // until the fresh response arrives.
            clearRemoteCells(cellsModule);
            lastPollMs = 0;
        }
    }

    if (lastPollMs == 0 || now - lastPollMs >= intervalMs) {
        lastPollMs = now;
    } else {
        return;
    }

    // While the panel is dark the fetched snapshot would never be rendered.
    // Do not request /api/remote/data; only probe whether the server is still
    // reachable. The cached snapshot is refreshed by an immediate full poll
    // when the screen wakes up (setScreenOn(true) also forces a repaint).
    if (!screenOn) {
        const bool ok = probeConnectivity();
        const bool wasConnected = connected;
        connected = ok;
        display.updateRemote(config.remote.serverMode,
                             config.remote.clientMode,
                             connected);
        if (!ok && wasConnected) display.remoteLinkLost();
        return;
    }

    const bool ok = fetchAndApply(cellsModule);
    const bool wasConnected = connected;
    connected = ok;
    display.updateRemote(config.remote.serverMode,
                         config.remote.clientMode,
                         connected);
    if (!ok && wasConnected) display.remoteLinkLost();
}

// Lightweight TCP-only reachability check used while the display is off.
// No HTTP request is sent, so no battery snapshot is queried while dark.
bool RemoteMonitor::probeConnectivity() {
    client.stop();

    const String host = config.remote.serverIp;
    if (host.length() == 0) return false;

    if (!client.connect(host.c_str(), kServerPort, kConnectTimeoutMs)) {
        client.stop();
        return false;
    }
    client.stop();
    return true;
}

bool RemoteMonitor::fetchAndApply(int cellsModule) {
    client.stop();

    const String host = config.remote.serverIp;
    if (host.length() == 0) return false;

    // WiFiClient::connect(host, port, timeout_ms) returns 1 on success and 0
    // on failure (DNS error, refused or select() timeout); the timeout bounds
    // connection setup independently from the response read phase. The saved
    // IP is validated IPv4, so hostByName() resolves without a DNS query.
    if (!client.connect(host.c_str(), kServerPort, kConnectTimeoutMs)) {
        client.stop();
        return false;
    }

    const unsigned long deadline = millis() + kReadDeadlineMs;

    client.print("GET /api/remote/data");
    if (cellsModule >= 1 && cellsModule <= MAX_MODULES) {
        client.print("?module=");
        client.print(cellsModule);
    }
    client.print(" HTTP/1.1\r\n");
    client.print("Host: ");
    client.println(host);
    client.print("Connection: close\r\n\r\n");

    // ---- status line ----
    char line[kMaxLineLen];
    if (!readResponseLine(client, line, sizeof(line), deadline)) {
        client.stop();
        return false;
    }
    if (!(strncmp(line, "HTTP/1.1 200", 12) == 0 ||
          strncmp(line, "HTTP/1.0 200", 12) == 0)) {
        Log(LOG_WARN, String("Remote: bad status: ") + line);
        client.stop();
        return false;
    }

    // ---- headers ----
    long contentLength = -1;
    for (;;) {
        if (!readResponseLine(client, line, sizeof(line), deadline)) {
            client.stop();
            return false;
        }
        if (line[0] == '\0') break;  // blank line: end of headers
        if (headerStartsWith(line, "Content-Length:")) {
            const char *p = line + 15;
            while (*p == ' ' || *p == '\t') p++;
            char *end = nullptr;
            const long v = strtol(p, &end, 10);
            if (end == p) {
                client.stop();
                return false;  // malformed Content-Length
            }
            contentLength = v;
        }
        // Transfer-Encoding: chunked is not expected from our server (its
        // send() always sets Content-Length); an unknown framing falls
        // through to the read-until-close path and fails JSON parsing.
    }

    // ---- body ----
    String body;
    char chunk[512];
    size_t got = 0;

    if (contentLength > 0) {
        const size_t want = (size_t)contentLength;
        if (want > kResponseCapacity) {
            Log(LOG_WARN, "Remote: response larger than cap");
            client.stop();
            return false;
        }
        body.reserve(want);
        while (got < want) {
            if (waitForReadable(client, deadline) != 1) break;
            int avail = client.available();
            if (avail <= 0) break;  // EOF/error before the full body
            size_t n = (size_t)avail;
            if (n > sizeof(chunk)) n = sizeof(chunk);
            if (got + n > want) n = want - got;
            const int r = client.read((uint8_t *)chunk, n);
            if (r <= 0) break;
            if (!body.concat(chunk, (unsigned int)r)) break;  // OOM: truncated body fails the parse
            got += (size_t)r;
        }
        client.stop();
        if (got != want) {
            Log(LOG_WARN, "Remote: truncated body");
            return false;
        }
        return applyResponse(body, cellsModule);
    }

    // No Content-Length: read until the server closes the connection (the
    // request asked for Connection: close) or the deadline expires.
    body.reserve(4096);
    while (body.length() < kResponseCapacity) {
        if (waitForReadable(client, deadline) != 1) break;
        int avail = client.available();
        if (avail <= 0) break;  // server closed: body complete
        size_t n = (size_t)avail;
        if (n > sizeof(chunk)) n = sizeof(chunk);
        const int r = client.read((uint8_t *)chunk, n);
        if (r <= 0) break;
        if (!body.concat(chunk, (unsigned int)r)) break;  // OOM: truncated body fails the parse
    }
    client.stop();

    if (body.length() >= kResponseCapacity) {
        Log(LOG_WARN, "Remote: response larger than cap");
        return false;
    }
    return applyResponse(body, cellsModule);
}
