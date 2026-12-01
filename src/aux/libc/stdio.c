/* Guest stdio: FILE management, I/O operations, and the printf family. */

/* ---- Guest libc: full FILE I/O and printf ---- */
#include "include/helper.h"
#include "include/format.h"
#include <errno.h>
#include <limits.h>
#ifdef WASTE_SHARED_MEMORY_V1
#include <pthread.h>
#endif

/* Stream state/locking lives in stdio-streams.c. Formatters own temporary
 * buffers and acquire the same recursive stream lock for a complete call. */
typedef struct WasteFile FILE;
extern FILE *waste_stdout(void);
extern FILE *waste_stderr(void);
extern size_t fwrite(const void *, size_t, size_t, FILE *);
extern i32 fputs(const char *, FILE *);
extern i32 fputc(i32, FILE *);
extern int __waste_file_enter(FILE *);
extern void __waste_file_leave(FILE *);
#define standard_output waste_stdout()
#define standard_error waste_stderr()
#define EOF_VALUE (-1)

typedef struct FormatOutput { char *destination; u32 capacity; u32 count; i32 error; } FormatOutput;

static void format_byte(FormatOutput *output, char value) {
  if (output->error) return;
  if (output->count == INT_MAX) { output->error = EOVERFLOW; return; }
  if (output->destination && output->capacity && output->count + 1 < output->capacity)
    output->destination[output->count] = value;
  output->count++;
}

static void format_text(FormatOutput *output, const char *text, i32 precision) {
  if (!text) {
    format_byte(output, '('); format_byte(output, 'n'); format_byte(output, 'u');
    format_byte(output, 'l'); format_byte(output, 'l'); format_byte(output, ')');
    return;
  }
  u32 at = 0;
  while (!output->error && text[at] && (precision < 0 || at < (u32)precision)) format_byte(output, text[at++]);
}

static void format_unsigned(FormatOutput *output, u64 value, u32 radix,
                            i32 upper, i32 width, char padding, i32 negative) {
  char digits[32];
  u32 count = 0;
  do {
    u32 digit = (u32)(value % radix);
    digits[count++] = digit < 10 ? (char)('0' + digit) :
      (char)((upper ? 'A' : 'a') + digit - 10);
    value /= radix;
  } while (value && count < sizeof(digits));
  i32 total = (i32)count + negative;
  if (negative && padding == '0') format_byte(output, '-');
  while (!output->error && total < width) { format_byte(output, padding); total++; }
  if (negative && padding != '0') format_byte(output, '-');
  while (count) format_byte(output, digits[--count]);
}

