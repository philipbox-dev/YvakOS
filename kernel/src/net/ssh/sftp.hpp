// ЫвакОС - SFTP версии 3 (draft-ietf-secsh-filexfer-02): им же пользуются scp и файловые
// менеджеры. Без сети и без ядра: файлы дают через Files.
#pragma once
#include "bytes.hpp"

namespace yvak::net::ssh::sftp {
enum Status : u32 { S_OK, S_EOF, S_NO_FILE, S_DENIED, S_FAILURE, S_BAD, S_UNSUPPORTED = 8 };
enum Flags : u32 { F_READ = 1, F_WRITE = 2, F_APPEND = 4, F_CREATE = 8, F_TRUNC = 16, F_EXCL = 32 };
constexpr u32 PACKET_MAX = 256 * 1024, READ_MAX = 128 * 1024;
constexpr int PATH = 1024;

struct Attr { u64 size = 0; u32 mode = 0, uid = 0, gid = 0, mtime = 0; bool dir = false; };   // mtime от 1970

// Папка и файлы сервера. Пути полные, без .. и лишних черт.
struct Files {
    virtual ~Files() = default;
    virtual const char* home() = 0;
    virtual Status stat(const char* path, Attr& a) = 0;
    virtual Status open(const char* path, u32 flags, int& h) = 0;       // h от 0
    virtual Status read(int h, u64 off, u8* to, u32 want, u32& got) = 0;   // S_EOF в конце
    virtual Status write(int h, u64 off, const u8* d, u32 n) = 0;
    virtual Status close(int h) = 0;
    virtual Status handleStat(int h, Attr& a) = 0;
    virtual Status openDir(const char* path, int& h) = 0;
    virtual Status next(int h, char* name, int cap, Attr& a) = 0;       // S_EOF в конце
    virtual Status remove(const char* path, bool dir) = 0;
    virtual Status mkdir(const char* path) = 0;
    virtual Status rename(const char* from, const char* to, bool over) = 0;
    virtual Status chmod(const char* path, u32 mode) = 0;
};

// Полный путь: относительный считается от home, "." и ".." раскрыты. false - не влез.
bool fullPath(const char* home, const char* path, char out[PATH]);

class Service {
public:
    explicit Service(Files& f) : f_(f) {}
    Buf out;
    bool feed(const void* d, u64 n);              // false - собеседник говорит не то
    // Есть непрочитанные запросы: вызвать feed(nullptr, 0), когда out разгрузится.
    bool waiting() const { return in_.size() >= 4 && in_.size() - 4 >= rd32(in_.p()); }
private:
    Files& f_;
    Buf in_;
    void one(Reader r);
    void status(u32 id, Status s);
    void attrs(u32 id, const Attr& a);
    void names(Buf& b, const char* name, const Attr& a);
    void list(u32 id, int h);
};

// ---- клиент: по одному файлу, запросы пачкой ----
struct Pipe {
    virtual ~Pipe() = default;
    virtual bool send(const Buf& b) = 0;          // отправить целиком
    virtual bool wait(Buf& in) = 0;               // дождаться новых байт. false - обрыв или отмена
    virtual void progress(u64 done, u64 total) { (void)done; (void)total; }
};
class Remote {
public:
    explicit Remote(Pipe& p) : p_(p) {}
    const char* error() const { return error_; }
    bool hello();
    bool stat(const char* path, Attr& a, bool quiet = false);
    // source и sink: false - ошибка на нашей стороне, текст в localError.
    using Sink = bool (*)(void* ctx, u64 off, const u8* d, u64 n);
    using Source = i64 (*)(void* ctx, u64 off, u8* d, u64 n);
    bool get(const char* path, Sink sink, void* ctx);
    bool put(const char* path, u64 size, u32 mode, Source source, void* ctx);
    bool mkdir(const char* path);                 // уже есть - тоже хорошо
    using Each = bool (*)(void* ctx, const char* name, const Attr& a);
    bool list(const char* path, Each each, void* ctx);
private:
    Pipe& p_;
    Buf in_;
    u32 id_ = 0;
    char error_[200] = {};
    bool reply(u8& type, u32& id, Buf& body);
    bool failed(const char* what);
    bool statusOk(u8 type, Buf& body, const char* path);
    bool openHandle(u8 op, const char* path, u32 flags, u32 mode, Buf& handle);
    void closeHandle(const Buf& handle, bool* ok);
};
}
