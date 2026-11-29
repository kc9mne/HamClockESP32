#pragma once
#include <stdbool.h>
#include <stddef.h>

// HTTPS GET into a NUL-terminated PSRAM buffer (max 4 MB), verified against the built-in
// certificate bundle. On success the caller frees *body with heap_caps_free().
bool http_get(const char *url, char **body, size_t *len);