static i32 format_variadic(char *destination, u32 capacity, const char *format, va_list arguments) {
  FormatOutput output = {destination, capacity, 0, 0};
  for (u32 at = 0; !output.error && format && format[at]; at++) {
    if (format[at] != '%') { format_byte(&output, format[at]); continue; }
    at++;
    if (format[at] == '%') { format_byte(&output, '%'); continue; }
    /* Skip flag characters: -, +, space, #, 0, ' (grouping) */
    char padding = ' ';
    i32 left_justify = 0, show_sign = 0, space_sign = 0, alternate = 0;
    for (;;) {
      if (format[at] == '-') { left_justify = 1; at++; }
      else if (format[at] == '+') { show_sign = 1; at++; }
      else if (format[at] == ' ') { space_sign = 1; at++; }
      else if (format[at] == '#') { alternate = 1; at++; }
      else if (format[at] == '\'') { at++; }
      else if (format[at] == '0') { padding = '0'; at++; }
      else break;
    }
    if (left_justify) padding = ' ';
    i32 width = 0;
    if (format[at] == '*') { width = va_arg(arguments, i32); at++; }
    else while (format[at] >= '0' && format[at] <= '9') {
      i32 digit = format[at++] - '0';
      if (width > (INT_MAX - digit) / 10) { output.error = EOVERFLOW; break; }
      width = width * 10 + digit;
    }
    if (output.error) break;
    i32 precision = -1;
    if (format[at] == '.') {
      at++; precision = 0;
      if (format[at] == '*') { precision = va_arg(arguments, i32); at++; }
      else while (format[at] >= '0' && format[at] <= '9') {
        i32 digit = format[at++] - '0';
        if (precision > (INT_MAX - digit) / 10) { output.error = EOVERFLOW; break; }
        precision = precision * 10 + digit;
      }
    }
    if (output.error) break;
    i32 length = LEN_DEFAULT;
    if (format[at] == 'l') { length = LEN_L; at++; if (format[at] == 'l') { length = LEN_LL; at++; } }
    else if (format[at] == 'j') { length = LEN_J; at++; }
    else if (format[at] == 'z') { length = LEN_Z; at++; }
    else if (format[at] == 't') { length = LEN_T; at++; }
    else if (format[at] == 'h') { length = LEN_H; at++; if (format[at] == 'h') { length = LEN_HH; at++; } }
    else if (format[at] == 'L') { length = LEN_BIG_L; at++; }
    char conversion = format[at];
    if (conversion == 's') format_text(&output, va_arg(arguments, const char *), precision);
    else if (conversion == 'c') format_byte(&output, (char)va_arg(arguments, i32));
    else if (conversion == 'd' || conversion == 'i') {
      i64 value = length == LEN_LL || length == LEN_J ? va_arg(arguments, i64) :
        length == LEN_L ? (i64)va_arg(arguments, long) : (i64)va_arg(arguments, i32);
      i32 negative = value < 0;
      u64 magnitude = negative ? (u64)(-(value + 1)) + 1 : (u64)value;
      format_unsigned(&output, magnitude, 10, 0, width, padding, negative);
    } else if (conversion == 'u' || conversion == 'o' || conversion == 'x' || conversion == 'X') {
      u64 value = length == LEN_LL || length == LEN_J ? va_arg(arguments, u64) :
        length == LEN_L ? (u64)va_arg(arguments, unsigned long) : (u64)va_arg(arguments, u32);
      format_unsigned(&output, value, conversion == 'u' ? 10 : conversion == 'o' ? 8 : 16,
                      conversion == 'X', width, padding, 0);
    } else if (conversion == 'p') {
      format_byte(&output, '0'); format_byte(&output, 'x');
      format_unsigned(&output, (u32)(u64)va_arg(arguments, void *), 16, 0, 0, ' ', 0);
    } else if (conversion == 'f' || conversion == 'F' || conversion == 'e' || conversion == 'E' ||
               conversion == 'g' || conversion == 'G' || conversion == 'a' || conversion == 'A') {
      if ((length != LEN_DEFAULT && length != LEN_L && length != LEN_BIG_L) || width == INT_MIN) {
        output.error = width == INT_MIN ? EOVERFLOW : EINVAL;
        break;
      }
      if (width < 0) { left_justify = 1; width = -width; }
      format_spec spec = {left_justify, show_sign, space_sign, alternate,
                          padding == '0', width, precision, length};
      u32 remaining = output.count < capacity ? capacity - output.count : 0;
      char *start = destination && remaining ? destination + output.count : 0;
      i32 count = __waste_format_float(start, remaining, &spec, conversion, &arguments);
      if (count < 0) { output.error = errno; break; }
      if ((u32)count > (u32)INT_MAX - output.count) { output.error = EOVERFLOW; break; }
      output.count += (u32)count;
    } else {
      format_byte(&output, '%');
      if (conversion) format_byte(&output, conversion);
      else break;
    }
  }
  if (destination && capacity) destination[output.count < capacity ? output.count : capacity - 1] = 0;
  if (output.error) { errno = output.error; return -1; }
  return (i32)output.count;
}

i32 vsnprintf(char *destination, u32 capacity, const char *format, va_list arguments) {
  va_list copy; va_copy(copy, arguments);
  i32 result = format_variadic(destination, capacity, format, copy);
  va_end(copy); return result;
}

i32 snprintf(char *destination, u32 capacity, const char *format, ...) {
  va_list arguments; va_start(arguments, format);
  i32 result = format_variadic(destination, capacity, format, arguments);
  va_end(arguments); return result;
}

i32 sprintf(char *destination, const char *format, ...) {
  va_list arguments; va_start(arguments, format);
  i32 result = format_variadic(destination, 0xffffffffU, format, arguments);
  va_end(arguments); return result;
}

i32 vsprintf(char *destination, const char *format, va_list arguments) {
  return vsnprintf(destination, 0xffffffffU, format, arguments);
}

static i32 scan_space(i32 character) {
  return character == ' ' || character == '\t' || character == '\n' ||
         character == '\r' || character == '\f' || character == '\v';
}

static i32 scan_digit(i32 character) {
  if (character >= '0' && character <= '9') return character - '0';
  if (character >= 'a' && character <= 'f') return character - 'a' + 10;
  if (character >= 'A' && character <= 'F') return character - 'A' + 10;
  return -1;
}

