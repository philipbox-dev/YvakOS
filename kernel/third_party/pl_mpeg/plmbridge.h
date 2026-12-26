// Мост между pl_mpeg и ЫвакОС: буфер работает как файл, а чтение идёт через
// одну функцию, которую реализует kernel/src/media/mpeg.cpp.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

struct plm_t;

typedef struct {
    void* user;                  // media::Source*
    unsigned long long pos;
    unsigned long long size;
} yvak_plm_src;

// Читает len байт с позиции off. Возвращает прочитанное или 0 в конце.
long long yvak_plm_read(void* user, unsigned long long off, void* buf, unsigned long long len);

// Создаёт декодер поверх такого источника. src заполняет вызывающий.
struct plm_t* yvak_plm_open(yvak_plm_src* src);

#ifdef __cplusplus
}
#endif
