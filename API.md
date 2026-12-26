# HTTP API Reference / Referencia de la API HTTP

Firmware **Pylontech Monitoring (CYD / ESP32)** — version 0.98.

This document specifies the HTTP APIs the firmware exposes: every endpoint, its input
parameters and the values returned in the JSON (or text) response. It is written in
English and Spanish; the English reference is first, the Spanish reference follows the
`----Español----` marker.

---

# English

## Overview

The device runs an HTTP server on port **80**. Every endpoint is reached at
`http://<device-ip>/...`. Responses are either `application/json` or `text/plain`.

The API surface has two access levels:

| Access | Meaning |
| --- | --- |
| **Public** | No authentication. Callable by any client on the network (used by the remote-monitoring clients and the pre-login SPA). |
| **Basic Auth** | HTTP Basic authentication required. User `admin`, password = the configured password (default `12345`), realm `Pylontech`. A missing/invalid credential returns `401`. |

Requests that are not `GET` and carry an `Origin` header of another site are rejected with
`403`, even with a valid password, so that another web page cannot use the credentials stored
in the browser. Clients that send no `Origin`, such as `curl`, are not affected. A reverse
proxy must pass the original `Host` header.

> **Security note.** Several data endpoints are **public by design** (`/api/remote/data`,
> `/api/dashboard`, `/api/modules`, `/api/health`, `/api/statistics`, `/api/cells`,
> `GET /api/language`) so remote clients and the SPA can read them without
> logging in. They expose battery data and WiFi/MQTT status. Keep the
> device on a trusted network, or change the default password and restrict port 80, if
> this is not acceptable.

### Client-mode gating

When the device runs in **remote-monitoring client mode** (`config.remote.clientMode`)
it has no local battery, so every battery-dependent endpoint answers **`409 Conflict`**
instead of doing work: MQTT, `/api/pwr/*`, `/api/bat/*`, `/api/stat/*`, `/api/modules`,
`/api/cells` (+`/load`), `/api/statistics` (+`/load`), `/api/health` (+`/reset`, POST),
`/api/sdcard/*`, `/fm/*` on the SD volume, `/req`, `/api/lastframe`, `/api/framedump`.

### Conventions

- **Intervals** in config-backed endpoints are in **milliseconds** (`intervalPwr`,
  `intervalBat`, `intervalStat`) unless a field is explicitly named in seconds.
- **Voltages** are in **millivolts (mV)** and **currents in milliamps (mA)** unless a
  field is explicitly named in volts (V) — see the per-endpoint notes.
- **Errors** are returned as `text/plain` with the HTTP status code: `400` invalid input,
  `401` unauthorized, `404` not found, `409` disabled by client mode / conflict,
  `500` server error, `503` service unavailable (e.g. server mode off, SD not ready).
- **State-changing** `POST` endpoints accept a JSON body (`Content-Type: application/json`,
  read via the raw `plain` body) and answer `text/plain` with a confirmation message.

## Endpoint index

`P` = Public, `A` = Basic Auth. HTML pages (`/`, `/service`, `/filemanager`,
`/pages_*.html`) are the SPA shell and protected views, not data APIs.

| Method | Path | Access | Purpose |
| --- | --- | --- | --- |
| GET | `/api/remote/data` | P | Public battery snapshot for remote-monitoring clients |
| GET | `/api/dashboard` | P | Combined dashboard (WiFi, MQTT, battery, health, SD, system) |
| GET | `/api/log` | A | Device log buffer (text) |
| GET | `/api/log/level` | A | Log level flags |
| POST | `/api/log/level` | A | Set log level flags |
| GET | `/api/language` | P | UI language (`en`/`es`) |
| POST | `/api/language` | A | Set UI language |
| GET | `/api/modules` | P | Per-module PWR snapshot + cell delta |
| GET | `/api/health` | P | Module health, today's cell extremes, events, thresholds |
| POST | `/api/health` | A | Update cell-diff warn/error thresholds |
| POST | `/api/health/reset` | A | Clear health history |
| GET | `/api/statistics` | P | Per-module STAT snapshot (SOH, cycles, alarms) |
| POST | `/api/statistics/load` | A | Queue `stat N` for every present module |
| GET | `/api/cells` | P | Per-module cell voltages + SOCs |
| POST | `/api/cells/load` | P | Queue `bat N` for every present module |
| GET | `/api/screen` | A | Screen config + runtime state + rendered view |
| POST | `/api/screen` | A | Save screen config |
| GET | `/api/pwr/base` | A | PWR field config + current values |
| POST | `/api/pwr/set` | A | Save PWR field config |
| GET | `/api/bat/cells` | A | BAT cell field config + current values |
| POST | `/api/bat/set` | A | Save BAT cell field config |
| GET | `/api/stat/values` | A | STAT field config + current values |
| POST | `/api/stat/set` | A | Save STAT field config (packed wire format) |
| GET | `/api/wifi` | A | WiFi status |
| POST | `/api/wifi` | A | Connect to a WiFi network |
| POST | `/api/wifi/enabled` | A | Enable/disable the WiFi radio |
| GET | `/api/wifi/scan` | A | Scan nearby networks |
| GET | `/api/ap` | A | Access point password settings |
| POST | `/api/ap` | A | Save access point password settings |
| GET | `/api/network` | A | Static IP / DHCP settings |
| POST | `/api/network` | A | Save network settings |
| GET | `/api/time` | A | Time/NTP/timezone settings |
| POST | `/api/time` | A | Save time settings |
| GET | `/api/mqtt` | A | MQTT settings |
| POST | `/api/mqtt` | A | Save MQTT settings |
| GET | `/api/remote` | A | Remote-monitoring config |
| POST | `/api/remote` | A | Save remote-monitoring config |
| GET | `/api/autoreboot` | A | Scheduled-reboot settings |
| POST | `/api/autoreboot` | A | Save scheduled-reboot settings |
| GET | `/api/password` | A | Whether the factory password is in use |
| POST | `/api/password` | A | Change the config password |
| GET | `/api/version` | A | Firmware version (text) |
| GET | `/api/storageinfo` | A | SPIFFS + NVS usage |
| POST | `/api/restart` | A | Reboot the device |
| POST | `/api/factoryreset` | A | Factory reset (wipe NVS + reboot) |
| POST | `/api/wifireset` | A | Reset WiFi credentials (drop to AP) |
| POST | `/api/ota` | A | Upload firmware over HTTP (multipart) |
| GET | `/api/arduinoota` | A | Whether ArduinoOTA is enabled |
| POST | `/api/arduinoota` | A | Enable or disable ArduinoOTA |
| GET | `/fm/list` | A | List a SPIFFS or SD directory |
| GET | `/fm/download` | A | Download a file |
| POST | `/fm/delete` | A | Delete a file |
| POST | `/fm/deleteall` | A | Delete all files in a directory |
| POST | `/fm/upload` | A | Upload a file (multipart) |
| GET | `/api/sdcard/config` | A | SD logging/export config |
| POST | `/api/sdcard/config` | A | Save SD logging/export config |
| POST | `/api/sdcard/export/data` | A | Start a PWR/BAT data export |
| POST | `/api/sdcard/export/history` | A | Start a BMS history export |
| POST | `/api/sdcard/export/stop` | A | Stop the running export |
| GET | `/api/sdcard/export/status` | A | Export progress/status |
| POST | `/req` | A | Send a raw battery console command |
| GET | `/api/lastframe` | A | Last UART frame (text) |
| GET | `/api/framedump` | A | Last raw frame dump (text) |

## Data endpoints

### GET `/api/remote/data` — Public

Public, read-only snapshot of the parsed battery data for remote-monitoring clients.
Stateless: every request builds its own document from the current double buffers, so
several clients can poll it concurrently. Answers `503` when server mode is disabled.

**Query parameters**

| Parameter | Type | Required | Description |
| --- | --- | --- | --- |
| `module` | int (1..80) | no | Also return that module's cell voltages (`cells`) and today's cell summary (`stats`). Without it, no cell payload is sent. |

**Response — `200 application/json`** (example; `cells`/`stats` only with `?module=N`)

```json
{
  "stack": {
    "soc": 97,
    "status": "Standby",
    "voltage_mV": 51800,
    "current_mA": -1250,
    "temperature": 25,
    "batteryCount": 2,
    "last_update": "10:15:32"
  },
  "modules": [
    {
      "index": 1,
      "soc": 97,
      "voltage_mV": 51800,
      "current_mA": -620,
      "temperature_mC": 25,
      "present": true,
      "cellMin_mV": 3312,
      "cellMax_mV": 3345,
      "cellDiff_mV": 33
    }
  ],
  "cells": [
    { "module": 1, "cells": [ { "v": 3312, "soc": 97 }, { "v": 3315, "soc": 97 } ] }
  ],
  "stats": {
    "module": 1,
    "lastMax_mV": 3345, "lastMaxCell": 7,
    "lastMin_mV": 3312, "lastMinCell": 3,
    "lastDelta_mV": 33,
    "todayValid": true,
    "todayMax_mV": 3350, "todayMaxCell": 7, "todayMaxMin": 642,
    "todayMin_mV": 3300, "todayMinCell": 3, "todayMinMin": 610,
    "todayDelta_mV": 50, "todayDeltaMin": 642
  },
  "events": 0
}
```

**Fields**

| Field | Type | Description |
| --- | --- | --- |
| `stack.soc` | int | Stack state of charge (%) |
| `stack.status` | string | Stack status text (e.g. `Standby`) |
| `stack.voltage_mV` | int | Average stack voltage (mV) |
| `stack.current_mA` | int | Total stack current (mA); negative while charging |
| `stack.temperature` | int | Stack temperature |
| `stack.batteryCount` | int | Number of present modules |
| `stack.last_update` | string | Time of the last PWR frame (`HH:MM:SS`) |
| `modules[]` | array | One entry per **present** module |
| `modules[].index` | int | Module number (1-based) |
| `modules[].soc` | int | Module state of charge (%) |
| `modules[].voltage_mV` | int | Module voltage (mV) |
| `modules[].current_mA` | int | Module current (mA) |
| `modules[].temperature_mC` | int | Module temperature (protocol units) |
| `modules[].present` | bool | Always `true` (absent modules are skipped) |
| `modules[].cellMin_mV` / `cellMax_mV` / `cellDiff_mV` | int | Min/max cell voltage and delta (mV), from PWR `Vlow`/`Vhigh`; `-1` when unavailable |
| `cells[]` | array | Present only with `?module=N`; single object: `module` (index) and `cells[]` of `{v, soc}` — `v` = cell voltage (mV), `soc` = cell SOC (%) |
| `stats` | object | Present only with `?module=N`; per-module cell summary |
| `stats.lastMax_mV` / `lastMin_mV` / `lastDelta_mV` | int | Last known cell extremes/delta (mV) |
| `stats.lastMaxCell` / `lastMinCell` | int | Cell numbers of the extremes; `0` unless BAT polling feeds them |
| `stats.todayValid` | bool | `true` when the day store matches the current calendar day |
| `stats.todayMax_mV` / `todayMin_mV` / `todayDelta_mV` | int | Today's extremes (mV); `-1` when not valid |
| `stats.todayMaxCell` / `todayMinCell` | int | Cell numbers; `0` unless BAT polling feeds them |
| `stats.todayMaxMin` / `todayMinMin` / `todayDeltaMin` | int | Capture time as minutes since midnight; `-1` when unknown |
| `events` | int | Current health-history event count |

**Errors:** `503` — server mode disabled.

### GET `/api/dashboard` — Public

