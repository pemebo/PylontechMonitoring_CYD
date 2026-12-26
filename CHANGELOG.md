# Change Log
All notable changes to this project will be documented in this file.

## 2026-12-26
- 0.99
- Fix: in Home Assistant, the cell fields with spaces or dots in the name (Base State, Volt. State, Curr. State, Temp. State) had no value, because their template was not valid
- Fix: `null` is no longer sent over MQTT for modules, cells and statistics without marked fields
- Fix: the Home Assistant discovery uses `default_entity_id`; current versions no longer have `obj_id`. The sensors that already exist keep their unique id

## 2026-12-25
- 0.98
- Security: optional WPA2 password for the device access point (Settings → "Access point (AP)", `GET/POST /api/ap`). The AP stays open by default so the first setup needs no password
- Security: Settings warns while the factory web password is in use. New web passwords need 8 to 20 characters; a shorter stored one keeps working
- Security: ArduinoOTA (the "network port" of the Arduino IDE) accepted firmware without a password. It is now off by default, can be switched on in the Update page (`GET/POST /api/arduinoota`) and asks for the config password
- Security: WiFi network names, file names and battery data are shown as plain text. A nearby network with HTML in its name could run code in the browser during a scan
- Fix: "Connect" works for networks with an apostrophe in the name; a quote in a file name no longer empties the file manager; its folder links work inside `/sd`
- Fix: a rejected or failed firmware upload no longer restarts the device, and the Update page shows the reason
- Security: a request without a password to the upload addresses (`/api/ota`, `/fm/upload`) that was not a file upload could restart the device
- Security: the device log (`GET /api/log`, `GET /api/log/level`) and the statistics refresh (`POST /api/statistics/load`) now ask for the password. Battery data stays public
- Security: changes requested by another web site open in the browser are rejected (`403`)
- **Breaking:** `/req`, `/fm/delete`, `/fm/deleteall` and `/api/health/reset` are now `POST` instead of `GET`, with the same parameters. Update any script that uses them
- Fix: with a battery hub, the display and web no longer pause 1 s on every pass, and the Home Assistant discovery is sent once and kept by the broker instead of being repeated all the time
- Fix: every device has its own name. It is now `pylontech-` and the last four digits of the MAC address; before, it used the digits of the manufacturer, which are the same in many devices. **The network name (`.local`) and the access point name change** after updating
- Fix: a battery reading that arrives with lost bytes is dropped, and the previous data stays until the next query. It could show modules as missing and store false health events
- Fix: the health data and the last battery frame could be read while they were being rewritten, which could show a wrong state or restart the device
- Fix: the clock of the STATUS screen was one hour ahead on the Sundays of March and all of April in European time zones
- Fix: wrong time in Dublin, Casablanca, Cairo, Tehran, Mexico City, Fiji and Vancouver (`data/timezone.json`)
- Fix: with "Send Temperature in Fahrenheit", Home Assistant got the values labeled as °C and without decimals. All MQTT temperatures are now sent and labeled in °F, **including the stack maximum**, which used to stay in °C
- Fix: the CPU load of each core is now measured (STATUS screen and dashboard); it always showed 0 % or a dash. Compiling needs ESP32 core 3.3.11 or another one with run time stats
- Fix: the manual NTP server is no longer lost when the gateway is used or when another time setting is saved. The page shows the saved server and the one in use, and changes apply on save. `GET /api/time`: `server` is now always the saved one; the new `server_in_use` is the one asked
- Fix: with manual time, NTP kept running and could overwrite it
- Fix: a power cut or a full storage while saving no longer loses the field lists or the health history, and they are only written when they change. Existing data is kept, and older firmware can still read it
- Fix: the console page waits for the response to its own command instead of showing `TIMEOUT` or the response to an automatic query, and the device no longer stops for up to 2 s meanwhile. **`GET /api/lastframe` now answers at once**; with `cmd` it returns the response to that console command, or `204` if it has not arrived
- Fix: the PWR and STAT query intervals have a minimum, 10 and 60 seconds; a very short one could fill the queue and the memory. **A shorter stored interval is raised to the minimum at start**
- Fix: the fixed IP address of the Settings page is now used; it was stored and ignored. The addresses are checked on save and apply on the next start or WiFi connection. **An address stored earlier starts to be used with this version**: check it before updating. If the device cannot be reached, a short press of the BOOT button opens its access point for 5 minutes
- Fix: that temporary access point could stay open for as little as a minute and a half
- Fix: the cell capacity (Ah) is no longer announced to Home Assistant as "energy", a class that does not accept that unit
- The settings are no longer written to flash on every start when the internet time arrives; the factory settings of a new device are stored on its first start
- Fix: the Fahrenheit option is kept after a restart
- Fix: with the MQTT broker switched off, the display and the web stopped for up to 3 seconds almost without a pause. An attempt now waits 1 second at most, and the next one comes after 10, 30 and then every 60 seconds. A broker that accepts the connection but does not answer in 3 seconds is given up
- Fix: new MQTT settings are used at once; an open connection stayed on the old broker, and a new one did not get the Home Assistant discovery until a restart
- The display, WiFi and web start without waiting for the battery, which could take 14 to 32 seconds. Until it is ready they show no battery data, and a command of the web console waits: the page can say "no response" and the command still runs later
- The display reads the battery data without copying it first, which needed about 1 KB of memory per module for every frame
- The time zone file is read one zone at a time, and only when the zone changes. It needed more than 10 KB of memory at every time sync, and without them the device silently used UTC; now it keeps the last zone and logs an error. A replaced `timezone.json` applies after a restart
- A field name with `|` sent through the API no longer damages that field after a restart
- Removed code that nothing used, among it a message queue that took about 2.3 KB of memory
- Removed four vendored libraries that nothing used: ESP8266TimerInterrupt, NTPClient, Time and Misc
- The code uses the current ArduinoJson 7 API, without deprecated calls
- Install the files of `data/` together with this firmware: the old console, delete and health reset buttons do nothing with it, and the old log page keeps asking for the password

## 2026-12-19
- 0.97
- Remote monitoring: a battery-connected device (server mode) serves a parsed battery snapshot over a public read-only JSON endpoint (`GET /api/remote/data`, optional `?module=N` for cell data); a battery-less device (client mode) polls it and renders the data on its TFT. Configured in Settings → "Remote monitoring"; server and client modes are mutually exclusive
- Remote monitoring: client mode hides and disables the battery-dependent functionality (MQTT, modules/health, data export, SD card, console, frame dump); the server keeps all existing features

## 2026-11-29
- 0.96
- Touch: detection now runs in its own FreeRTOS task (Core 1, 25 ms). A stalled web client or a blocking WiFi call on Core 0 can no longer swallow taps, so the touchscreen keeps working when the home WiFi is down
- Touch: one tap on an auto power-off'd screen wakes it and keeps the current view (the tap itself does not navigate, the user cannot see the screen); later taps dispatch normally
- Screen: the auto power-off now stays off — the backlight was being switched back on 1 ms after the timer fired, so the panel never went dark on its own

## 2026-10-11
- 0.95
Initial version

