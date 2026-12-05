// REST API (JSON) and web UI
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "cJSON.h"
#include "esp_http_server.h"

// Registers all API routes and GET / with auth; called by web_start()
void api_register(void);

// api_send_json frees j; status NULL is 200
esp_err_t api_send_json(httpd_req_t *req, cJSON *j, const char *status);
esp_err_t api_send_error(httpd_req_t *req, const char *status, const char *msg);
// NULL for an empty, oversized or malformed body
cJSON *api_recv_json(httpd_req_t *req);
// Embedded gzip-compressed HTML
esp_err_t api_send_page(httpd_req_t *req, const char *gz, size_t len);
