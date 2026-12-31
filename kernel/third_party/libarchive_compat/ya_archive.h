/* Замена внутренностей libarchive для чтения RAR: архив целиком в памяти, без фильтров,
   локалей и файлов. Настоящие здесь только читатели rar и rar5, PPMd и BLAKE2. */
#ifndef YA_ARCHIVE_H
#define YA_ARCHIVE_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <limits.h>
#include <time.h>
#ifndef SEEK_SET
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#endif
#ifndef EINVAL
#define EINVAL 22
#endif

#ifndef __LIBARCHIVE_BUILD
#define __LIBARCHIVE_BUILD 1
#endif
#ifndef __LA_LIBC_CC
#define __LA_LIBC_CC
#endif
typedef int64_t la_int64_t;
typedef long la_ssize_t;
#ifdef YVAK_INTTYPES_H              /* libc ядра: этого имени в ней нет */
typedef long ssize_t;
typedef unsigned mode_t;
#define localtime ya_localtime        /* время файлов мы не берём */
struct tm *ya_localtime(const time_t *);
#else
#include <sys/types.h>
#endif
#define __LA_MODE_T unsigned
#ifndef S_IRUSR
#define S_IRUSR 0400
#define S_IWUSR 0200
#define S_IXUSR 0100
#define S_IRGRP 0040
#define S_IXGRP 0010
#define S_IROTH 0004
#define S_IXOTH 0001
#endif

#define ARCHIVE_EOF 1
#define ARCHIVE_OK 0
#define ARCHIVE_RETRY (-10)
#define ARCHIVE_WARN (-20)
#define ARCHIVE_FAILED (-25)
#define ARCHIVE_FATAL (-30)
#define ARCHIVE_ERRNO_FILE_FORMAT 84
#define ARCHIVE_ERRNO_PROGRAMMER 22
#define ARCHIVE_ERRNO_MISC (-1)
#define ARCHIVE_FORMAT_RAR 0xD0000
#define ARCHIVE_FORMAT_RAR_V5 0x100000
#define ARCHIVE_READ_FORMAT_CAPS_ENCRYPT_DATA 1
#define ARCHIVE_READ_FORMAT_CAPS_ENCRYPT_METADATA 2
#define ARCHIVE_READ_FORMAT_ENCRYPTION_DONT_KNOW (-1)
#define ARCHIVE_READ_MAGIC 0xdeb0c5U
#define ARCHIVE_STATE_NEW 1U
#define AE_IFMT 0170000
#define AE_IFREG 0100000
#define AE_IFLNK 0120000
#define AE_IFDIR 0040000
#define AE_SYMLINK_TYPE_FILE 1
#define AE_SYMLINK_TYPE_DIRECTORY 2
#define archive_check_magic(a, m, s, f) do { (void)(a); } while (0)
#define __LA_DECL
#define __LA_FALLTHROUGH

struct archive {
    int archive_format;
    const char *archive_format_name;
    int read_data_is_posix_read;
    size_t read_data_requested;
    const char *why;                 /* последняя ошибка, строка без подстановок */
};
struct archive_read;
struct archive_entry {
    char name[1024];
    unsigned mode;
    int64_t size;
    int has_name, encrypted, link;
};
struct archive_format_descriptor {
    void *data;
    int (*bid)(struct archive_read *, int);
    int (*read_header)(struct archive_read *, struct archive_entry *);
    int (*read_data)(struct archive_read *, const void **, size_t *, int64_t *);
    int (*read_data_skip)(struct archive_read *);
    int (*cleanup)(struct archive_read *);
};
struct archive_read_filter { int64_t position; };
struct archive_read {
    struct archive archive;
    struct archive_format_descriptor *format, one;
    struct archive_read_filter *filter, src;
    struct archive_entry *entry;     /* запись, которую сейчас читают */
    const uint8_t *d;
    int64_t n;
};
struct archive_string { char *s; size_t length, buffer_length; };
struct archive_string_conv { int kind; };

