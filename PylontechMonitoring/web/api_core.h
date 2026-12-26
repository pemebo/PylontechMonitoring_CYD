#pragma once
#include <WebServer.h>

extern WebServer server;

// The web server library also runs upload callbacks for requests that are not
// multipart. server.upload() is then a null reference and reading it resets
// the device, so every upload callback must check this first.
inline bool isMultipartRequest() {
    return server.header("Content-Type").startsWith("multipart/");
}

inline void apiText(const String &txt) {
    server.send(200, "text/plain", txt);
}

inline void apiJson(const String &json) {
    server.send(200, "application/json", json);
}

inline void apiError(int code, const String &msg) {
    server.send(code, "text/plain", msg);
}

template<typename FN>
inline void apiGet(const char *path, FN fn) {
    server.on(path, HTTP_GET, fn);
}

template<typename FN>
inline void apiPost(const char *path, FN fn) {
    server.on(path, HTTP_POST, fn);
}
