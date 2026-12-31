/* См. ya_archive.h. */
#include "ya_archive.h"

struct ya_rar { struct archive_read a; int opened; };

const void *__archive_read_ahead(struct archive_read *a, size_t min, ptrdiff_t *avail) {
    int64_t left = a->n - a->src.position;
    if (avail) *avail = left > 0 ? left : 0;
    return left >= 0 && (uint64_t)left >= min && left > 0 ? a->d + a->src.position : NULL;
}
int64_t __archive_read_consume(struct archive_read *a, int64_t k) {
    if (k < 0 || k > a->n - a->src.position) return ARCHIVE_FATAL;
    a->src.position += k;
    return k;
}
int64_t __archive_read_seek(struct archive_read *a, int64_t off, int whence) {
    int64_t p = whence == SEEK_SET ? off : whence == SEEK_CUR ? a->src.position + off : a->n + off;
    if (p < 0 || p > a->n) return ARCHIVE_FATAL;
    return a->src.position = p;
}
void __archive_reset_read_data(struct archive *a) { (void)a; }

int __archive_read_register_format(struct archive_read *a, void *data, const char *name,
    int (*bid)(struct archive_read *, int),
    int (*options)(struct archive_read *, const char *, const char *),
    int (*read_header)(struct archive_read *, struct archive_entry *),
    int (*read_data)(struct archive_read *, const void **, size_t *, int64_t *),
    int (*read_data_skip)(struct archive_read *),
    int64_t (*seek_data)(struct archive_read *, int64_t, int),
    int (*cleanup)(struct archive_read *),
    int (*caps)(struct archive_read *),
    int (*has_encrypted)(struct archive_read *)) {
    (void)name; (void)options; (void)seek_data; (void)caps; (void)has_encrypted;
    a->one.data = data;
    a->one.bid = bid; a->one.read_header = read_header; a->one.read_data = read_data;
    a->one.read_data_skip = read_data_skip; a->one.cleanup = cleanup;
    a->format = &a->one;
    return ARCHIVE_OK;
}

void archive_set_error(struct archive *a, int no, const char *fmt, ...) { (void)no; a->why = fmt; }

static struct archive_string_conv g_oem = { 0 }, g_utf8 = { 1 }, g_utf16 = { 2 };
struct archive_string_conv *archive_string_conversion_from_charset(struct archive *a, const char *cs, int best) {
    (void)a; (void)best;
    return !strcmp(cs, "UTF-16BE") ? &g_utf16 : !strcmp(cs, "UTF-8") ? &g_utf8 : &g_oem;
}
struct archive_string_conv *archive_string_default_conversion_for_read(struct archive *a) { (void)a; return &g_oem; }
const char *archive_string_conversion_charset_name(struct archive_string_conv *c) { (void)c; return ""; }

void archive_string_free(struct archive_string *s) { free(s->s); archive_string_init(s); }
struct archive_string *archive_strcat(struct archive_string *s, const void *p) {
    size_t k = strlen((const char *)p);
    char *b = (char *)malloc(s->length + k + 1);
    if (!b) return NULL;
    if (s->length) memcpy(b, s->s, s->length);
    memcpy(b + s->length, p, k + 1);
    free(s->s);
    s->s = b; s->length += k; s->buffer_length = s->length + 1;
    return s;
}
/* Единственный вызов в rar5: ";%zu", номер версии файла. */
void archive_string_sprintf(struct archive_string *s, const char *fmt, size_t v) {
    char t[24];
    int k = 23;
    (void)fmt;
    t[k] = 0;
    do t[--k] = (char)('0' + v % 10); while (v /= 10);
    t[--k] = ';';
    archive_strcat(s, t + k);
}

struct archive_entry *archive_entry_new(void) { return (struct archive_entry *)calloc(1, sizeof(struct archive_entry)); }
void archive_entry_free(struct archive_entry *e) { free(e); }
struct archive_entry *archive_entry_clear(struct archive_entry *e) { memset(e, 0, sizeof(*e)); return e; }

