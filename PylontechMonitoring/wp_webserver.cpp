#include "wp_webserver.h"
#include "wp_routes.h"


WebServer server(80);

void WebServerModule_begin() {
    registerRoutes();

    // Needed by isMultipartRequest() and isForeignRequest(): the library only
    // keeps the listed headers.
    static const char* headers[] = { "Content-Type", "Origin" };
    server.collectHeaders(headers, 2);

    server.begin();
}

void WebServerModule_handle() {
    server.handleClient();
}