Combined snapshot behind the web Dashboard: WiFi + remote state, MQTT, battery overview,
health summary, SD card and system info. Sent as chunked JSON.

**Response — `200 application/json`**

```json
{
  "wifi": {
    "mode": "STA",
    "ssid": "home-wifi",
    "ip": "192.168.1.50",
    "rssi": -58,
    "remote": { "mode": "off", "connected": false, "serverIp": "" }
  },
  "mqtt": {
    "connected": true,
    "enabled": true,
    "server": "192.168.1.10",
    "port": 1883,
    "last_contact": "10:15:40"
  },
  "battery": {
    "modules": 2,
    "last_update": "10:15:32",
    "overview": {
      "soc": 97,
      "status": "Standby",
      "voltage_mV": 51800,
      "current_mA": -1250,
      "powerW": -64,
      "temperature": 25
    }
  },
  "health": {
    "status": "OK",
    "color": "green",
    "cellMin": 3312,
    "cellMax": 3345,
    "cellDiff": 33,
    "maxCellDiff": 33.0,
    "soh": 98.5,
    "events": 0
  },
  "sdCard": {
    "status": "ok",
    "freeSpacePercent": 82,
    "totalBytes": 31014653952,
    "usedBytes": 5602877440
  },
  "system": {
    "time": "2026-12-19 10:15:45",
    "uptime": "2h 13m 5s",
    "version": "0.98",
    "cpu": { "load0": 35, "load1": 4, "tasks": [] },
    "mem": {
      "heap_total": 293228,
      "heap_free": 141376,
      "heap_used": 151852,
      "heap_min_free": 98304,
      "heap_largest": 112640
    }
  }
}
```

**Fields**

| Field | Type | Description |
| --- | --- | --- |
| `wifi.mode` | string | Always `STA` |
| `wifi.ssid` / `wifi.ip` / `wifi.rssi` | string / string / int | Connected network, local IP, signal (dBm) |
| `wifi.remote.mode` | string | `server` / `client` / `off` |
| `wifi.remote.connected` | bool | Client mode and server currently reachable |
| `wifi.remote.serverIp` | string | Configured server IP (client mode) |
| `mqtt.connected` / `mqtt.enabled` | bool | Broker connection / effective enabled state (client mode forces `enabled=false`) |
| `mqtt.server` / `mqtt.port` / `mqtt.last_contact` | string / int / string | Broker address and last successful publish/contact time |
| `battery.modules` | int | Present module count |
| `battery.last_update` | string | Last PWR frame time |
| `battery.overview.soc` | int | Stack SOC (%) |
| `battery.overview.status` | string | Stack status; `Disconnected` when no data |
| `battery.overview.voltage_mV` / `current_mA` | int | Stack voltage (mV) / total current (mA) |
| `battery.overview.powerW` | int | Computed power (W), 64-bit safe; sign follows current direction |
| `battery.overview.temperature` | int | Stack temperature |
| `health.status` / `health.color` | string | Strongest message (`OK`/warning/error text) and `green`/`yellow`/`red` |
| `health.cellMin` / `cellMax` / `cellDiff` / `maxCellDiff` | float | Stack cell extremes and max per-module delta (mV) |
| `health.soh` | float \| null | Mean module SOH (%); `null` when unknown |
| `health.events` | int | Health-history event count |
| `sdCard.status` | string | `ok` or `unavailable`; when `unavailable` no other SD fields are sent |
| `sdCard.freeSpacePercent` / `totalBytes` / `usedBytes` | int | SD card usage (only when `ok`) |
| `system.time` | string | Local time `YYYY-MM-DD HH:MM:SS` |
| `system.uptime` | string | Uptime string |
| `system.version` | string | Firmware version |
| `system.cpu.load0` / `load1` | int \| string | Per-core load %, averaged over the last 5 s; `"n/a"` during the first seconds after a start |
| `system.cpu.tasks[]` | array | Always empty; kept for existing clients |
| `system.mem.heap_*` | int | 8-bit-capable heap totals (bytes); `heap_used` = total−free |
| `system.mem.psram_*` | int | Present only when PSRAM exists (not on the CYD) |

### GET `/api/health` — Public

Module health, today's cell extremes, health-history events and the diff thresholds.

**Response — `200 application/json`**

```json
{
  "modules": [
    {
      "index": 1,
      "status": "Normal",
      "tempMax": 25,
      "cellMin": 3312,
      "cellMax": 3345,
      "cellDiff": 33,
      "todayMin": 3.30,
      "todayMinCell": 3,
      "todayMinTime": "10:10",
      "todayMax": 3.35,
      "todayMaxCell": 7,
      "todayMaxTime": "10:12",
      "deltaToday": 0.05,
      "deltaTodayTime": "10:12"
    }
  ],
  "stack": { "cellMin": 3312, "cellMax": 3345, "cellDiff": 33 },
  "ok": [1, 2],
  "warn": [],
  "error": [],
  "events": [
    { "date": "2026-12-19 10:05:00", "module": 1, "event": "Warning: threshold reached" }
  ],
  "strongest": "OK",
  "color": "green",
  "config": { "cellDiffWarn": 100, "cellDiffError": 150 }
}
```

**Fields**

| Field | Type | Description |
| --- | --- | --- |
| `modules[].index` | int | Module number |
| `modules[].status` | string | Web status text (e.g. `Normal`) |
| `modules[].tempMax` | float | Highest module temperature |
| `modules[].cellMin` / `cellMax` / `cellDiff` | float | Cell extremes/delta (**mV**) |
| `modules[].todayMin` / `todayMax` / `deltaToday` | float | Today's extremes/delta (**V**); `-1` when unknown |
| `modules[].todayMinCell` / `todayMaxCell` | int | Cell numbers; `0` unless BAT polling feeds them |
| `modules[].todayMinTime` / `todayMaxTime` / `deltaTodayTime` | string | Capture time `HH:MM`; empty unless BAT polling feeds them |
| `stack.cellMin` / `cellMax` / `cellDiff` | float | Stack cell extremes/delta (mV) |
| `ok` / `warn` / `error` | array of int | Module numbers grouped by health state |
| `events[]` | array | Health-history events, newest first: `date`, `module`, `event` |
| `strongest` / `color` | string | Strongest message and `green`/`yellow`/`red` |
| `config.cellDiffWarn` / `cellDiffError` | int | Cell-diff thresholds (mV; defaults 100 / 150) |

### POST `/api/health` — Auth

Update the cell-diff thresholds. Body: `{ "cellDiffWarn": <int mV>, "cellDiffError": <int mV> }`
(omitted keys keep their current value). Response `200 text/plain`: `Health config saved`.
Errors: `400` missing/invalid body, `409` client mode.

### POST `/api/health/reset` — Auth

Clears the health history and re-derives state from the current snapshot.
Response `200 text/plain`: `OK`. Error: `409` client mode.

### GET `/api/modules` — Public

Per-module PWR snapshot (same double buffer as the TFT MODULES screen).

**Response — `200 application/json`**

```json
{
  "stack": {
    "soc": 97, "status": "Standby", "voltage_mV": 51800, "current_mA": -1250,
    "temperature": 25, "batteryCount": 2, "last_update": "10:15:32"
  },
  "modules": [
    { "index": 1, "soc": 97, "voltage_mV": 51800, "current_mA": -620,
      "temperature_mC": 25, "cellDiff": 33.0, "baseSt": "Standby" }
  ]
}
```

`stack` mirrors `/api/remote/data`. `modules[].cellDiff` is a float (mV) or `-1`;
`modules[].baseSt` is the module `Base.St`/`Base` field (empty string when absent).
Error: `409` client mode.

### GET `/api/statistics` — Public

Per-module STAT snapshot.

**Response — `200 application/json`**

```json
{
  "enableStat": true,
  "modules": [
    { "index": 1, "device": "US3000C", "soh": 98.5, "cycles": 120, "capAh": 100,
      "ov": 0, "hv": 0, "lv": 0, "uv": 0, "lifeWarn": 0, "lifeAlarm": 0 }
  ]
}
```

`soh` = state of health (%), `cycles` = charge cycles, `capAh` = capacity (Ah);
`ov`/`hv`/`lv`/`uv` = over-voltage / high-voltage / low-voltage / under-voltage alarm
counters; `lifeWarn`/`lifeAlarm` = end-of-life warning/alarm. Error: `409` client mode.

### POST `/api/statistics/load` — Auth

Queues `stat N` for every present module to refresh the snapshot immediately.
Response `200 text/plain`: `OK`. Errors: `400` no modules, `409` client mode.

### GET `/api/cells` — Public

Per-module cell voltages and SOCs (fed from BAT frames).

**Response — `200 application/json`**

```json
{
  "enableBat": true,
  "intervalBat": 300000,
  "batLoading": false,
  "modules": [
    { "index": 1, "voltages": [3312, 3315, 3318], "socs": [97, 97, 97] }
  ]
}
```

`voltages` in mV, `socs` in %; modules without BAT data have empty arrays.
Error: `409` client mode.

### POST `/api/cells/load` — Public

Queues a `bat N` batch for every present module (only when `enableBat` is false — the
scheduler owns BAT polling otherwise). Response `200 text/plain`: `OK`.
Errors: `400` no modules, `409` client mode / BAT polling managed by scheduler / batch already loading.

### GET `/api/screen` — Auth

Screen configuration, runtime state and a read-only view of the values the TFT renders
(diagnostic: shows whether local frames or the remote poller reached the display).

**Response — `200 application/json`**

```json
{
  "config": {
    "enabled": true, "touch": true, "brightness": 80,
    "scheduled": false, "offHour": 0, "offMin": 0, "onHour": 0, "onMin": 0,
    "refreshSec": 10, "darkMode": true, "autoOff": true, "autoOffSec": 30
  },
  "state": { "screenOn": true, "wifiOk": true, "timeValid": true },
  "view": {
    "hasData": true, "fresh": true, "ageMs": 1234,
    "volt_mV": 51800, "curr_mA": -1250, "soc": 97, "powerW": -64,
    "status": "Standby", "modules": 2, "redraw": false
  }
}
```

| Field | Type | Description |
| --- | --- | --- |
| `config.enabled` | bool | Master switch (stored value, not the live backlight) |
| `config.touch` | bool | Touch enabled |
| `config.brightness` | int | Backlight 0–100 (%) |
| `config.scheduled` | bool | Timed on/off schedule enabled |
| `config.offHour`/`offMin`/`onHour`/`onMin` | int | Schedule off/on time (0–23 / 0–59) |
| `config.refreshSec` | int | Minimum data-redraw period (s; 0 = every update) |
| `config.darkMode` | bool | Dark theme |
| `config.autoOff` / `autoOffSec` | bool / int | Auto power-off and its delay (1–9999 s) |
| `state.screenOn` | bool | Backlight currently on |
| `state.wifiOk` | bool | Connected or in AP mode (required to allow screen-off) |
| `state.timeValid` | bool | System clock valid (schedule needs it) |
| `view.hasData` / `view.fresh` / `view.ageMs` | bool / bool / int | Display data present / fresh / age in ms |
| `view.volt_mV` / `curr_mA` / `soc` / `powerW` | int | Rendered stack values |
| `view.status` / `view.modules` / `view.redraw` | string / int / bool | Rendered status text, module count, pending redraw |

### POST `/api/screen` — Auth

Save screen configuration. Body keys (omitted keys keep their value): `enabled`, `touch`,
`brightness` (0–100), `scheduled`, `offHour` (0–23), `offMin` (0–59), `onHour` (0–23),
`onMin` (0–59), `refreshSec` (0–255), `darkMode`, `autoOff`, `autoOffSec` (1–9999).