static int put_cp(char *o, unsigned c) {
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xC0 | c >> 6); o[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { o[0] = (char)(0xE0 | c >> 12); o[1] = (char)(0x80 | (c >> 6 & 63)); o[2] = (char)(0x80 | (c & 63)); return 3; }
    o[0] = (char)(0xF0 | c >> 18); o[1] = (char)(0x80 | (c >> 12 & 63)); o[2] = (char)(0x80 | (c >> 6 & 63)); o[3] = (char)(0x80 | (c & 63));
    return 4;
}
/* Имя без пометки остаётся в кодировке DOS, её переводит вызывающий: has_name == 2. */
int archive_entry_copy_pathname_l(struct archive_entry *e, const char *s, size_t n, struct archive_string_conv *c) {
    size_t k = 0;
    if (c == &g_utf16) {
        const uint8_t *p = (const uint8_t *)s;
        for (size_t i = 0; i + 1 < n && k + 5 < sizeof(e->name); i += 2) {
            unsigned u = (unsigned)p[i] << 8 | p[i + 1];
            if (u >= 0xD800 && u < 0xDC00 && i + 3 < n) {
                unsigned v = (unsigned)p[i + 2] << 8 | p[i + 3];
                if (v >= 0xDC00 && v < 0xE000) { u = 0x10000 + ((u - 0xD800) << 10) + (v - 0xDC00); i += 2; }
            }
            if (!u) break;
            k += (size_t)put_cp(e->name + k, u);
        }
    } else for (; k < n && s[k] && k + 1 < sizeof(e->name); ++k) e->name[k] = s[k];
    e->name[k] = 0;
    e->has_name = c == &g_oem ? 2 : 1;
    return 0;
}
int archive_entry_copy_symlink_l(struct archive_entry *e, const char *s, size_t n, struct archive_string_conv *c) { (void)s; (void)n; (void)c; e->link = 1; return 0; }
int archive_entry_update_pathname_utf8(struct archive_entry *e, const char *s) { archive_entry_copy_pathname_l(e, s, strlen(s), &g_utf8); return 1; }
int archive_entry_update_symlink_utf8(struct archive_entry *e, const char *s) { (void)s; e->link = 1; return 1; }
int archive_entry_update_hardlink_utf8(struct archive_entry *e, const char *s) { (void)s; e->link = 1; return 1; }
const char *archive_entry_pathname_utf8(struct archive_entry *e) { return e->name; }
const char *archive_entry_copy_fflags_text(struct archive_entry *e, const char *s) { (void)e; (void)s; return NULL; }
void archive_entry_set_mode(struct archive_entry *e, unsigned m) { e->mode = m; }
void archive_entry_set_filetype(struct archive_entry *e, unsigned t) { e->mode = (e->mode & ~(unsigned)AE_IFMT) | t; }
void archive_entry_set_size(struct archive_entry *e, int64_t n) { e->size = n; }
void archive_entry_set_is_data_encrypted(struct archive_entry *e, char v) { if (v) e->encrypted = 1; }
void archive_entry_set_is_metadata_encrypted(struct archive_entry *e, char v) { if (v) e->encrypted = 1; }

unsigned long crc32(unsigned long c, const void *p, unsigned n) {
    static uint32_t t[256];
    const uint8_t *s = (const uint8_t *)p;
    uint32_t v = ~(uint32_t)c;
    if (!t[1]) for (unsigned i = 256; i-- > 0;) { uint32_t x = i; for (int k = 0; k < 8; ++k) x = x >> 1 ^ (0xEDB88320u & (0u - (x & 1))); t[i] = x; }
    if (!p) return 0;
    while (n--) v = t[(v ^ *s++) & 255] ^ v >> 8;
    return ~v;
}

struct ya_rar *ya_rar_open(const void *data, size_t n) {
    static const uint8_t MARK[7] = { 'R', 'a', 'r', '!', 0x1A, 7, 1 };
    struct ya_rar *r = (struct ya_rar *)calloc(1, sizeof(*r));
    int rc;
    if (!r) return NULL;
    r->a.d = (const uint8_t *)data; r->a.n = (int64_t)n;
    r->a.filter = &r->a.src;
    rc = n > 8 && !memcmp(data, MARK, 7) ? archive_read_support_format_rar5(&r->a.archive) : archive_read_support_format_rar(&r->a.archive);
    if (rc != ARCHIVE_OK || !r->a.format || r->a.one.bid(&r->a, -1) <= 0) { ya_rar_close(r); return NULL; }
    r->a.src.position = 0;
    return r;
}
int ya_rar_next(struct ya_rar *r, struct archive_entry *e) {
    int rc;
    r->a.entry = e;
    /* Хвост прошлой записи проходим всегда, даже если её дочитали: у многотомного
       архива за данными стоят конец тома и заголовки следующего. */
    if (r->opened) { r->opened = 0; if (r->a.one.read_data_skip(&r->a) < ARCHIVE_WARN) return -1; }
    do { archive_entry_clear(e); rc = r->a.one.read_header(&r->a, e); } while (rc == ARCHIVE_RETRY);
    r->opened = rc != ARCHIVE_EOF && rc >= ARCHIVE_WARN;
    return rc == ARCHIVE_EOF ? 0 : rc >= ARCHIVE_WARN ? 1 : -1;
}
int ya_rar_read(struct ya_rar *r, void *out, size_t size) {
    const void *p = NULL;
    size_t n = 0, done = 0;
    int64_t off = 0;
    for (;;) {
        int rc;
        n = 0;
        rc = r->a.one.read_data(&r->a, &p, &n, &off);
        if (rc == ARCHIVE_EOF) return done == size ? 0 : -1;
        if (rc == ARCHIVE_RETRY) continue;
        if (rc < ARCHIVE_WARN) return -1;
        if (!n) continue;
        if (off < 0 || (uint64_t)off > size || n > size - (size_t)off) return -1;
        memcpy((char *)out + off, p, n);
        done += n;
    }
}
const char *ya_rar_error(struct ya_rar *r) { return r->a.archive.why; }
void ya_rar_close(struct ya_rar *r) {
    if (!r) return;
    if (r->a.format && r->a.one.cleanup) r->a.one.cleanup(&r->a);
    free(r);
}

#ifdef YVAK_INTTYPES_H
struct tm *ya_localtime(const time_t *t) { static struct tm none; (void)t; return &none; }
#endif
