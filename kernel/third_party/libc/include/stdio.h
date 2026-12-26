#ifndef YVAK_STDIO_H
#define YVAK_STDIO_H
#include <stddef.h>
#include <stdarg.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct yvak_FILE FILE;
extern FILE* stdout;
extern FILE* stderr;
#define EOF (-1)
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
int printf(const char* fmt, ...);
int vprintf(const char* fmt, va_list ap);
int getchar(void);
int fprintf(FILE* f, const char* fmt, ...);
int vfprintf(FILE* f, const char* fmt, va_list ap);
int snprintf(char* buf, size_t n, const char* fmt, ...);
int vsnprintf(char* buf, size_t n, const char* fmt, va_list ap);
int vsprintf(char* buf, const char* fmt, va_list ap);
FILE* fopen(const char* name, const char* mode);
int fclose(FILE* f);
int fseek(FILE* f, long off, int whence);
long ftell(FILE* f);
size_t fread(void* p, size_t sz, size_t n, FILE* f);
char* fgets(char* buf, int n, FILE* f);
int feof(FILE* f);
void rewind(FILE* f);
int sprintf(char* buf, const char* fmt, ...);
int putchar(int c);
int fputc(int c, FILE* f);
int putc(int c, FILE* f);
int fputs(const char* s, FILE* f);
int puts(const char* s);
size_t fwrite(const void* p, size_t sz, size_t n, FILE* f);
int fflush(FILE* f);
#ifdef __cplusplus
}
#endif
#endif
