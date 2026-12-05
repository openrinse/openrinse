// HTTP server on port 80
#pragma once

#include <stdbool.h>

#include "esp_http_server.h"

#define WEB_ROUTES_MAX		48

typedef esp_err_t (*web_handler_t)(httpd_req_t *req);

void web_start(void);
// Reads exactly len bytes of the body; retries socket timeouts
bool web_recv(httpd_req_t *req, char *buf, int len);
#define WEB_AUTH		0x01	// needs the web password once one is set
#define WEB_JSON		0x02	// body must be application/json, else 415

// uri may end in '*' (wildcard match); flags: WEB_*
void web_register(const char *uri, httpd_method_t method, web_handler_t handler, unsigned flags);
// True if no password is set or the request carries valid Basic auth; for handlers registered without auth
bool web_authorised(httpd_req_t *req);
// For error handlers (captive portal 404 redirect)
httpd_handle_t web_server(void);
