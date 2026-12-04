# Change Log
All notable changes to this project will be documented in this file.

## 2026-11-29
- 0.96
- Touch: detection now runs in its own FreeRTOS task (Core 1, 25 ms). A stalled web client or a blocking WiFi call on Core 0 can no longer swallow taps, so the touchscreen keeps working when the home WiFi is down
- Touch: one tap on an auto power-off'd screen wakes it and keeps the current view (the tap itself does not navigate, the user cannot see the screen); later taps dispatch normally
- Screen: the auto power-off now stays off — the backlight was being switched back on 1 ms after the timer fired, so the panel never went dark on its own

## 2026-10-11
- 0.95
Initial version

