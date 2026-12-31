// ЫвакОС - SSH: файлы ключей в виде OpenSSH: id_ed25519, known_hosts, authorized_keys.
#pragma once
#include "session.hpp"

namespace yvak::net::ssh {
constexpr int PUBLIC_LINE = 200, FINGERPRINT = 56;

void base64(const void* d, u64 n, Buf& out);
bool unbase64(const char* s, u64 n, Buf& out);

// "ssh-ed25519 AAAA... подпись"
void publicLine(const Key& k, char out[PUBLIC_LINE]);
// "SHA256:..." - то же, что показывает ssh-keygen -l.
void fingerprint(Span key, char out[FINGERPRINT]);

enum class KeyRead { OK, BROKEN, LOCKED, OTHER };     // LOCKED - под паролем, OTHER - не Ed25519
KeyRead readPrivate(const char* text, u64 n, Key& k);
void writePrivate(const Key& k, Buf& out);

enum class Known { NEW, SAME, CHANGED, REVOKED };
// host - имя или адрес, для чужого порта сам добавит [имя]:порт. kind получает вид ключа,
// который уже записан (или ""), чтобы попросить у сервера именно его.
Known knownHost(const char* text, u64 n, const char* host, int port, Span key, char* kind, int cap);
void  knownLine(const char* host, int port, Span key, Buf& out);

// Есть ли ключ в authorized_keys. Строки с ограничениями (command=, from= и другие) не
// принимаем: выполнять ограничения не умеем, а пустить без них нельзя.
bool authorized(const char* text, u64 n, Span key);
int  authorizedCount(const char* text, u64 n);
}