Rules: turning the screen **off** requires WiFi available (`400` otherwise); `scheduled`
and `autoOff` are mutually exclusive (Schedule wins — `autoOff` is forced false); the
screen is only force-switched when `enabled` actually changed. Response `200 text/plain`:
`Screen config saved`. Errors: `400` missing body / no WiFi, `409` invalid JSON.

### GET `/api/log` — Auth

Returns the device log buffer as `text/plain` (snapshot).

### GET `/api/log/level` — Auth

**Response — `200 application/json`**: `{ "info": true, "warn": true, "error": true, "debug": false }`

### POST `/api/log/level` — Auth

Body `{ "info": bool, "warn": bool, "error": bool, "debug": bool }` (omitted keys keep
their value; `debug` defaults to false). `debug` is not stored: every start switches it off.
Response `200 text/plain`: `Log level updated`.
Errors: `400` missing/invalid body.

## Battery data configuration

The three configuration endpoints (`/api/pwr/base`, `/api/bat/cells`, `/api/stat/values`)
share the same response shape: a `config` block, an `mqtt` block, parallel `headers`/
`values` arrays and a `fields` array. Each **field object** has this shape:

| Field | Type | Description |
| --- | --- | --- |
| `name` | string | Protocol field name (e.g. `Voltage`, `Vlow`) |
| `display` | string | Label shown in the web UI |
| `factor` | string | Scaling factor applied to the raw value |
| `unit` | string | Unit label |
| `sendMQTT` | bool | Publish this field over MQTT |
| `sendPayload` | bool | Include this field in the payload |
| `raw` / `value` | string | Current raw value from the last frame |

The characters `|`, CR and LF are removed from `display`, `factor` and `unit` when they are saved.

Only fields stored in NVS are returned in `fields`. The matching `POST .../set` endpoints
accept the same `fields` array (plus `config`/`mqtt`) and persist it.

### GET `/api/pwr/base` — Auth

**Response — `200 application/json`**

```json
{
  "config": { "intervalPwr": 60000, "useFahrenheit": false },
  "mqtt": { "topicStack": "Pylontech/Stack", "topicPwr": "Pylontech/Stack/pwr" },
  "headers": ["Voltage", "Current", "SOC"],
  "values": ["51800", "-1250", "97"],
  "fields": [
    { "name": "Voltage", "display": "Voltage", "factor": "1", "unit": "mV",
      "sendMQTT": true, "sendPayload": true, "raw": "51800", "value": "51800" }
  ]
}
```

`config.intervalPwr` in ms (default 60000, minimum 10000: a lower one gets `400`); `config.useFahrenheit` sends every
temperature over MQTT in °F, also the stack maximum. Error: `409` client mode.

### POST `/api/pwr/set` — Auth

Body: `{ "config": { "intervalPwr": <int ms>, "useFahrenheit": <bool> },
"mqtt": { "topicStack": <string>, "topicPwr": <string> },
"fields": [ <field objects with name/display/factor/unit/sendMQTT/sendPayload> ] }`.
New field names are created with defaults. Response `200 text/plain`: `PWR settings saved`.
Errors: `400` missing/invalid body, `409` client mode.

### GET `/api/bat/cells` — Auth

**Response — `200 application/json`**

```json
{
  "config": { "intervalBat": 300000, "enableBat": true, "presentModules": 2, "minIntervalBatMs": 10000 },
  "mqtt": { "topicBat": "Pylontech/Stack/bat", "cellPrefix": "cell" },
  "headers": ["Cell1", "Cell2"],
  "values": ["3312", "3315"],
  "fields": [ { "name": "Cell1", "display": "Cell 1", "factor": "1", "unit": "mV",
                "sendMQTT": true, "sendPayload": true, "raw": "3312", "value": "3312" } ]
}
```

`config.intervalBat` in ms (default 300000); `config.enableBat` master switch for BAT
parsing; `config.presentModules` = present module count; `config.minIntervalBatMs` =
recommended minimum (5000 ms × module count). Error: `409` client mode.

### POST `/api/bat/set` — Auth

Body: `{ "config": { "intervalBat": <int ms>, "enableBat": <bool> },
"mqtt": { "topicBat": <string>, "cellPrefix": <string> }, "fields": [ ... ] }`.
Rules: `intervalBat` must be ≥ 10000 ms (`400` otherwise); the BAT parser cannot be
disabled while a BAT export is running (`409`). Response `200 text/plain`: `BAT settings
saved` (appends a warning when the interval is below `minIntervalBatMs`).
Errors: `400`, `409`.

### GET `/api/stat/values` — Auth

**Response — `200 application/json`**

```json
{
  "config": { "intervalStat": 1800000, "enableStat": true },
  "mqtt": { "topicStat": "Pylontech/Stack/stat" },
  "headers": ["SOH", "Cycles"],
  "values": ["98.5", "120"],
  "fields": [ { "name": "SOH", "display": "SOH", "factor": "1", "unit": "%",
                "sendMQTT": true, "sendPayload": true, "raw": "98.5", "value": "98.5" } ]
}
```

`config.intervalStat` in ms (default 1800000, minimum 60000: a lower one gets `400`); `config.enableStat` master switch.
Error: `409` client mode.

### POST `/api/stat/set` — Auth (packed wire format)

**Not plain JSON.** The body is a small JSON header on the first line, then one packed
record per line: `name|display|factor|unit|mqtt`. The JSON header carries `config` and
`mqtt`:

```
{"config":{"intervalStat":1800000,"enableStat":true},"mqtt":{"topicStat":"Pylontech/Stack/stat"}}
SOH|SOH|1|%|1
Cycles|Cycles|1||0
```

A stale page sending the old single-object JSON body is rejected (`400`). `sendPayload`
is intentionally preserved (the Statistics page has no Send control). Response `200
text/plain`: `STAT settings saved`. When `enableStat` is true a `stat N` frame is queued
per present module. Errors: `400` missing/invalid body or stale format, `409` client mode.

## Connectivity & device settings

All `POST` bodies below are JSON (`application/json`); omitted keys keep their current
value. All answer `text/plain` with a confirmation unless noted.

### WiFi

- **GET `/api/wifi`** — Auth. Response `200 application/json`:
  `{ "connected": bool, "ssid": string, "rssi": int, "ip": string, "mac": string, "enabled": bool }`
- **POST `/api/wifi`** — Auth. Body `{ "ssid": string, "pass": string }` → connects.
  Response `200 text/plain`: `Connecting…`. Error `400` (missing body / empty SSID).
- **POST `/api/wifi/enabled`** — Auth. Body `{ "enabled": bool }` → enables/disables the
  radio (disabling persists the flag then stops it). Response `200 application/json`:
  `{ "ok": true, "enabled": bool }`. Error `400` missing body.
- **GET `/api/wifi/scan`** — Auth. Response `200 application/json`:
  `{ "nets": [ { "ssid": string, "rssi": int, "enc": int } ] }` (`enc` = WiFi encryption type code).

### Access point

- **GET `/api/ap`** — Auth. Response `200 application/json`:
  `{ "ssid": string, "passwordEnabled": bool, "hasPassword": bool }`. The stored password is
  never returned.
- **POST `/api/ap`** — Auth. Body `{ "passwordEnabled": bool, "password": string }`. The
  password must have 8–63 printable ASCII characters; an empty value keeps the stored one.
  If the AP is active and its security changes, it restarts and drops its clients. Response
  `200 text/plain`: `Access point saved`. Error `400` (invalid password, a
  field of the wrong type, or protection enabled with no password). Factory default: open AP.

### Network (static IP / DHCP)

- **GET `/api/network`** — Auth. Response `200 application/json`:
  `{ "dhcp": bool, "ip": string, "mask": string, "gw": string, "dns": string }`
  (`dhcp` = true when no static IP is configured).
- **POST `/api/network`** — Auth. Body `{ "dhcp": bool, "ip": string, "mask": string,
  "gw": string, "dns": string }` → `200 text/plain`: `Network saved`. With `dhcp` false the
  addresses are checked: mask from /8 to /30, gateway in the same network, and `dns` may be
  empty (the gateway is used). It applies on the next start or WiFi connection. Error `400`.

### Time / NTP / timezone

- **GET `/api/time`** — Auth. Response `200 application/json`:
  `{ "manual_mode": bool, "manual_date": string, "manual_time": string,
     "use_gateway_ntp": bool, "manual_ntp": bool, "server": string, "server_in_use": string,
     "timezone": string }`. `server` is the saved manual server; `server_in_use` is the one
  asked now, empty before the first sync and in manual time mode.
- **POST `/api/time`** — Auth. Body with the same keys except `server_in_use` (`manual_date` = `YYYY-MM-DD`,
  `manual_time` = `HH:MM`, `server` keeps the saved one when missing and is `pool.ntp.org` when
  empty, `timezone` e.g. `Africa/Casablanca`). Applies the timezone and the NTP server at
  once, and the manual clock immediately when `manual_mode` is set
  with a complete date+time. Response `200 text/plain`: `Time saved`. Error `400`.

### MQTT

- **GET `/api/mqtt`** — Auth. Response `200 application/json`:
  `{ "enabled": bool, "server": string, "port": int, "user": string, "topic": string }`
  (`topic` = topic prefix). Error `409` client mode.
- **POST `/api/mqtt`** — Auth. Body `{ "enabled": bool, "server": string, "port": int,
  "user": string, "pass": string, "topic": string }` (an empty `pass` keeps the stored
  one; `topic` default `Pylontech`). Saves and reconnects. Response `200 text/plain`:
  `MQTT saved`. Errors `400`, `409` client mode.

### Remote monitoring configuration

- **GET `/api/remote`** — Auth. Response `200 application/json`:
  `{ "serverMode": bool, "clientMode": bool, "serverIp": string, "intervalSec": int }`
- **POST `/api/remote`** — Auth. Body `{ "serverMode": bool, "clientMode": bool,
  "serverIp": string, "intervalSec": int }`. Rules: `intervalSec` ≥ 10 (`400` otherwise);
  server and client are mutually exclusive (`400`); client mode requires a valid IPv4
  `serverIp` (`400`). Saves, then syncs MQTT to the new mode. Response `200 text/plain`:
  `Remote saved`. Errors `400`.

### Scheduled reboot

- **GET `/api/autoreboot`** — Auth. Response `200 application/json`:
  `{ "enabled": bool, "time": "HH:MM", "days": int }`
- **POST `/api/autoreboot`** — Auth. Body `{ "enabled": bool, "time": "HH:MM",
  "days": int }`. `time` must be `HH:MM` (00–23 / 00–59) and `days` 1–365 (`400`
  otherwise). Resets the reboot anchor. Response `200 text/plain`: `Automatic restart saved`.

### UI language

- **GET `/api/language`** — Public. Response `200 application/json`: `{ "language": "en" | "es" }`
- **POST `/api/language`** — Auth. Body `{ "language": "en" | "es" }` (`400` if not
  `en`/`es`). Response `200 application/json`: `{ "ok": true, "language": "en" | "es" }`

### Password

- **GET `/api/password`** — Auth. Response `200 application/json`: `{ "isDefault": bool }`
  (`true` while the factory password is in use). The password itself is never returned.
- **POST `/api/password`** — Auth. Body `{ "password": string }`. Must be alphanumeric
  (A–Z a–z 0–9), 8 to 20 characters (`400` otherwise); an empty value leaves it unchanged.
  A shorter password stored by an earlier version keeps working.
  Response `200 text/plain`: `Password saved` (or `Password unchanged` when empty).