static u32 scan_integer(const char **input, i32 base, i32 *negative,
                        i32 *matched) {
  const char *cursor = *input;
  *negative = 0;
  if (*cursor == '+' || *cursor == '-') {
    *negative = *cursor == '-';
    cursor++;
  }
  if (base == 0) {
    base = 10;
    if (cursor[0] == '0' && (cursor[1] == 'x' || cursor[1] == 'X')) {
      base = 16; cursor += 2;
    } else if (cursor[0] == '0') base = 8;
  } else if (base == 16 && cursor[0] == '0' &&
             (cursor[1] == 'x' || cursor[1] == 'X')) cursor += 2;
  u32 value = 0;
  i32 count = 0;
  for (;;) {
    i32 digit = scan_digit((unsigned char)*cursor);
    if (digit < 0 || digit >= base) break;
    value = value * (u32)base + (u32)digit;
    cursor++; count++;
  }
  *matched = count != 0;
  if (*matched) *input = cursor;
  return value;
}

i32 vsscanf(const char *input, const char *format, va_list arguments) {
  i32 assigned = 0;
  const char *cursor = input;
  while (*format) {
    if (scan_space((unsigned char)*format)) {
      while (scan_space((unsigned char)*format)) format++;
      while (scan_space((unsigned char)*cursor)) cursor++;
      continue;
    }
    if (*format != '%') {
      if (*cursor != *format) break;
      cursor++; format++; continue;
    }
    format++;
    if (*format == '%') {
      if (*cursor != '%') break;
      cursor++; format++; continue;
    }
    i32 suppress = 0, width = 0, short_value = 0, long_value = 0;
    if (*format == '*') { suppress = 1; format++; }
    while (*format >= '0' && *format <= '9')
      width = width * 10 + (*format++ - '0');
    if (*format == 'h') { short_value = 1; format++; }
    else if (*format == 'l') { long_value = 1; format++; }
    i32 conversion = (unsigned char)*format++;
    if (conversion != 'c' && conversion != 'n')
      while (scan_space((unsigned char)*cursor)) cursor++;
    if (conversion == 's') {
      if (!*cursor) break;
      char *destination = suppress ? 0 : va_arg(arguments, char *);
      i32 count = 0;
      while (*cursor && !scan_space((unsigned char)*cursor) &&
             (!width || count < width)) {
        if (destination) destination[count] = *cursor;
        cursor++; count++;
      }
      if (!count) break;
      if (destination) { destination[count] = 0; assigned++; }
    } else if (conversion == 'c') {
      i32 count = width ? width : 1;
      if (!*cursor) break;
      char *destination = suppress ? 0 : va_arg(arguments, char *);
      for (i32 i = 0; i < count; i++) {
        if (!*cursor) return assigned;
        if (destination) destination[i] = *cursor;
        cursor++;
      }
      if (destination) assigned++;
    } else if (conversion == 'n') {
      if (!suppress) *va_arg(arguments, i32 *) = (i32)(cursor - input);
    } else {
      i32 base = conversion == 'x' || conversion == 'X' ? 16 :
                 conversion == 'o' ? 8 : conversion == 'i' ? 0 : 10;
      i32 negative = 0, matched = 0;
      u32 value = scan_integer(&cursor, base, &negative, &matched);
      if (!matched) break;
      if (!suppress) {
        void *destination = va_arg(arguments, void *);
        i32 signed_conversion = conversion == 'd' || conversion == 'i';
        i32 result = negative ? -(i32)value : (i32)value;
        if (short_value) *(unsigned short *)destination =
            (unsigned short)(signed_conversion ? result : (i32)value);
        else if (long_value) *(long *)destination =
            signed_conversion ? (long)result : (long)value;
        else *(i32 *)destination = signed_conversion ? result : (i32)value;
        assigned++;
      }
    }
  }
  return assigned;
}

i32 sscanf(const char *input, const char *format, ...) {
  va_list arguments; va_start(arguments, format);
  i32 result = vsscanf(input, format, arguments);
  va_end(arguments); return result;
}

#ifdef WASTE_SHARED_MEMORY_V1
typedef struct { FILE *file; char *buffer; } format_cleanup;
static void format_cancel_cleanup(void *argument) {
  format_cleanup *context = argument;
  free(context->buffer);
  __waste_file_leave(context->file);
}
#endif

void perror(const char *prefix) {
#ifdef WASTE_SHARED_MEMORY_V1
  pthread_testcancel();
#endif
  extern char *strerror(i32);
  int saved = *__errno_location();
  FILE *file = standard_error;
  if (!__waste_file_enter(file)) return;
#ifdef WASTE_SHARED_MEMORY_V1
  format_cleanup context = {file, NULL};
  pthread_cleanup_push(format_cancel_cleanup, &context);
#endif
  if (prefix && *prefix) { fputs(prefix, file); fputs(": ", file); }
  fputs(strerror(saved), file);
  fputc('\n', file);
#ifdef WASTE_SHARED_MEMORY_V1
  pthread_cleanup_pop(0);
#endif
  __waste_file_leave(file);
#ifdef WASTE_SHARED_MEMORY_V1
  pthread_testcancel();
#endif
}

