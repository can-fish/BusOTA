#include "log.h"
#include <stdarg.h>
#include <stdio.h>
static void (*sink_fn)(const uint8_t *, uint16_t);
void log_init(void (*sink)(const uint8_t *, uint16_t)) { sink_fn=sink; }
void log_printf(const char *fmt, ...) {
    static char line[160]; va_list ap; int n;
    if (sink_fn == 0) {
        return;
    }
    va_start(ap, fmt);
    n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n < 0) {
        return;
    }
    if (n >= (int)sizeof(line)) {
        n = (int)sizeof(line) - 1;
    }
    sink_fn((const uint8_t *)line, (uint16_t)n);
}