## File manager (`/fm/*`)

Volume rule shared by all `/fm/*` endpoints: a path starting with `/sd` (or equal to
`/sd`) addresses the **SD card**, every other path addresses **SPIFFS**. A bare file name
with no directory is searched in SPIFFS first, then SD. Paths containing `..` are
rejected. All are **Auth**; SD-volume operations answer `409` in client mode and `503`
when the SD card is not ready.

### GET `/fm/list`

Query parameter `path` (directory, default `/`). Response `200 application/json`: an array
of `{ "name": string, "size": int, "type": "file" | "dir", "link"?: string }` (`link` only
on directories). Returns `[]` when the SD path is requested but the card is not ready.

### GET `/fm/download`

Query parameters `file` (required) and optional `path` (containing directory). Streams the
file as an attachment (`Content-Disposition: attachment`), content type inferred from the
extension, in 512-byte chunks. Errors: `400` missing/invalid path, `404` not found.

### POST `/fm/delete`

Query parameters `file` (required) and optional `path`. Deletes one file. Response `200
text/plain`: `OK`. Errors: `400`, `404`.

### POST `/fm/deleteall`

Query parameter `path` (directory, default `/`). Deletes the files **directly inside** that
directory (non-recursive; sub-directories are skipped). Response `200 application/json`:
`{ "deleted": int, "failed": int }`. Errors: `400` invalid/empty path or traversal,
`404` directory not found.

### POST `/fm/upload`

Multipart upload. Form fields: `file` (the file, its name is the target path) and optional
`path` (target directory; with `path=/sd...` the file lands on the card, otherwise SPIFFS
root). Response `200 text/plain`: `OK`. Errors: `401` unauthorized, `400` invalid path,
`409` SD in client mode, `503` SD not available, `500` write failed.

## SD card logging & export (`/api/sdcard/*`)

All **Auth**; all answer `409` in client mode.

### GET `/api/sdcard/config`

**Response — `200 application/json`**

```json
{
  "enabled": true, "selectPwr": true, "selectBat": false,
  "recordsPerFile": 1000, "exportTimeoutMs": 600000, "sdReady": true,
  "queryIntervalPwr": 60, "queryIntervalBat": 300, "enableBat": true
}
```

`selectPwr`/`selectBat` = what to export (persisted as `logPwr`/`logBat`);
`recordsPerFile` (100–100000); `exportTimeoutMs` (60000–3600000, BMS History only);
`queryIntervalPwr`/`queryIntervalBat` in **seconds** (from the Battery/Cells config);
`enableBat` = BAT parser state. `enabled` is kept for backward compatibility only.

### POST `/api/sdcard/config`

Body (omitted keys keep their value): `enabled`, `logPwr`/`selectPwr`, `logBat`/`selectBat`
(aliases accepted), `recordsPerFile` (clamped 100–100000), `exportTimeoutMs` (clamped
60000–3600000). Response `200 application/json`: the **updated config** (same shape as the
GET). Errors: `400` missing/invalid body.

### POST `/api/sdcard/export/data`

Starts a battery-data export (PWR and/or BAT in one session). Body (optional):
`{ "timeFrom": uint, "timeTo": uint, "pwr" | "selectPwr": bool, "bat" | "selectBat": bool,
"modules": [int], "recordsPerFile": uint }`. The selection, optional From/To window (Unix
seconds; `0`/omitted = unbounded) and record rotation are persisted. Validation: at least
one of PWR/BAT must be selected; BAT requires `enableBat`; a From/To window needs a valid
clock and a `timeTo` in the future. Response `202 text/plain`: `Data export started
(<kinds>)`. Errors: `400` (not ready / no selection / BAT disabled / bad window / no clock
/ past end), `409` export already in progress, `500` start failed.

### POST `/api/sdcard/export/history`

Starts a BMS History export for one module. Body (optional): `{ "module": int,
"exportTimeoutMs": uint }` (the timeout is clamped 60000–3600000 and persisted). `module`
must be > 0. Response `202 text/plain`: `History export started`. Errors: `400` module
required, `409` already exporting, `500` start failed.

### POST `/api/sdcard/export/stop`

Stops the running export. Response `200 text/plain`: `Export stopped`.

### GET `/api/sdcard/export/status`

**Response — `200 application/json`**

```json
{
  "state": "running", "kind": "data", "kinds": ["pwr", "bat"], "module": 0,
  "filesCreated": 3, "currentFile": "/exports/data_0003.csv", "recordsInCurrentFile": 420,
  "progressPercent": 42, "error": "", "sdReady": true, "freeSpacePercent": 80,
  "buttonText": "Stop export", "optionsLocked": true, "exportKind": 0,
  "scheduledFrom": 0, "scheduledTo": 0,
  "queryIntervalInfo": "Note: PWR/BAT exports use the query interval ...",
  "batParserRequired": false, "selectPwr": true, "selectBat": false
}
```

| Field | Type | Description |
| --- | --- | --- |
| `state` | string | `idle` / `scheduled` / `running` / `stopped` / `completed` / `error` / `timeout` |
| `kind` | string | `data` / `history` / `none` |
| `kinds` | array | Kinds covered by the session (e.g. `["pwr","bat"]`) |
| `module` | int | Module for a history export (0 = n/a) |
| `filesCreated` / `currentFile` / `recordsInCurrentFile` | int / string / int | Progress counters |
| `progressPercent` | int | Percent of the current file |
| `error` | string | Last error text (empty when none) |
| `sdReady` / `freeSpacePercent` | bool / int | Card state |
| `buttonText` / `optionsLocked` / `exportKind` | string / bool / int | UI hints |
| `scheduledFrom` / `scheduledTo` | uint | Window bounds (0 = unbounded) |
| `queryIntervalInfo` / `batParserRequired` / `selectPwr` / `selectBat` | string / bool | UI notes and current selection |

## Console & diagnostics

- **POST `/req`** — Auth. Query parameter `code` = a raw battery console command (e.g.
  `pwr`, `bat 1`, `stat 2`). Enqueues it on the scheduler. Response `200 text/plain`:
  `OK`. Errors: `400` empty command, `409` client mode (no local battery).
- **GET `/api/lastframe`** — Auth. Never waits. Without parameters, the last battery
  response as `text/plain`, whatever command it belongs to. With `cmd` = the command given to
  `POST /req`: `200` and its response once, or `204` while it has not arrived. Only the newest
  request is kept. Error `409` client mode.
- **GET `/api/framedump`** — Auth. Returns the last raw frame dump as `text/plain`.
  Error `409` client mode.

## Service & control

- **GET `/api/version`** — Auth. Response `200 text/plain`: the firmware version (e.g.
  `0.98`).
- **GET `/api/storageinfo`** — Auth. Response `200 application/json`:
  `{ "spiffs_total": int, "spiffs_used": int, "spiffs_free": int,
     "nvs_total": int, "nvs_used": int, "nvs_free": int }` (bytes / NVS entries).
- **POST `/api/restart`** — Auth. Reboots the device. Response `200 text/plain`:
  `Restarting` (reboot follows ~200 ms later).
- **POST `/api/factoryreset`** — Auth. Wipes NVS and reboots (factory reset). Response
  `200 text/plain`: `Factory reset`.
- **POST `/api/wifireset`** — Auth. Clears WiFi credentials and drops to AP-only mode.
  Response `200 text/plain`: `WiFi reset`.
- **POST `/api/ota`** — Auth. Firmware upload (multipart, field `file`). The filename must
  end in `.bin` **and** contain `Pylontech`; the image must be at least 100 KB and fit the
  app partition (1,769,472 bytes). Flashes the inactive OTA slot and reboots only on
  success. Response `200 text/plain`: `OK` (or `500`
  `OTA error`). Errors: `400` bad name/size or missing file, `401` unauthorized, `500` flash
  error; the device keeps running the current firmware.
- **GET `/api/arduinoota`** — Auth. Response `200 application/json`: `{ "enabled": bool }`.
- **POST `/api/arduinoota`** — Auth. Body `{ "enabled": bool }` (`400` otherwise). Turns the
  ArduinoOTA listener (Arduino IDE network port, `3232`) on or off without a restart. Off by
  default; it asks for the config password. Response: same as `GET`.

> **OTA safety:** only flash an image produced by a fresh build of this firmware. Flashing
> a stale or foreign `.bin` can brick the device or downgrade it.

---

**----Español----**

# Español

## Visión general

El dispositivo ejecuta un servidor HTTP en el puerto **80**. Cada endpoint se alcanza en
`http://<ip-del-dispositivo>/...`. Las respuestas son `application/json` o `text/plain`.

La API tiene dos niveles de acceso:

| Acceso | Significado |
| --- | --- |
| **Pública** | Sin autenticación. Invocable por cualquier cliente de la red (la usan los clientes de monitorización remota y la SPA previo login). |
| **Basic Auth** | Requiere autenticación HTTP Basic. Usuario `admin`, contraseña = la configurada (por defecto `12345`), realm `Pylontech`. Una credencial ausente/inválida devuelve `401`. |

Las peticiones que no son `GET` y llevan una cabecera `Origin` de otro sitio se rechazan con
`403`, aunque la contraseña sea válida, para que otra página web no pueda usar las
credenciales guardadas en el navegador. No afecta a los clientes que no envían `Origin`, como
`curl`. Un proxy inverso debe conservar la cabecera `Host` original.

> **Nota de seguridad.** Varios endpoints de datos son **públicos por diseño**
> (`/api/remote/data`, `/api/dashboard`, `/api/modules`, `/api/health`, `/api/statistics`,
> `/api/cells`, `GET /api/language`) para que los clientes remotos y la SPA
> puedan leerlos sin iniciar sesión. Exponen datos de la batería y el estado WiFi/MQTT.
> Mantén el dispositivo en una red fiable, o cambia la contraseña por
> defecto y restringe el puerto 80, si esto no es aceptable.

### Restricciones por modo cliente

Cuando el dispositivo funciona en **modo cliente de monitorización remota**
(`config.remote.clientMode`) no tiene batería local, de modo que todo endpoint dependiente
de la batería responde **`409 Conflict`** en lugar de trabajar: MQTT, `/api/pwr/*`,
`/api/bat/*`, `/api/stat/*`, `/api/modules`, `/api/cells` (+`/load`), `/api/statistics`
(+/`load`), `/api/health` (+/`reset`, POST), `/api/sdcard/*`, `/fm/*` en el volumen SD,
`/req`, `/api/lastframe`, `/api/framedump`.

### Convenciones

- Los **intervalos** en los endpoints respaldados por config están en **milisegundos**
  (`intervalPwr`, `intervalBat`, `intervalStat`) salvo que el campo se nombre explícitamente en segundos.
- Las **tensiones** están en **milvoltios (mV)** y las **corrientes en miliamperios (mA)**
  salvo que el campo se nombre explícitamente en voltios (V) — ver las notas por endpoint.
- Los **errores** se devuelven como `text/plain` con el código de estado HTTP: `400`
  entrada inválida, `401` no autorizado, `404` no encontrado, `409` deshabilitado por modo
  cliente / conflicto, `500` error del servidor, `503` servicio no disponible (p. ej. modo
  servidor apagado, SD no lista).
- Los endpoints **que cambian estado** `POST` aceptan un cuerpo JSON
  (`Content-Type: application/json`, leído vía el cuerpo crudo `plain`) y responden
  `text/plain` con un mensaje de confirmación.

