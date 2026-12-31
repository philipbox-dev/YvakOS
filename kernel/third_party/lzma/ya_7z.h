/* 7z из памяти: обёртка ЫвакОС над 7zDec из LZMA SDK. */
#ifndef YA_7Z_H
#define YA_7Z_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
struct ya_7z;
/* maxBlock - больше этого распакованный блок в памяти не держим. why - причина отказа. */
struct ya_7z *ya_7z_open(const void *data, size_t n, uint64_t maxBlock, const char **why);
unsigned ya_7z_count(struct ya_7z *);
/* Имя в UTF-8, размер и папка ли. */
void ya_7z_info(struct ya_7z *, unsigned i, char *name, size_t cap, uint64_t *size, int *dir);
/* Содержимое, живёт до следующего вызова. NULL - не распаковалось, причина в why. */
const void *ya_7z_data(struct ya_7z *, unsigned i, size_t *size, const char **why);
void ya_7z_close(struct ya_7z *);
#ifdef __cplusplus
}
#endif
#endif