i32 vfprintf(FILE *file, const char *format, va_list arguments) {
#ifdef WASTE_SHARED_MEMORY_V1
  pthread_testcancel();
  if (!__waste_file_enter(file)) return -1;
#endif
  i32 result = -1;
#ifdef WASTE_SHARED_MEMORY_V1
  format_cleanup context = {file, NULL};
  pthread_cleanup_push(format_cancel_cleanup, &context);
#endif
  va_list copy; va_copy(copy, arguments);
  i32 length = format_variadic(0, 0, format, copy); va_end(copy);
  char *buffer = length < 0 ? 0 : malloc((u32)length + 1);
#ifdef WASTE_SHARED_MEMORY_V1
  context.buffer = buffer;
#endif
  if (buffer) {
    va_copy(copy, arguments);
    i32 written = format_variadic(buffer, (u32)length + 1, format, copy); va_end(copy);
    if (written >= 0 && fwrite(buffer, 1, (u32)length, file) == (u32)length) result = length;
    free(buffer);
#ifdef WASTE_SHARED_MEMORY_V1
    context.buffer = NULL;
#endif
  }
#ifdef WASTE_SHARED_MEMORY_V1
  pthread_cleanup_pop(0);
  __waste_file_leave(file);
  pthread_testcancel();
#endif
  return result;
}

i32 fprintf(FILE *file, const char *format, ...) {
  va_list arguments; va_start(arguments, format);
  i32 result = vfprintf(file, format, arguments); va_end(arguments); return result;
}

i32 printf(const char *format, ...) {
  va_list arguments; va_start(arguments, format);
  i32 result = vfprintf(standard_output, format, arguments); va_end(arguments); return result;
}

i32 asprintf(char **destination, const char *format, ...) {
  va_list arguments, copy; va_start(arguments, format); va_copy(copy, arguments);
  i32 length = format_variadic(0, 0, format, copy); va_end(copy);
  if (length < 0) { va_end(arguments); return -1; }
  char *buffer = malloc((u32)length + 1); if (!buffer) { va_end(arguments); return -1; }
  i32 written = format_variadic(buffer, (u32)length + 1, format, arguments); va_end(arguments);
  if (written < 0) { free(buffer); return -1; }
  *destination = buffer; return length;
}

i32 vprintf(const char *format, va_list arguments) {
  return vfprintf(standard_output, format, arguments);
}

i32 vasprintf(char **destination, const char *format, va_list arguments) {
  va_list copy; va_copy(copy, arguments);
  i32 length = format_variadic(0, 0, format, copy); va_end(copy);
  if (length < 0) return -1;
  char *buffer = malloc((u32)length + 1); if (!buffer) return -1;
  i32 written = format_variadic(buffer, (u32)length + 1, format, arguments);
  if (written < 0) { free(buffer); return -1; }
  *destination = buffer; return length;
}

/* gnulib-compatible *zprintf family — these delegate to waste-libc's own
   format_variadic instead of gnulib's vasnprintf, avoiding crashes from
   unresolved gnulib internal data structures in the wasm environment. */
typedef signed long format_legacy_offset;

format_legacy_offset vfzprintf(FILE *file, const char *format, va_list arguments) {
  return (format_legacy_offset)vfprintf(file, format, arguments);
}

format_legacy_offset vzprintf(const char *format, va_list arguments) {
  return vfzprintf(standard_output, format, arguments);
}
i64 vfzprintf64(FILE *file, const char *format, va_list arguments) {
  return vfprintf(file, format, arguments);
}
i64 vzprintf64(const char *format, va_list arguments) {
  return vfzprintf64(standard_output, format, arguments);
}

i32 vsnzprintf(char *destination, u32 capacity, const char *format, va_list arguments) {
  return vsnprintf(destination, capacity, format, arguments);
}

i32 vszprintf(char *destination, const char *format, va_list arguments) {
  return format_variadic(destination, 0xffffffffU, format, arguments);
}

i32 vaszprintf(char **destination, const char *format, va_list arguments) {
  return vasprintf(destination, format, arguments);
}

i32 aszprintf(char **destination, const char *format, ...) {
  va_list arguments; va_start(arguments, format);
  i32 result = vasprintf(destination, format, arguments);
  va_end(arguments); return result;
}