## Índice de endpoints

`P` = Pública, `A` = Basic Auth. Las páginas HTML (`/`, `/service`, `/filemanager`,
`/pages_*.html`) son el shell de la SPA y las vistas protegidas, no APIs de datos.

| Método | Ruta | Acceso | Propósito |
| --- | --- | --- | --- |
| GET | `/api/remote/data` | P | Instantánea pública de la batería para clientes remotos |
| GET | `/api/dashboard` | P | Dashboard combinado (WiFi, MQTT, batería, salud, SD, sistema) |
| GET | `/api/log` | A | Búfer del log del dispositivo (texto) |
| GET | `/api/log/level` | A | Flags de nivel de log |
| POST | `/api/log/level` | A | Fijar los flags de nivel de log |
| GET | `/api/language` | P | Idioma de la UI (`en`/`es`) |
| POST | `/api/language` | A | Fijar el idioma de la UI |
| GET | `/api/modules` | P | Instantánea PWR por módulo + delta de celdas |
| GET | `/api/health` | P | Salud por módulo, extremos de celdas de hoy, eventos, umbrales |
| POST | `/api/health` | A | Actualizar umbrales de aviso/error de delta de celdas |
| POST | `/api/health/reset` | A | Borrar el historial de salud |
| GET | `/api/statistics` | P | Instantánea STAT por módulo (SOH, ciclos, alarmas) |
| POST | `/api/statistics/load` | A | Encolar `stat N` para cada módulo presente |
| GET | `/api/cells` | P | Tensiones de celdas + SOC por módulo |
| POST | `/api/cells/load` | P | Encolar `bat N` para cada módulo presente |
| GET | `/api/screen` | A | Config de pantalla + estado en runtime + vista renderizada |
| POST | `/api/screen` | A | Guardar la config de pantalla |
| GET | `/api/pwr/base` | A | Config de campos PWR + valores actuales |
| POST | `/api/pwr/set` | A | Guardar la config de campos PWR |
| GET | `/api/bat/cells` | A | Config de campos de celdas BAT + valores actuales |
| POST | `/api/bat/set` | A | Guardar la config de campos de celdas BAT |
| GET | `/api/stat/values` | A | Config de campos STAT + valores actuales |
| POST | `/api/stat/set` | A | Guardar la config de campos STAT (formato empaquetado) |
| GET | `/api/wifi` | A | Estado WiFi |
| POST | `/api/wifi` | A | Conectar a una red WiFi |
| POST | `/api/wifi/enabled` | A | Activar/desactivar el radio WiFi |
| GET | `/api/wifi/scan` | A | Escanear redes cercanas |
| GET | `/api/ap` | A | Ajustes de contraseña del punto de acceso |
| POST | `/api/ap` | A | Guardar la contraseña del punto de acceso |
| GET | `/api/network` | A | Ajustes IP estática / DHCP |
| POST | `/api/network` | A | Guardar ajustes de red |
| GET | `/api/time` | A | Ajustes de hora/NTP/zona horaria |
| POST | `/api/time` | A | Guardar ajustes de hora |
| GET | `/api/mqtt` | A | Ajustes MQTT |
| POST | `/api/mqtt` | A | Guardar ajustes MQTT |
| GET | `/api/remote` | A | Config de monitorización remota |
| POST | `/api/remote` | A | Guardar la config de monitorización remota |
| GET | `/api/autoreboot` | A | Ajustes de reinicio programado |
| POST | `/api/autoreboot` | A | Guardar ajustes de reinicio programado |
| GET | `/api/password` | A | Si se usa la contraseña de fábrica |
| POST | `/api/password` | A | Cambiar la contraseña de configuración |
| GET | `/api/version` | A | Versión de firmware (texto) |
| GET | `/api/storageinfo` | A | Uso de SPIFFS + NVS |
| POST | `/api/restart` | A | Reiniciar el dispositivo |
| POST | `/api/factoryreset` | A | Reset de fábrica (borrar NVS + reinicio) |
| POST | `/api/wifireset` | A | Reset de credenciales WiFi (caer a AP) |
| POST | `/api/ota` | A | Subir firmware por HTTP (multipart) |
| GET | `/api/arduinoota` | A | Si ArduinoOTA está activado |
| POST | `/api/arduinoota` | A | Activar o desactivar ArduinoOTA |
| GET | `/fm/list` | A | Listar un directorio SPIFFS o SD |
| GET | `/fm/download` | A | Descargar un archivo |
| POST | `/fm/delete` | A | Borrar un archivo |
| POST | `/fm/deleteall` | A | Borrar todos los archivos de un directorio |
| POST | `/fm/upload` | A | Subir un archivo (multipart) |
| GET | `/api/sdcard/config` | A | Config de registro/exportación SD |
| POST | `/api/sdcard/config` | A | Guardar la config de registro/exportación SD |
| POST | `/api/sdcard/export/data` | A | Iniciar una exportación de datos PWR/BAT |
| POST | `/api/sdcard/export/history` | A | Iniciar una exportación de historial BMS |
| POST | `/api/sdcard/export/stop` | A | Detener la exportación en curso |
| GET | `/api/sdcard/export/status` | A | Progreso/estado de la exportación |
| POST | `/req` | A | Enviar un comando crudo de consola de la batería |
| GET | `/api/lastframe` | A | Última trama UART (texto) |
| GET | `/api/framedump` | A | Volcado de la última trama cruda (texto) |

## Endpoints de datos

### GET `/api/remote/data` — Pública

Instantánea pública y de solo lectura de los datos de la batería ya parseados, para los
clientes de monitorización remota. Sin estado: cada petición construye su propio documento
desde los búferes dobles actuales, por lo que varios clientes pueden sondearlo a la vez.
Responde `503` cuando el modo servidor está deshabilitado.

**Parámetros de consulta**

| Parámetro | Tipo | Obligatorio | Descripción |
| --- | --- | --- | --- |
| `module` | int (1..80) | no | Devuelve además las tensiones de celdas (`cells`) y el resumen de celdas de hoy (`stats`) de ese módulo. Sin él no se envía ninguna carga de celdas. |

**Respuesta — `200 application/json`** (ejemplo; `cells`/`stats` solo con `?module=N`)

```json
{
  "stack": {
    "soc": 97,
    "status": "Standby",
    "voltage_mV": 51800,
    "current_mA": -1250,
    "temperature": 25,
    "batteryCount": 2,
    "last_update": "10:15:32"
  },
  "modules": [
    {
      "index": 1,
      "soc": 97,
      "voltage_mV": 51800,
      "current_mA": -620,
      "temperature_mC": 25,
      "present": true,
      "cellMin_mV": 3312,
      "cellMax_mV": 3345,
      "cellDiff_mV": 33
    }
  ],
  "cells": [
    { "module": 1, "cells": [ { "v": 3312, "soc": 97 }, { "v": 3315, "soc": 97 } ] }
  ],
  "stats": {
    "module": 1,
    "lastMax_mV": 3345, "lastMaxCell": 7,
    "lastMin_mV": 3312, "lastMinCell": 3,
    "lastDelta_mV": 33,
    "todayValid": true,
    "todayMax_mV": 3350, "todayMaxCell": 7, "todayMaxMin": 642,
    "todayMin_mV": 3300, "todayMinCell": 3, "todayMinMin": 610,
    "todayDelta_mV": 50, "todayDeltaMin": 642
  },
  "events": 0
}
```

**Campos**

| Campo | Tipo | Descripción |
| --- | --- | --- |
| `stack.soc` | int | Estado de carga del stack (%) |
| `stack.status` | string | Texto de estado del stack (p. ej. `Standby`) |
| `stack.voltage_mV` | int | Tensión media del stack (mV) |
| `stack.current_mA` | int | Corriente total del stack (mA); negativa al cargar |
| `stack.temperature` | int | Temperatura del stack |
| `stack.batteryCount` | int | Número de módulos presentes |
| `stack.last_update` | string | Hora del último trama PWR (`HH:MM:SS`) |
| `modules[]` | array | Una entrada por módulo **presente** |
| `modules[].index` | int | Número de módulo (desde 1) |
| `modules[].soc` | int | Estado de carga del módulo (%) |
| `modules[].voltage_mV` | int | Tensión del módulo (mV) |
| `modules[].current_mA` | int | Corriente del módulo (mA) |
| `modules[].temperature_mC` | int | Temperatura del módulo (unidades del protocolo) |
| `modules[].present` | bool | Siempre `true` (los ausentes se omiten) |
| `modules[].cellMin_mV` / `cellMax_mV` / `cellDiff_mV` | int | Celda mín/máx y delta (mV), de PWR `Vlow`/`Vhigh`; `-1` si no hay dato |
| `cells[]` | array | Solo con `?module=N`; un único objeto: `module` (índice) y `cells[]` de `{v, soc}` — `v` = tensión de celda (mV), `soc` = SOC de celda (%) |
| `stats` | object | Solo con `?module=N`; resumen de celdas del módulo |
| `stats.lastMax_mV` / `lastMin_mV` / `lastDelta_mV` | int | Últimos extremos/delta de celdas conocidos (mV) |
| `stats.lastMaxCell` / `lastMinCell` | int | Números de celda de los extremos; `0` salvo que el sondeo BAT los alimente |
| `stats.todayValid` | bool | `true` cuando el almacén diario coincide con el día de calendario actual |
| `stats.todayMax_mV` / `todayMin_mV` / `todayDelta_mV` | int | Extremos de hoy (mV); `-1` si no es válido |
| `stats.todayMaxCell` / `todayMinCell` | int | Números de celda; `0` salvo que el sondeo BAT los alimente |
| `stats.todayMaxMin` / `todayMinMin` / `todayDeltaMin` | int | Hora de captura en minutos desde la medianoche; `-1` si se desconoce |
| `events` | int | Número actual de eventos del historial de salud |

**Errores:** `503` — modo servidor deshabilitado.

### GET `/api/dashboard` — Pública

Instantánea combinada detrás del Dashboard web: WiFi + estado remoto, MQTT, resumen de la
batería, resumen de salud, tarjeta SD e info de sistema. Se envía como JSON troceado.

**Respuesta — `200 application/json`**

```json
{
  "wifi": {
    "mode": "STA",
    "ssid": "home-wifi",
    "ip": "192.168.1.50",
    "rssi": -58,
    "remote": { "mode": "off", "connected": false, "serverIp": "" }
  },
  "mqtt": {
    "connected": true,
    "enabled": true,
    "server": "192.168.1.10",
    "port": 1883,
    "last_contact": "10:15:40"
  },
  "battery": {
    "modules": 2,
    "last_update": "10:15:32",
    "overview": {
      "soc": 97,
      "status": "Standby",
      "voltage_mV": 51800,
      "current_mA": -1250,
      "powerW": -64,
      "temperature": 25
    }
  },
  "health": {
    "status": "OK",
    "color": "green",
    "cellMin": 3312,
    "cellMax": 3345,
    "cellDiff": 33,
    "maxCellDiff": 33.0,
    "soh": 98.5,
    "events": 0
  },
  "sdCard": {
    "status": "ok",
    "freeSpacePercent": 82,
    "totalBytes": 31014653952,
    "usedBytes": 5602877440
  },
  "system": {
    "time": "2026-12-19 10:15:45",
    "uptime": "2h 13m 5s",
    "version": "0.98",
    "cpu": { "load0": 35, "load1": 4, "tasks": [] },
    "mem": {
      "heap_total": 293228,
      "heap_free": 141376,
      "heap_used": 151852,
      "heap_min_free": 98304,
      "heap_largest": 112640
    }
  }
}
```