const void *__archive_read_ahead(struct archive_read *, size_t, ptrdiff_t *);
int64_t __archive_read_consume(struct archive_read *, int64_t);
int64_t __archive_read_seek(struct archive_read *, int64_t, int);
void __archive_reset_read_data(struct archive *);
int __archive_read_register_format(struct archive_read *, void *, const char *,
    int (*bid)(struct archive_read *, int),
    int (*options)(struct archive_read *, const char *, const char *),
    int (*read_header)(struct archive_read *, struct archive_entry *),
    int (*read_data)(struct archive_read *, const void **, size_t *, int64_t *),
    int (*read_data_skip)(struct archive_read *),
    int64_t (*seek_data)(struct archive_read *, int64_t, int),
    int (*cleanup)(struct archive_read *),
    int (*caps)(struct archive_read *),
    int (*has_encrypted)(struct archive_read *));
void archive_set_error(struct archive *, int, const char *, ...);

struct archive_string_conv *archive_string_conversion_from_charset(struct archive *, const char *, int);
struct archive_string_conv *archive_string_default_conversion_for_read(struct archive *);
const char *archive_string_conversion_charset_name(struct archive_string_conv *);
#define archive_string_init(a) do { (a)->s = NULL; (a)->length = 0; (a)->buffer_length = 0; } while (0)
void archive_string_free(struct archive_string *);
struct archive_string *archive_strcat(struct archive_string *, const void *);
void archive_string_sprintf(struct archive_string *, const char *, size_t);

struct archive_entry *archive_entry_new(void);
void archive_entry_free(struct archive_entry *);
struct archive_entry *archive_entry_clear(struct archive_entry *);
int archive_entry_copy_pathname_l(struct archive_entry *, const char *, size_t, struct archive_string_conv *);
int archive_entry_copy_symlink_l(struct archive_entry *, const char *, size_t, struct archive_string_conv *);
int archive_entry_update_pathname_utf8(struct archive_entry *, const char *);
int archive_entry_update_symlink_utf8(struct archive_entry *, const char *);
int archive_entry_update_hardlink_utf8(struct archive_entry *, const char *);
const char *archive_entry_pathname_utf8(struct archive_entry *);
const char *archive_entry_copy_fflags_text(struct archive_entry *, const char *);
void archive_entry_set_mode(struct archive_entry *, unsigned);
void archive_entry_set_filetype(struct archive_entry *, unsigned);
void archive_entry_set_size(struct archive_entry *, int64_t);
void archive_entry_set_is_data_encrypted(struct archive_entry *, char);
void archive_entry_set_is_metadata_encrypted(struct archive_entry *, char);
#define archive_entry_set_symlink_type(e, t) do { (void)(e); } while (0)
#define archive_entry_set_mtime(e, t, n) do { (void)(e); (void)(t); (void)(n); } while (0)
#define archive_entry_set_ctime(e, t, n) do { (void)(e); (void)(t); (void)(n); } while (0)
#define archive_entry_set_atime(e, t, n) do { (void)(e); (void)(t); (void)(n); } while (0)
#define archive_entry_set_uid(e, v) do { (void)(e); (void)(v); } while (0)
#define archive_entry_set_gid(e, v) do { (void)(e); (void)(v); } while (0)
#define archive_entry_set_uname(e, v) do { (void)(e); (void)(v); } while (0)
#define archive_entry_set_gname(e, v) do { (void)(e); (void)(v); } while (0)

unsigned long crc32(unsigned long, const void *, unsigned);
int archive_read_support_format_rar(struct archive *);
int archive_read_support_format_rar5(struct archive *);

/* То, что видит ядро. */
struct ya_rar;
struct ya_rar *ya_rar_open(const void *data, size_t n);
/* 1 - есть запись, 0 - архив кончился, меньше нуля - ошибка. */
int ya_rar_next(struct ya_rar *, struct archive_entry *);
/* Содержимое записи в out (size байт). 0 - удалось. */
int ya_rar_read(struct ya_rar *, void *out, size_t size);
const char *ya_rar_error(struct ya_rar *);
void ya_rar_close(struct ya_rar *);
#endif
