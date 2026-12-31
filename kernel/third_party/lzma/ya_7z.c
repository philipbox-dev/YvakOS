/* См. ya_7z.h. */
#include "Precomp.h"
#include <stdlib.h>
#include <string.h>
#include "7z.h"
#include "7zCrc.h"
#include "ya_7z.h"

struct ya_7z {
    ILookInStream in;                /* первым: из него получаем себя */
    const Byte *d;
    UInt64 n, pos, maxBlock;
    CSzArEx db;
    UInt32 block;
    Byte *out;
    size_t outSize;
};

static void *take(ISzAllocPtr p, size_t n) { (void)p; return n ? malloc(n) : NULL; }
static void give(ISzAllocPtr p, void *a) { (void)p; free(a); }
static const ISzAlloc g_alloc = { take, give };

static struct ya_7z *self(ILookInStreamPtr p) { return (struct ya_7z *)(void *)(size_t)(const void *)p; }
static SRes look(ILookInStreamPtr p, const void **buf, size_t *size) {
    struct ya_7z *z = self(p);
    UInt64 left = z->n - z->pos;
    if (*size > left) *size = (size_t)left;
    *buf = z->d + z->pos;
    return SZ_OK;
}
static SRes skip(ILookInStreamPtr p, size_t k) {
    struct ya_7z *z = self(p);
    if (k > z->n - z->pos) return SZ_ERROR_INPUT_EOF;
    z->pos += k;
    return SZ_OK;
}
static SRes readSome(ILookInStreamPtr p, void *buf, size_t *size) {
    struct ya_7z *z = self(p);
    UInt64 left = z->n - z->pos;
    if (*size > left) *size = (size_t)left;
    memcpy(buf, z->d + z->pos, *size);
    z->pos += *size;
    return SZ_OK;
}
static SRes seek(ILookInStreamPtr p, Int64 *pos, ESzSeek origin) {
    struct ya_7z *z = self(p);
    Int64 at = origin == SZ_SEEK_SET ? *pos : origin == SZ_SEEK_CUR ? (Int64)z->pos + *pos : (Int64)z->n + *pos;
    if (at < 0 || (UInt64)at > z->n) return SZ_ERROR_READ;
    z->pos = (UInt64)at;
    *pos = at;
    return SZ_OK;
}

static const char *reason(SRes r) {
    switch (r) {
        case SZ_ERROR_MEM: return "не хватает памяти";
        case SZ_ERROR_UNSUPPORTED: return "под паролем или сжаты незнакомым способом";
        case SZ_ERROR_NO_ARCHIVE: return "не похоже на архив";
        default: return "архив повреждён";
    }
}

struct ya_7z *ya_7z_open(const void *data, size_t n, uint64_t maxBlock, const char **why) {
    struct ya_7z *z = (struct ya_7z *)calloc(1, sizeof(*z));
    SRes r;
    if (!z) { *why = reason(SZ_ERROR_MEM); return NULL; }
    if (!g_CrcTable[1]) CrcGenerateTable();
    z->in.Look = look; z->in.Skip = skip; z->in.Read = readSome; z->in.Seek = seek;
    z->d = (const Byte *)data; z->n = n; z->maxBlock = maxBlock;
    z->block = 0xFFFFFFFF;
    SzArEx_Init(&z->db);
    r = SzArEx_Open(&z->db, &z->in, &g_alloc, &g_alloc);
    if (r == SZ_OK) return z;
    *why = reason(r);
    ya_7z_close(z);
    return NULL;
}
unsigned ya_7z_count(struct ya_7z *z) { return z->db.NumFiles; }

void ya_7z_info(struct ya_7z *z, unsigned i, char *name, size_t cap, uint64_t *size, int *dir) {
    size_t n = SzArEx_GetFileNameUtf16(&z->db, i, NULL), k = 0, j;
    UInt16 *w = n < 4096 ? (UInt16 *)malloc(n * 2 + 2) : NULL;
    *size = SzArEx_GetFileSize(&z->db, i);
    *dir = SzArEx_IsDir(&z->db, i) != 0;
    if (w) {
        SzArEx_GetFileNameUtf16(&z->db, i, w);
        for (j = 0; j < n && w[j] && k + 5 < cap; ++j) {
            UInt32 c = w[j];
            if (c >= 0xD800 && c < 0xDC00 && j + 1 < n && w[j + 1] >= 0xDC00 && w[j + 1] < 0xE000) c = 0x10000 + ((c - 0xD800) << 10) + (w[++j] - 0xDC00u);
            if (c < 0x80) name[k++] = (char)c;
            else if (c < 0x800) { name[k++] = (char)(0xC0 | c >> 6); name[k++] = (char)(0x80 | (c & 63)); }
            else if (c < 0x10000) { name[k++] = (char)(0xE0 | c >> 12); name[k++] = (char)(0x80 | (c >> 6 & 63)); name[k++] = (char)(0x80 | (c & 63)); }
            else { name[k++] = (char)(0xF0 | c >> 18); name[k++] = (char)(0x80 | (c >> 12 & 63)); name[k++] = (char)(0x80 | (c >> 6 & 63)); name[k++] = (char)(0x80 | (c & 63)); }
        }
        free(w);
    }
    name[k] = 0;
}

const void *ya_7z_data(struct ya_7z *z, unsigned i, size_t *size, const char **why) {
    size_t off = 0, got = 0;
    UInt32 folder = z->db.FileToFolder[i];
    SRes r;
    *size = 0;
    if (folder == (UInt32)-1) return "";
    if (SzAr_GetFolderUnpackSize(&z->db.db, folder) > z->maxBlock) { *why = "блок архива не влезает в память"; return NULL; }
    r = SzArEx_Extract(&z->db, &z->in, i, &z->block, &z->out, &z->outSize, &off, &got, &g_alloc, &g_alloc);
    if (r != SZ_OK) {
        /* Иначе следующий файл того же блока возьмут из недораспакованного. */
        free(z->out);
        z->out = NULL; z->outSize = 0; z->block = 0xFFFFFFFF;
        *why = reason(r);
        return NULL;
    }
    *size = got;
    return z->out + off;
}
void ya_7z_close(struct ya_7z *z) {
    if (!z) return;
    free(z->out);
    SzArEx_Free(&z->db, &g_alloc);
    free(z);
}