**Campos**

| Campo | Tipo | Descripción |
| --- | --- | --- |
| `wifi.mode` | string | Siempre `STA` |
| `wifi.ssid` / `wifi.ip` / `wifi.rssi` | string / string / int | Red conectada, IP local, señal (dBm) |
| `wifi.remote.mode` | string | `server` / `client` / `off` |
| `wifi.remote.connected` | bool | Modo cliente y servidor alcanzable actualmente |
| `wifi.remote.serverIp` | string | IP del servidor configurada (modo cliente) |
| `mqtt.connected` / `mqtt.enabled` | bool | Conexión al broker / estado habilitado efectivo (el modo cliente fuerza `enabled=false`) |
| `mqtt.server` / `mqtt.port` / `mqtt.last_contact` | string / int / string | Dirección del broker y hora del último contacto/publicación |
| `battery.modules` | int | Número de módulos presentes |
| `battery.last_update` | string | Hora del último trama PWR |
| `battery.overview.soc` | int | SOC del stack (%) |
| `battery.overview.status` | string | Estado del stack; `Disconnected` sin datos |
| `battery.overview.voltage_mV` / `current_mA` | int | Tensión del stack (mV) / corriente total (mA) |
| `battery.overview.powerW` | int | Potencia calculada (W), segura en 64 bits; el signo sigue a la corriente |
| `battery.overview.temperature` | int | Temperatura del stack |
| `health.status` / `health.color` | string | Mensaje más fuerte (texto `OK`/aviso/error) y `green`/`yellow`/`red` |
| `health.cellMin` / `cellMax` / `cellDiff` / `maxCellDiff` | float | Extremos de celda del stack y máximo delta por módulo (mV) |
| `health.soh` | float \| null | SOH medio de los módulos (%); `null` si se desconoce |
| `health.events` | int | Número de eventos del historial de salud |
| `sdCard.status` | string | `ok` o `unavailable`; si es `unavailable` no se envían más campos SD |
| `sdCard.freeSpacePercent` / `totalBytes` / `usedBytes` | int | Uso de la SD (solo si `ok`) |
| `system.time` | string | Hora local `YYYY-MM-DD HH:MM:SS` |
| `system.uptime` | string | Texto de tiempo encendido |
| `system.version` | string | Versión de firmware |
| `system.cpu.load0` / `load1` | int \| string | Carga por núcleo (%), media de los últimos 5 s; `"n/a"` durante los primeros segundos tras arrancar |
| `system.cpu.tasks[]` | array | Siempre vacío; se mantiene para los clientes existentes |
| `system.mem.heap_*` | int | Totales del heap de 8 bits (bytes); `heap_used` = total−free |
| `system.mem.psram_*` | int | Presente solo si hay PSRAM (no en la CYD) |

### GET `/api/health` — Pública

Salud por módulo, extremos de celdas de hoy, eventos del historial de salud y los umbrales
de delta.

**Respuesta — `200 application/json`**

```json
{
  "modules": [
    {
      "index": 1,
      "status": "Normal",
      "tempMax": 25,
      "cellMin": 3312,
      "cellMax": 3345,
      "cellDiff": 33,
      "todayMin": 3.30,
      "todayMinCell": 3,
      "todayMinTime": "10:10",
      "todayMax": 3.35,
      "todayMaxCell": 7,
      "todayMaxTime": "10:12",
      "deltaToday": 0.05,
      "deltaTodayTime": "10:12"
    }
  ],
  "stack": { "cellMin": 3312, "cellMax": 3345, "cellDiff": 33 },
  "ok": [1, 2],
  "warn": [],
  "error": [],
  "events": [
    { "date": "2026-12-19 10:05:00", "module": 1, "event": "Warning: threshold reached" }
  ],
  "strongest": "OK",
  "color": "green",
  "config": { "cellDiffWarn": 100, "cellDiffError": 150 }
}
```

**Campos**

| Campo | Tipo | Descripción |
| --- | --- | --- |
| `modules[].index` | int | Número de módulo |
| `modules[].status` | string | Texto de estado web (p. ej. `Normal`) |
| `modules[].tempMax` | float | Temperatura máxima del módulo |
| `modules[].cellMin` / `cellMax` / `cellDiff` | float | Extremos/delta de celda (**mV**) |
| `modules[].todayMin` / `todayMax` / `deltaToday` | float | Extremos/delta de hoy (**V**); `-1` si se desconoce |
| `modules[].todayMinCell` / `todayMaxCell` | int | Números de celda; `0` salvo que el sondeo BAT los alimente |
| `modules[].todayMinTime` / `todayMaxTime` / `deltaTodayTime` | string | Hora de captura `HH:MM`; vacía salvo que el sondeo BAT las alimente |
| `stack.cellMin` / `cellMax` / `cellDiff` | float | Extremos/delta de celda del stack (mV) |
| `ok` / `warn` / `error` | array de int | Números de módulo agrupados por estado de salud |
| `events[]` | array | Eventos del historial de salud, del más reciente al más antiguo: `date`, `module`, `event` |
| `strongest` / `color` | string | Mensaje más fuerte y `green`/`yellow`/`red` |
| `config.cellDiffWarn` / `cellDiffError` | int | Umbrales de delta de celda (mV; por defecto 100 / 150) |

### POST `/api/health` — Basic Auth

Actualiza los umbrales de delta de celdas. Cuerpo: `{ "cellDiffWarn": <int mV>, "cellDiffError": <int mV> }`
(las claves omitidas conservan su valor actual). Respuesta `200 text/plain`: `Health config saved`.
Errores: `400` cuerpo ausente/inválido, `409` modo cliente.

### POST `/api/health/reset` — Basic Auth

Borra el historial de salud y re-deriva el estado de la instantánea actual.
Respuesta `200 text/plain`: `OK`. Error: `409` modo cliente.

### GET `/api/modules` — Pública

Instantánea PWR por módulo (mismo búfer doble que la pantalla MODULES del TFT).

**Respuesta — `200 application/json`**

```json
{
  "stack": {
    "soc": 97, "status": "Standby", "voltage_mV": 51800, "current_mA": -1250,
    "temperature": 25, "batteryCount": 2, "last_update": "10:15:32"
  },
  "modules": [
    { "index": 1, "soc": 97, "voltage_mV": 51800, "current_mA": -620,
      "temperature_mC": 25, "cellDiff": 33.0, "baseSt": "Standby" }
  ]
}
```

`stack` refleja `/api/remote/data`. `modules[].cellDiff` es un float (mV) o `-1`;
`modules[].baseSt` es el campo `Base.St`/`Base` del módulo (cadena vacía si falta).
Error: `409` modo cliente.

### GET `/api/statistics` — Pública

Instantánea STAT por módulo.

**Respuesta — `200 application/json`**

```json
{
  "enableStat": true,
  "modules": [
    { "index": 1, "device": "US3000C", "soh": 98.5, "cycles": 120, "capAh": 100,
      "ov": 0, "hv": 0, "lv": 0, "uv": 0, "lifeWarn": 0, "lifeAlarm": 0 }
  ]
}
```

`soh` = estado de salud (%), `cycles` = ciclos de carga, `capAh` = capacidad (Ah);
`ov`/`hv`/`lv`/`uv` = contadores de alarma de sobretensión / alta tensión / baja tensión /
bajatensión; `lifeWarn`/`lifeAlarm` = aviso/alarma de fin de vida. Error: `409` modo cliente.

### POST `/api/statistics/load` — Basic Auth

Encola `stat N` para cada módulo presente para refrescar la instantánea de inmediato.
Respuesta `200 text/plain`: `OK`. Errores: `400` sin módulos, `409` modo cliente.

### GET `/api/cells` — Pública

Tensiones de celdas y SOC por módulo (alimentados desde tramas BAT).

**Respuesta — `200 application/json`**

```json
{
  "enableBat": true,
  "intervalBat": 300000,
  "batLoading": false,
  "modules": [
    { "index": 1, "voltages": [3312, 3315, 3318], "socs": [97, 97, 97] }
  ]
}
```

`voltages` en mV, `socs` en %; los módulos sin datos BAT tienen arrays vacíos.
Error: `409` modo cliente.

### POST `/api/cells/load` — Pública

Encola un lote `bat N` para cada módulo presente (solo cuando `enableBat` es false — el
planificador gestiona el sondeo BAT en caso contrario). Respuesta `200 text/plain`: `OK`.
Errores: `400` sin módulos, `409` modo cliente / sondeo BAT gestionado por el planificador /
lote ya cargando.

### GET `/api/screen` — Basic Auth

Configuración de pantalla, estado en runtime y una vista de solo lectura de los valores que
renderiza el TFT (diagnóstico: muestra si los tramas locales o el sondeo remoto llegaron al
estado de visualización).

**Respuesta — `200 application/json`**

```json
{
  "config": {
    "enabled": true, "touch": true, "brightness": 80,
    "scheduled": false, "offHour": 0, "offMin": 0, "onHour": 0, "onMin": 0,
    "refreshSec": 10, "darkMode": true, "autoOff": true, "autoOffSec": 30
  },
  "state": { "screenOn": true, "wifiOk": true, "timeValid": true },
  "view": {
    "hasData": true, "fresh": true, "ageMs": 1234,
    "volt_mV": 51800, "curr_mA": -1250, "soc": 97, "powerW": -64,
    "status": "Standby", "modules": 2, "redraw": false
  }
}
```

| Campo | Tipo | Descripción |
| --- | --- | --- |
| `config.enabled` | bool | Interruptor maestro (valor almacenado, no la retroiluminación real) |
| `config.touch` | bool | Táctil activado |
| `config.brightness` | int | Retroiluminación 0–100 (%) |
| `config.scheduled` | bool | Programación horaria de encendido/apagado activada |
| `config.offHour`/`offMin`/`onHour`/`onMin` | int | Hora de apagado/encendido (0–23 / 0–59) |
| `config.refreshSec` | int | Periodo mínimo de redibujado de datos (s; 0 = cada actualización) |
| `config.darkMode` | bool | Tema oscuro |
| `config.autoOff` / `autoOffSec` | bool / int | Apagado automático y su retardo (1–9999 s) |
| `state.screenOn` | bool | Retroiluminación encendida actualmente |
| `state.wifiOk` | bool | Conectado o en modo AP (requerido para permitir apagar la pantalla) |
| `state.timeValid` | bool | Reloj del sistema válido (la programación lo necesita) |
| `view.hasData` / `view.fresh` / `view.ageMs` | bool / bool / int | Hay datos / son frescos / antigüedad en ms |
| `view.volt_mV` / `curr_mA` / `soc` / `powerW` | int | Valores del stack renderizados |
| `view.status` / `view.modules` / `view.redraw` | string / int / bool | Texto de estado renderizado, nº de módulos, redibujado pendiente |

### POST `/api/screen` — Basic Auth

Guarda la configuración de pantalla. Claves del cuerpo (las omitidas conservan su valor):
`enabled`, `touch`, `brightness` (0–100), `scheduled`, `offHour` (0–23), `offMin` (0–59),
`onHour` (0–23), `onMin` (0–59), `refreshSec` (0–255), `darkMode`, `autoOff`, `autoOffSec`
(1–9999).

Reglas: apagar la pantalla **requiere** WiFi disponible (`400` en caso contrario);
`scheduled` y `autoOff` son mutuamente excluyentes (gana la Programación — `autoOff` se
fuerza a false); la pantalla solo se cambia a la fuerza cuando `enabled` cambió de verdad.
Respuesta `200 text/plain`: `Screen config saved`. Errores: `400` cuerpo ausente / sin WiFi,
`409` JSON inválido.

