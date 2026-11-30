#pragma once
#include <stdbool.h>
#include <stddef.h>

// HTTPS GET into a NUL-terminated PSRAM buffer (max 4 MB), verified against the built-in
// certificate bundle. On success the caller frees *body with heap_caps_free().
bool http_get(const char *url, char **body, size_t *len);
// The same, also giving the HTTP status (0 if there was no response at all).
bool http_get_status(const char *url, char **body, size_t *len, int *status);
