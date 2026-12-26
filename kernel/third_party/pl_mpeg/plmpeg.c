// Сборка реализации pl_mpeg плюс мост к ЫвакОС (см. plmbridge.h). Файлов и
// stdio в ядре нет, поэтому буфер читает через yvak_plm_read.
#include <stddef.h>
#define PL_MPEG_IMPLEMENTATION
#define PLM_NO_STDIO
#include "plmpeg.h"
#include "plmbridge.h"

static void yvakLoad(plm_buffer_t* self, void* u) {
    yvak_plm_src* s = (yvak_plm_src*)u;
    if (self->discard_read_bytes) plm_buffer_discard_read_bytes(self);
    size_t avail = self->capacity - self->length;
    long long got = 0;
    if (avail && s->pos < s->size) {
        unsigned long long left = s->size - s->pos;
        if (left < avail) avail = (size_t)left;
        got = yvak_plm_read(s->user, s->pos, self->bytes + self->length, avail);
    }
    if (got > 0) {
        self->length += (size_t)got;
        s->pos += (unsigned long long)got;
    } else {
        self->has_ended = TRUE;
    }
}

static void yvakSeek(plm_buffer_t* self, size_t off, void* u) {
    (void)self;
    ((yvak_plm_src*)u)->pos = off;
}

static size_t yvakTell(plm_buffer_t* self, void* u) {
    (void)self;
    return (size_t)((yvak_plm_src*)u)->pos;
}

plm_t* yvak_plm_open(yvak_plm_src* src) {
    plm_buffer_t* b = plm_buffer_create_with_callbacks(yvakLoad, yvakSeek, yvakTell, (size_t)src->size, src);
    if (!b) return NULL;
    return plm_create_with_buffer(b, TRUE);
}