### GET `/api/log` — Basic Auth

Devuelve el búfer del log del dispositivo como `text/plain` (instantánea).

### GET `/api/log/level` — Basic Auth

**Respuesta — `200 application/json`**: `{ "info": true, "warn": true, "error": true, "debug": false }`

### POST `/api/log/level` — Basic Auth

Cuerpo `{ "info": bool, "warn": bool, "error": bool, "debug": bool }` (las claves omitidas
conservan su valor; `debug` por defecto false). `debug` no se guarda: se apaga en cada
arranque. Respuesta `200 text/plain`: `Log level
updated`. Errores: `400` cuerpo ausente/inválido.

## Configuración de datos de batería

Los tres endpoints de configuración (`/api/pwr/base`, `/api/bat/cells`, `/api/stat/values`)
comparten la misma forma de respuesta: un bloque `config`, un bloque `mqtt`, los arrays
paralelos `headers`/`values` y un array `fields`. Cada **objeto de campo** tiene esta forma:

| Campo | Tipo | Descripción |
| --- | --- | --- |
| `name` | string | Nombre del campo del protocolo (p. ej. `Voltage`, `Vlow`) |
| `display` | string | Etiqueta mostrada en la UI web |
| `factor` | string | Factor de escala aplicado al valor crudo |
| `unit` | string | Etiqueta de unidad |
| `sendMQTT` | bool | Publicar este campo por MQTT |
| `sendPayload` | bool | Incluir este campo en la carga |
| `raw` / `value` | string | Valor crudo actual de la última trama |

Los caracteres `|`, CR y LF se eliminan de `display`, `factor` y `unit` al guardarlos.

Solo se devuelven en `fields` los campos almacenados en NVS. Los endpoints `POST .../set`
correspondientes aceptan el mismo array `fields` (más `config`/`mqtt`) y lo persisten.

### GET `/api/pwr/base` — Basic Auth

**Respuesta — `200 application/json`**

```json
{
  "config": { "intervalPwr": 60000, "useFahrenheit": false },
  "mqtt": { "topicStack": "Pylontech/Stack", "topicPwr": "Pylontech/Stack/pwr" },
  "headers": ["Voltage", "Current", "SOC"],
  "values": ["51800", "-1250", "97"],
  "fields": [
    { "name": "Voltage", "display": "Voltage", "factor": "1", "unit": "mV",
      "sendMQTT": true, "sendPayload": true, "raw": "51800", "value": "51800" }
  ]
}
```

`config.intervalPwr` en ms (por defecto 60000, mínimo 10000: uno menor recibe `400`); `config.useFahrenheit` envía por
MQTT todas las temperaturas en °F, también la máxima del conjunto. Error: `409` modo cliente.

### POST `/api/pwr/set` — Basic Auth

Cuerpo: `{ "config": { "intervalPwr": <int ms>, "useFahrenheit": <bool> },
"mqtt": { "topicStack": <string>, "topicPwr": <string> },
"fields": [ <objetos de campo con name/display/factor/unit/sendMQTT/sendPayload> ] }`.
Los nombres de campo nuevos se crean con valores por defecto. Respuesta `200 text/plain`:
`PWR settings saved`. Errores: `400` cuerpo ausente/inválido, `409` modo cliente.

### GET `/api/bat/cells` — Basic Auth

**Respuesta — `200 application/json`**

```json
{
  "config": { "intervalBat": 300000, "enableBat": true, "presentModules": 2, "minIntervalBatMs": 10000 },
  "mqtt": { "topicBat": "Pylontech/Stack/bat", "cellPrefix": "cell" },
  "headers": ["Cell1", "Cell2"],
  "values": ["3312", "3315"],
  "fields": [ { "name": "Cell1", "display": "Cell 1", "factor": "1", "unit": "mV",
                "sendMQTT": true, "sendPayload": true, "raw": "3312", "value": "3312" } ]
}
```

`config.intervalBat` en ms (por defecto 300000); `config.enableBat` interruptor maestro del
parseo BAT; `config.presentModules` = nº de módulos presentes; `config.minIntervalBatMs` =
mínimo recomendado (5000 ms × nº de módulos). Error: `409` modo cliente.

### POST `/api/bat/set` — Basic Auth

Cuerpo: `{ "config": { "intervalBat": <int ms>, "enableBat": <bool> },
"mqtt": { "topicBat": <string>, "cellPrefix": <string> }, "fields": [ ... ] }`.
Reglas: `intervalBat` debe ser ≥ 10000 ms (`400` en caso contrario); el parser BAT no puede
deshabilitarse mientras una exportación BAT está en curso (`409`). Respuesta `200
text/plain`: `BAT settings saved` (añade un aviso si el intervalo queda por debajo de
`minIntervalBatMs`). Errores: `400`, `409`.

### GET `/api/stat/values` — Basic Auth

**Respuesta — `200 application/json`**

```json
{
  "config": { "intervalStat": 1800000, "enableStat": true },
  "mqtt": { "topicStat": "Pylontech/Stack/stat" },
  "headers": ["SOH", "Cycles"],
  "values": ["98.5", "120"],
  "fields": [ { "name": "SOH", "display": "SOH", "factor": "1", "unit": "%",
                "sendMQTT": true, "sendPayload": true, "raw": "98.5", "value": "98.5" } ]
}
```

`config.intervalStat` en ms (por defecto 1800000, mínimo 60000: uno menor recibe `400`); `config.enableStat` interruptor maestro.
Error: `409` modo cliente.

### POST `/api/stat/set` — Basic Auth (formato de línea empaquetado)

**No es JSON puro.** El cuerpo es una pequeña cabecera JSON en la primera línea, y luego un
registro empaquetado por línea: `name|display|factor|unit|mqtt`. La cabecera JSON lleva
`config` y `mqtt`:

```
{"config":{"intervalStat":1800000,"enableStat":true},"mqtt":{"topicStat":"Pylontech/Stack/stat"}}
SOH|SOH|1|%|1
Cycles|Cycles|1||0
```

Una página obsoleta que envíe el antiguo cuerpo JSON de un solo objeto se rechaza (`400`).
`sendPayload` se conserva intencionadamente (la página Statistics no tiene control Send).
Respuesta `200 text/plain`: `STAT settings saved`. Cuando `enableStat` es true se encola una
trama `stat N` por módulo presente. Errores: `400` cuerpo ausente/inválido o formato
obsoleto, `409` modo cliente.

## Conectividad y ajustes del dispositivo

Todos los cuerpos `POST` siguientes son JSON (`application/json`); las claves omitidas
conservan su valor actual. Todos responden `text/plain` con un mensaje de confirmación salvo
indicación contraria.

### WiFi

- **GET `/api/wifi`** — Basic Auth. Respuesta `200 application/json`:
  `{ "connected": bool, "ssid": string, "rssi": int, "ip": string, "mac": string, "enabled": bool }`
- **POST `/api/wifi`** — Basic Auth. Cuerpo `{ "ssid": string, "pass": string }` → conecta.
  Respuesta `200 text/plain`: `Connecting…`. Error `400` (cuerpo ausente / SSID vacío).
- **POST `/api/wifi/enabled`** — Basic Auth. Cuerpo `{ "enabled": bool }` → activa/desactiva
  el radio (desactivar persiste el flag y luego detiene el radio). Respuesta `200
  application/json`: `{ "ok": true, "enabled": bool }`. Error `400` cuerpo ausente.
- **GET `/api/wifi/scan`** — Basic Auth. Respuesta `200 application/json`:
  `{ "nets": [ { "ssid": string, "rssi": int, "enc": int } ] }` (`enc` = código de tipo de
  cifrado WiFi).

### Punto de acceso

- **GET `/api/ap`** — Basic Auth. Respuesta `200 application/json`:
  `{ "ssid": string, "passwordEnabled": bool, "hasPassword": bool }`. La contraseña guardada
  nunca se devuelve.
- **POST `/api/ap`** — Basic Auth. Cuerpo `{ "passwordEnabled": bool, "password": string }`. La
  contraseña debe tener de 8 a 63 caracteres ASCII imprimibles; un valor vacío conserva la
  guardada. Si el AP está activo y cambia su seguridad, se reinicia y desconecta a sus
  clientes. Respuesta `200 text/plain`: `Access point saved`. Error `400` (contraseña no
  válida, campo de tipo incorrecto, o protección activada sin contraseña). Valor de fábrica: AP abierto.

### Red (IP estática / DHCP)

- **GET `/api/network`** — Basic Auth. Respuesta `200 application/json`:
  `{ "dhcp": bool, "ip": string, "mask": string, "gw": string, "dns": string }`
  (`dhcp` = true cuando no hay IP estática configurada).
- **POST `/api/network`** — Basic Auth. Cuerpo `{ "dhcp": bool, "ip": string, "mask": string,
  "gw": string, "dns": string }` → `200 text/plain`: `Network saved`. Con `dhcp` a false se
  comprueban las direcciones: máscara de /8 a /30, puerta de enlace en la misma red, y `dns`
  puede ir vacío (se usa la puerta de enlace). Se aplica en el siguiente arranque o conexión
  WiFi. Error `400`.

### Hora / NTP / zona horaria

- **GET `/api/time`** — Basic Auth. Respuesta `200 application/json`:
  `{ "manual_mode": bool, "manual_date": string, "manual_time": string,
     "use_gateway_ntp": bool, "manual_ntp": bool, "server": string, "server_in_use": string,
     "timezone": string }`. `server` es el servidor manual guardado; `server_in_use` es el que
  se consulta ahora, vacío antes de la primera sincronización y con hora manual.
- **POST `/api/time`** — Basic Auth. Cuerpo con las mismas claves salvo `server_in_use` (`manual_date` =
  `YYYY-MM-DD`, `manual_time` = `HH:MM`, `server` conserva el guardado si falta y es
  `pool.ntp.org` si está vacío, `timezone` p. ej. `Africa/Casablanca`). Aplica de inmediato la
  zona horaria y el servidor NTP, y el reloj manual cuando `manual_mode` está
  activo con fecha+hora completas. Respuesta `200 text/plain`: `Time saved`. Error `400`.

### MQTT

- **GET `/api/mqtt`** — Basic Auth. Respuesta `200 application/json`:
  `{ "enabled": bool, "server": string, "port": int, "user": string, "topic": string }`
  (`topic` = prefijo del topic). Error `409` modo cliente.
- **POST `/api/mqtt`** — Basic Auth. Cuerpo `{ "enabled": bool, "server": string, "port": int,
  "user": string, "pass": string, "topic": string }` (un `pass` vacío conserva el
  almacenado; `topic` por defecto `Pylontech`). Guarda y reconecta. Respuesta `200
  text/plain`: `MQTT saved`. Errores `400`, `409` modo cliente.

### Configuración de monitorización remota

- **GET `/api/remote`** — Basic Auth. Respuesta `200 application/json`:
  `{ "serverMode": bool, "clientMode": bool, "serverIp": string, "intervalSec": int }`
- **POST `/api/remote`** — Basic Auth. Cuerpo `{ "serverMode": bool, "clientMode": bool,
  "serverIp": string, "intervalSec": int }`. Reglas: `intervalSec` ≥ 10 (`400` en caso
  contrario); servidor y cliente son mutuamente excluyentes (`400`); el modo cliente requiere
  un `serverIp` IPv4 válido (`400`). Guarda y sincroniza MQTT al nuevo modo. Respuesta `200
  text/plain`: `Remote saved`. Errores `400`.

