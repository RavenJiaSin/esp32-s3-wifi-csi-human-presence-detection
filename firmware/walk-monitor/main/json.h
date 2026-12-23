#pragma once

#include <stdbool.h>
#include <stddef.h>

/* Appends to a fixed buffer; overflow is set, and nothing more written, once it is full. */
typedef struct {
    char *buffer;
    size_t size;
    size_t length;
    bool overflow;
} json_t;

void json_put(json_t *json, const char *format, ...) __attribute__((format(printf, 2, 3)));
void json_put_string(json_t *json, const char *text);
