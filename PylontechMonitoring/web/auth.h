#pragma once
#include "api_core.h"
#include "../config.h"

#define BASIC_AUTH_USER   "admin"
#define BASIC_AUTH_REALM  "Pylontech"

extern AppConfig config;

// The browser adds the stored password to every request, even to those started
// by another web site, and marks the ones that are not GET with their origin.
// GET handlers must therefore never change anything.
inline bool isForeignRequest() {
    if (server.method() == HTTP_GET) return false;

    String origin = server.header("Origin");
    if (origin.length() == 0) return false;   // not a browser: curl, scripts

    int host = origin.indexOf("://");
    return host < 0 || !origin.substring(host + 3).equalsIgnoreCase(server.hostHeader());
}

inline bool authOk() {
    return !isForeignRequest() && server.authenticate(BASIC_AUTH_USER, config.configPassword.c_str());
}

inline void authFail() {
    if (isForeignRequest()) return apiError(403, "Request from another site rejected");
    server.requestAuthentication(BASIC_AUTH, BASIC_AUTH_REALM);
}

template<typename FN>
inline void apiGetAuth(const char *path, FN fn) {
    server.on(path, HTTP_GET, [fn]() {
        if (!authOk()) return authFail();
        fn();
    });
}

template<typename FN>
inline void apiPostAuth(const char *path, FN fn) {
    server.on(path, HTTP_POST, [fn]() {
        if (!authOk()) return authFail();
        fn();
    });
}