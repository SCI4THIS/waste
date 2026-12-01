#ifndef WASTE_STDIO_H
#define WASTE_STDIO_H

#include <waste/abi/availability.h>
#include <waste/abi/limits.h>

#include <stddef.h>
#include <stdarg.h>
#include <sys/types.h>

/* Guest streams are opaque. Engine support streams are a separate private
   interface and must never be used to size or access these objects. */
typedef struct WasteFile FILE;

#define EOF (-1)
#define FILENAME_MAX WASTE_PATH_MAX_BYTES

#ifdef __cplusplus
extern "C" {
#endif

extern FILE *stdin;
extern FILE *stdout;
extern FILE *stderr;

int fprintf(FILE *, const char *, ...);
int vfprintf(FILE *, const char *, va_list);
int printf(const char *, ...);
int vprintf(const char *, va_list);
int vasprintf(char **, const char *, va_list);
int snprintf(char *, size_t, const char *, ...);
int vsnprintf(char *, size_t, const char *, va_list);
ptrdiff_t vaszprintf(char **, const char *, va_list);
ptrdiff_t aszprintf(char **, const char *, ...);
/* Preserve the old i32 exports for installed guests; new source uses the
 * corrected 64-bit result ABI through separate symbols. */
#define vfzprintf vfzprintf64
#define vzprintf vzprintf64
off64_t vfzprintf(FILE *, const char *, va_list);
off64_t vzprintf(const char *, va_list);
ptrdiff_t vsnzprintf(char *, size_t, const char *, va_list);
ptrdiff_t vszprintf(char *, const char *, va_list);
int sprintf(char *, const char *, ...);
int vsprintf(char *, const char *, va_list);
int sscanf(const char *, const char *, ...);
int fscanf(FILE *, const char *, ...) WASTE_UNAVAILABLE("No WASTE runtime provider; declaration only, not a supported guest capability");
int vsscanf(const char *, const char *, va_list);
int vfscanf(FILE *, const char *, va_list) WASTE_UNAVAILABLE("No WASTE runtime provider; declaration only, not a supported guest capability");
int fputc(int, FILE *);
int putc(int, FILE *);
int putchar(int);
int fputs(const char *, FILE *);
int puts(const char *);
size_t fwrite(const void *, size_t, size_t, FILE *);
size_t fread(void *, size_t, size_t, FILE *);
ssize_t getdelim(char **, size_t *, int, FILE *);
ssize_t getline(char **, size_t *, FILE *);
int ferror(FILE *);
void clearerr(FILE *);
int feof(FILE *);
int fileno(FILE *);
size_t __fpending(FILE *);
size_t __freadahead(FILE *);
int __freading(FILE *);
int __fwriting(FILE *);
void __fpurge(FILE *);
void __fseterr(FILE *);
FILE *fopen(const char *, const char *);
FILE *fdopen(int, const char *);
char *fgets(char *, int, FILE *);
FILE *freopen(const char *, const char *, FILE *) WASTE_UNAVAILABLE("No WASTE runtime provider; declaration only, not a supported guest capability");
int fclose(FILE *);
int fflush(FILE *);
#ifdef WASTE_SHARED_MEMORY_V1
#define WASTE_STDIO_LOCKING
#else
#define WASTE_STDIO_LOCKING WASTE_UNAVAILABLE("Stream locking requires the shared-v1 guest profile")
#endif
void flockfile(FILE *) WASTE_STDIO_LOCKING;
int ftrylockfile(FILE *) WASTE_STDIO_LOCKING;
void funlockfile(FILE *) WASTE_STDIO_LOCKING;
#undef WASTE_STDIO_LOCKING
int setvbuf(FILE *, char *, int, size_t);
void setbuf(FILE *, char *);
int fpurge(FILE *);
int fseek(FILE *, long, int);
#if defined(_FILE_OFFSET_BITS) && _FILE_OFFSET_BITS == 64
#define fseeko fseeko64
#define ftello ftello64
#endif
int fseeko(FILE *, off_t, int);
int fseeko64(FILE *, off64_t, int);
long ftell(FILE *);
off_t ftello(FILE *);
off64_t ftello64(FILE *);
void rewind(FILE *);
int getc(FILE *);
int fgetc(FILE *);
int ungetc(int, FILE *);
int getchar(void) WASTE_UNAVAILABLE("No WASTE runtime provider; declaration only, not a supported guest capability");
void perror(const char *);
char *strerror(int);
int remove(const char *);

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#define BUFSIZ 4096
#ifndef WEOF
# define WEOF ((unsigned int)-1)
#endif
#define _IOFBF 0
#define _IOLBF 1
#define _IONBF 2

#ifdef __cplusplus
}
#endif

#endif
