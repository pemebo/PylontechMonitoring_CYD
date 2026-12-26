#pragma once
#include <Arduino.h>
#include <mutex>

// Battery UART pins (CYD, CN1 connector): TX=GPIO27, RX=GPIO22
// Loopback-validated 2026-09-20 (GPIO22<->GPIO27 echoes 36/36 bytes at 115200,
// both directions). Replaces the old P3 wiring TX=22/RX=35.
#define BAT_RX_PIN 22
#define BAT_TX_PIN 27

class PyUart {
public:
    void begin(int rx, int tx);

    // Blocking command → fills lastRawFrame.
    // Thin exception boundary around sendCommandImpl().
    bool sendCommand(const char* cmd);

    bool isFrameValid() const { return frameValid; }

    // Web console: keep the next response to `cmd` apart, because the automatic
    // queries replace lastRawFrame. One request at a time, the newest wins.
    void expectResponse(const String& cmd);
    // True once that response has arrived; hands it over and forgets it.
    bool takeResponse(const String& cmd, String& response);

    // Status
    bool isReady() const { return commReady; }
    bool isBusy() const { return busy; }
    // True once begin() has finished for the first time. isReady() already
    // turns true for a moment between its two wake-ups.
    bool hasStarted() const { return started; }
    String getLastCommand() const { return lastCommand; }

    // Clears the in-flight UART state after an allocation failure so Task 1 can
    // never stall on a latched `busy` flag.
    void abortFrame();

    // Last frame for web UI (the Frame Dump API). Kept as a single buffer: a
    // per-type copy per frame cost a ~2 KB allocation each and was never read.
    String getLastRawFrame() const;

private:
    void openPort(int baud);
    void switchBaud(int newRate);
    void wakeUpConsole();
    int  readFromSerial();
    int  readDatalistStream();
    bool sendCommandAndReadSerialResponse(const char* cmd);

    // Unguarded body of sendCommand(). Wrapped by sendCommand().
    bool sendCommandImpl(const char* cmd);

    bool commReady = false;
    volatile bool started = false;   // written by Task 1, read by Task 2
    bool busy = false;
    bool frameValid = false;
    volatile bool bytesLost = false;   // set by the UART event task

    int rxPin = -1;
    int txPin = -1;

    String lastCommand;

    // Written by Task 1 only, which may read it without the lock (the parsers
    // do). Task 1 locks to write it; every other task locks to read it.
    mutable std::mutex frameMutex;
    String lastRawFrame;
    void setLastRawFrame(String frame);

    // Web console request, also guarded by frameMutex
    String expectedCommand;
    String expectedResponse;
    bool responseArrived = false;
};
