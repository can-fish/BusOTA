#include "boot_log.h"

#include "usart.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#define BOOT_LOG_LINE_MAX 128U

static void line_putc(char *line, uint32_t *len, char c)
{
  if (*len < BOOT_LOG_LINE_MAX) {
    line[(*len)++] = c;
  }
}

static void line_puts(char *line, uint32_t *len, const char *s)
{
  if (s == NULL) {
    s = "(null)";
  }
  while (*s != '\0') {
    line_putc(line, len, *s++);
  }
}

static void line_put_dec(char *line, uint32_t *len, uint32_t value,
                         uint32_t width, uint8_t zero_pad)
{
  char digits[10];
  uint32_t count = 0U;
  uint32_t total;

  do {
    digits[count++] = (char)('0' + (value % 10U));
    value /= 10U;
  } while (value != 0U);

  total = (width > count) ? width : count;
  while (total > count) {
    line_putc(line, len, zero_pad ? '0' : ' ');
    total--;
  }
  while (count != 0U) {
    line_putc(line, len, digits[--count]);
  }
}

static void line_put_hex(char *line, uint32_t *len, uint32_t value,
                         uint32_t width, uint8_t zero_pad, uint8_t upper)
{
  const char *lut = upper ? "0123456789ABCDEF" : "0123456789abcdef";
  char digits[8];
  uint32_t count = 0U;
  uint32_t total;
  uint32_t i;

  do {
    digits[count++] = lut[value & 0x0FU];
    value >>= 4U;
  } while (value != 0U);

  total = (width > count) ? width : count;
  for (i = count; i < total; i++) {
    line_putc(line, len, zero_pad ? '0' : ' ');
  }
  while (count != 0U) {
    line_putc(line, len, digits[--count]);
  }
}

void boot_log_printf(const char *fmt, ...)
{
  char line[BOOT_LOG_LINE_MAX];
  uint32_t len = 0U;
  va_list ap;

  if (fmt == NULL) {
    return;
  }

  va_start(ap, fmt);
  while (*fmt != '\0') {
    uint8_t zero_pad = 0U;
    uint8_t is_long = 0U;
    uint32_t width = 0U;
    char spec;

    if (*fmt != '%') {
      line_putc(line, &len, *fmt++);
      continue;
    }
    fmt++;
    if (*fmt == '\0') {
      break;
    }
    if (*fmt == '%') {
      line_putc(line, &len, '%');
      fmt++;
      continue;
    }
    if (*fmt == '0') {
      zero_pad = 1U;
      fmt++;
    }
    while (*fmt >= '0' && *fmt <= '9') {
      width = width * 10U + (uint32_t)(*fmt - '0');
      fmt++;
    }
    if (*fmt == 'l') {
      is_long = 1U;
      fmt++;
    }
    spec = *fmt;
    if (spec == '\0') {
      break;
    }
    fmt++;

    if (spec == 's') {
      line_puts(line, &len, va_arg(ap, const char *));
    } else if (spec == 'u') {
      uint32_t value = is_long
                           ? (uint32_t)va_arg(ap, unsigned long)
                           : (uint32_t)va_arg(ap, unsigned int);
      line_put_dec(line, &len, value, width, zero_pad);
    } else if (spec == 'x' || spec == 'X') {
      uint32_t value = is_long
                           ? (uint32_t)va_arg(ap, unsigned long)
                           : (uint32_t)va_arg(ap, unsigned int);
      line_put_hex(line, &len, value, width, zero_pad, spec == 'X');
    } else {
      line_putc(line, &len, '%');
      line_putc(line, &len, spec);
    }
  }
  va_end(ap);

  if (len != 0U) {
    (void)HAL_UART_Transmit(&huart1, (uint8_t *)line, (uint16_t)len, 100U);
  }
}
