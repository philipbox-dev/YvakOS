// ЫвакОС - файлы под паролем (см. sealed_file.hpp).
#include "sealed_file.hpp"
#include "fileutil.hpp"
#include "../lib/mutex.hpp"
#include "../lib/string.h"
#include "../net/tls.hpp"

namespace yvak::desk {
namespace {
constexpr const char* FRESH = ".новый";

void freshName(const char* name, char* out, int cap) {
    int n = 0;
    for (const char* p = name; *p && n < cap - 1; ++p) out[n++] = *p;
    for (const char* p = FRESH; *p && n < cap - 1; ++p) out[n++] = *p;
    out[n] = 0;
}
bool derive(const char* pass, SealKey& k) {
    u64 n = sealed::workSize(k.params);
    u8* w = static_cast<u8*>(allocBytes(n));
    k.ready = w && sealed::scrypt(pass, strlen(pass), k.params, w, k.key, sealed::KEY);
    if (w) freeBytes(w);
    return k.ready;
}
SealResult loadOne(fs::Node* f, const char* pass, SealKey& k, u8*& out, u64& len) {
    u64 n = fs::sizeOf(f);
    u8* b = static_cast<u8*>(allocBytes(n + 1));
    if (!b) return SEAL_NOMEM;
    sealed::Params p;
    SealResult r = SEAL_BROKEN;
    if (fs::readAt(f, 0, b, n) == (i64)n && sealed::readParams(b, n, p)) {
        if (pass) { k.params = p; r = derive(pass, k) ? SEAL_OK : SEAL_NOMEM; }
        else r = SEAL_OK;
        if (r == SEAL_OK && !sealed::open(b, n, k.key)) r = SEAL_WRONG;
    }
    if (r != SEAL_OK) { freeBytes(b); if (pass) k.forget(); return r; }
    len = n - sealed::HEAD;
    memmove(b, b + sealed::HEAD, len);
    b[len] = 0;
    out = b;
    return SEAL_OK;
}
}

bool sealNew(const char* pass, SealKey& k) {
    k.params = sealed::Params();
    net::tls::randomBytes(k.params.salt, sealed::SALT);
    return derive(pass, k);
}

bool sealSave(fs::Node* dir, const char* name, u8* buf, u64 len, const SealKey& k) {
    if (!dir || !k.ready) return false;
    u8 nonce[sealed::NONCE];
    net::tls::randomBytes(nonce, sizeof(nonce));
    sealed::seal(buf, len, k.params, k.key, nonce);
    char fresh[256];
    freshName(name, fresh, sizeof(fresh));
    MutexGuard g(fs::treeLock());
    fs::Node* f = fs::createFile(dir, fresh);
    if (!f || !fs::write(f, reinterpret_cast<const char*>(buf), len + sealed::HEAD, false)) return false;
    if (fs::Node* old = fs::find(dir, name)) if (!fs::remove(old)) return false;
    return fs::rename(f, name);
}

bool sealExists(fs::Node* dir, const char* name) {
    char fresh[256];
    freshName(name, fresh, sizeof(fresh));
    MutexGuard g(fs::treeLock());
    return dir && (fs::find(dir, name) || fs::find(dir, fresh));
}
SealResult sealLoad(fs::Node* dir, const char* name, const char* pass, SealKey& k, u8*& out, u64& len) {
    char fresh[256];
    freshName(name, fresh, sizeof(fresh));
    MutexGuard g(fs::treeLock());
    if (!dir) return SEAL_NONE;
    // Свет погас между удалением старого и переименованием: остался только новый.
    fs::Node* f = fs::find(dir, name);
    if (!f) f = fs::find(dir, fresh);
    return f ? loadOne(f, pass, k, out, len) : SEAL_NONE;
}
void freeSecret(void* p, u64 n) { if (!p) return; sealed::wipe(p, n); freeBytes(p); }
}