### Reinicio programado

- **GET `/api/autoreboot`** — Basic Auth. Respuesta `200 application/json`:
  `{ "enabled": bool, "time": "HH:MM", "days": int }`
- **POST `/api/autoreboot`** — Basic Auth. Cuerpo `{ "enabled": bool, "time": "HH:MM",
  "days": int }`. `time` debe ser `HH:MM` (00–23 / 00–59) y `days` 1–365 (`400` en caso
  contrario). Reinicia el ancla de reinicio. Respuesta `200 text/plain`: `Automatic restart
  saved`.

### Idioma de la UI

- **GET `/api/language`** — Pública. Respuesta `200 application/json`: `{ "language": "en" | "es" }`
- **POST `/api/language`** — Basic Auth. Cuerpo `{ "language": "en" | "es" }` (`400` si no
  es `en`/`es`). Respuesta `200 application/json`: `{ "ok": true, "language": "en" | "es" }`

### Contraseña

- **GET `/api/password`** — Basic Auth. Respuesta `200 application/json`:
  `{ "isDefault": bool }` (`true` mientras se use la contraseña de fábrica). La contraseña
  nunca se devuelve.
- **POST `/api/password`** — Basic Auth. Cuerpo `{ "password": string }`. Debe ser
  alfanumérica (A–Z a–z 0–9), de 8 a 20 caracteres (`400` en caso contrario); un valor vacío
  la deja sin cambio. Una contraseña más corta guardada por una versión anterior sigue
  funcionando. Respuesta `200 text/plain`: `Password saved` (o `Password unchanged`
  cuando está vacía).

## File manager (`/fm/*`)

Regla de volumen compartida por todos los endpoints `/fm/*`: una ruta que empieza por `/sd`
(o es igual a `/sd`) apunta a la **tarjeta SD**; cualquier otra ruta apunta a **SPIFFS**. Un
nombre de archivo suelto sin directorio se busca primero en SPIFFS y luego en SD. Las rutas
que contienen `..` se rechazan. Todos son **Basic Auth**; las operaciones sobre el volumen SD
responden `409` en modo cliente y `503` cuando la tarjeta SD no está lista.

### GET `/fm/list`

Parámetro de consulta `path` (directorio, por defecto `/`). Respuesta `200
application/json`: un array de `{ "name": string, "size": int, "type": "file" | "dir",
"link"?: string }` (`link` solo en directorios). Devuelve `[]` cuando se pide una ruta SD
pero la tarjeta no está lista.

### GET `/fm/download`

Parámetros de consulta `file` (obligatorio) y `path` opcional (directorio contenedor).
Transmite el archivo como adjunto (`Content-Disposition: attachment`), con el tipo de
contenido inferido de la extensión, en trozos de 512 bytes. Errores: `400` ruta
ausente/inválida, `404` no encontrado.

### POST `/fm/delete`

Parámetros de consulta `file` (obligatorio) y `path` opcional. Borra un archivo. Respuesta
`200 text/plain`: `OK`. Errores: `400`, `404`.

### POST `/fm/deleteall`

Parámetro de consulta `path` (directorio, por defecto `/`). Borra los archivos **directamente
dentro** de ese directorio (no recursivo; los subdirectorios se omiten). Respuesta `200
application/json`: `{ "deleted": int, "failed": int }`. Errores: `400` ruta inválida/vacía o
traversal, `404` directorio no encontrado.

### POST `/fm/upload`

Subida multipart. Campos de formulario: `file` (el archivo, su nombre es la ruta de destino)
y `path` opcional (directorio de destino; con `path=/sd...` el archivo queda en la tarjeta,
en caso contrario en la raíz de SPIFFS). Respuesta `200 text/plain`: `OK`. Errores: `401` no
autorizado, `400` ruta inválida, `409` SD en modo cliente, `503` SD no disponible, `500`
fallo de escritura.

## Registro y exportación SD (`/api/sdcard/*`)

Todos **Basic Auth**; todos responden `409` en modo cliente.

### GET `/api/sdcard/config`

**Respuesta — `200 application/json`**

```json
{
  "enabled": true, "selectPwr": true, "selectBat": false,
  "recordsPerFile": 1000, "exportTimeoutMs": 600000, "sdReady": true,
  "queryIntervalPwr": 60, "queryIntervalBat": 300, "enableBat": true
}
```

`selectPwr`/`selectBat` = qué exportar (persistido como `logPwr`/`logBat`);
`recordsPerFile` (100–100000); `exportTimeoutMs` (60000–3600000, solo historial BMS);
`queryIntervalPwr`/`queryIntervalBat` en **segundos** (de la config de Battery/Cells);
`enableBat` = estado del parser BAT. `enabled` se conserva solo por compatibilidad.

### POST `/api/sdcard/config`

Cuerpo (las claves omitidas conservan su valor): `enabled`, `logPwr`/`selectPwr`,
`logBat`/`selectBat` (se aceptan alias), `recordsPerFile` (limitado 100–100000),
`exportTimeoutMs` (limitado 60000–3600000). Respuesta `200 application/json`: la config
**actualizada** (misma forma que el GET). Errores: `400` cuerpo ausente/inválido.

### POST `/api/sdcard/export/data`

Inicia una exportación de datos de batería (PWR y/o BAT en una sola sesión). Cuerpo
(opcional): `{ "timeFrom": uint, "timeTo": uint, "pwr" | "selectPwr": bool, "bat" | "selectBat": bool,
"modules": [int], "recordsPerFile": uint }`. La selección, la ventana From/To opcional
(segundos Unix; `0`/omitido = sin límite) y la rotación de registros se persisten.
Validación: debe seleccionarse al menos uno de PWR/BAT; BAT requiere `enableBat`; una
ventana From/To necesita un reloj válido y un `timeTo` en el futuro. Respuesta `200
text/plain`: `Data export started (<kinds>)`. Errores: `400` (no lista / sin selección / BAT
deshabilitado / ventana inválida / sin reloj / fin en el pasado), `409` exportación ya en
curso, `500` fallo al iniciar.

### POST `/api/sdcard/export/history`

Inicia una exportación de historial BMS de un módulo. Cuerpo (opcional): `{ "module": int,
"exportTimeoutMs": uint }` (el timeout se limita 60000–3600000 y se persiste). `module` debe
ser > 0. Respuesta `200 text/plain`: `History export started`. Errores: `400` módulo
requerido, `409` ya exportando, `500` fallo al iniciar.

### POST `/api/sdcard/export/stop`

Detiene la exportación en curso. Respuesta `200 text/plain`: `Export stopped`.

### GET `/api/sdcard/export/status`

**Respuesta — `200 application/json`**

```json
{
  "state": "running", "kind": "data", "kinds": ["pwr", "bat"], "module": 0,
  "filesCreated": 3, "currentFile": "/exports/data_0003.csv", "recordsInCurrentFile": 420,
  "progressPercent": 42, "error": "", "sdReady": true, "freeSpacePercent": 80,
  "buttonText": "Stop export", "optionsLocked": true, "exportKind": 0,
  "scheduledFrom": 0, "scheduledTo": 0,
  "queryIntervalInfo": "Note: PWR/BAT exports use the query interval ...",
  "batParserRequired": false, "selectPwr": true, "selectBat": false
}
```

| Campo | Tipo | Descripción |
| --- | --- | --- |
| `state` | string | `idle` / `scheduled` / `running` / `stopped` / `completed` / `error` / `timeout` |
| `kind` | string | `data` / `history` / `none` |
| `kinds` | array | Tipos cubiertos por la sesión (p. ej. `["pwr","bat"]`) |
| `module` | int | Módulo para una exportación de historial (0 = n/a) |
| `filesCreated` / `currentFile` / `recordsInCurrentFile` | int / string / int | Contadores de progreso |
| `progressPercent` | int | Porcentaje del archivo actual |
| `error` | string | Texto del último error (vacío si no hay) |
| `sdReady` / `freeSpacePercent` | bool / int | Estado de la tarjeta |
| `buttonText` / `optionsLocked` / `exportKind` | string / bool / int | Pistas de UI |
| `scheduledFrom` / `scheduledTo` | uint | Límites de la ventana (0 = sin límite) |
| `queryIntervalInfo` / `batParserRequired` / `selectPwr` / `selectBat` | string / bool | Notas de UI y selección actual |

## Consola y diagnóstico

- **POST `/req`** — Basic Auth. Parámetro de consulta `code` = un comando crudo de consola de
  la batería (p. ej. `pwr`, `bat 1`, `stat 2`). Lo encola en el planificador. Respuesta `200
  text/plain`: `OK`. Errores: `400` comando vacío, `409` modo cliente (sin batería local).
- **GET `/api/lastframe`** — Basic Auth. Nunca espera. Sin parámetros, la última respuesta
  de la batería como `text/plain`, sea del comando que sea. Con `cmd` = el comando enviado a
  `POST /req`: `200` y su respuesta una sola vez, o `204` mientras no ha llegado. Solo se
  guarda la petición más reciente. Error `409` modo cliente.
- **GET `/api/framedump`** — Basic Auth. Devuelve el volcado de la última trama cruda como
  `text/plain`. Error `409` modo cliente.

## Servicio y control

- **GET `/api/version`** — Basic Auth. Respuesta `200 text/plain`: la versión de firmware
  (p. ej. `0.98`).
- **GET `/api/storageinfo`** — Basic Auth. Respuesta `200 application/json`:
  `{ "spiffs_total": int, "spiffs_used": int, "spiffs_free": int,
     "nvs_total": int, "nvs_used": int, "nvs_free": int }` (bytes / entradas NVS).
- **POST `/api/restart`** — Basic Auth. Reinicia el dispositivo. Respuesta `200 text/plain`:
  `Restarting` (el reinicio sigue ~200 ms después).
- **POST `/api/factoryreset`** — Basic Auth. Borra la NVS y reinicia (reset de fábrica).
  Respuesta `200 text/plain`: `Factory reset`.
- **POST `/api/wifireset`** — Basic Auth. Borra las credenciales WiFi y cae a modo AP-only.
  Respuesta `200 text/plain`: `WiFi reset`.
- **POST `/api/ota`** — Basic Auth. Subida de firmware (multipart, campo `file`). El nombre
  del archivo debe terminar en `.bin` **y** contener `Pylontech`; la imagen debe medir
  como mínimo 100 KB y caber en la partición (1.769.472 bytes). Flashea la ranura OTA
  inactiva y reinicia solo si termina bien. Respuesta `200 text/plain`: `OK` (o `500`
  `OTA error`). Errores: `400` nombre/tamaño inválido o falta el archivo, `401` no autorizado, `500` error de flasheo; el dispositivo sigue con el firmware actual.
- **GET `/api/arduinoota`** — Basic Auth. Respuesta `200 application/json`:
  `{ "enabled": bool }`.
- **POST `/api/arduinoota`** — Basic Auth. Cuerpo `{ "enabled": bool }` (`400` en caso
  contrario). Activa o desactiva ArduinoOTA (puerto de red del IDE de Arduino, `3232`) sin
  reiniciar. Desactivado de forma predeterminada; pide la contraseña de configuración.
  Respuesta: igual que `GET`.

> **Seguridad OTA:** flashea solo una imagen producida por una compilación reciente de este
> firmware. Flashear un `.bin` obsoleto o ajeno puede inutilizar (brick) el dispositivo o
> degradarlo.
