#include "json.h"

#include <stdarg.h>
#include <stdio.h>

void json_put(json_t *json, const char *format, ...)
{
    if (json->overflow) {
        return;
    }
    va_list args;
    va_start(args, format);
    int n = vsnprintf(json->buffer + json->length, json->size - json->length, format, args);
    va_end(args);
    if (n < 0 || (size_t)n >= json->size - json->length) {
        json->overflow = true;
    } else {
        json->length += (size_t)n;
    }
}

void json_put_string(json_t *json, const char *text)
{
    json_put(json, "\"");
    for (const char *c = text; *c; c++) {
        if (*c == '"' || *c == '\\') {
            json_put(json, "\\%c", *c);
        } else if ((unsigned char)*c < 0x20) {
            json_put(json, "\\u%04x", *c);
        } else {
            json_put(json, "%c", *c);
        }
    }
    json_put(json, "\"");
}
