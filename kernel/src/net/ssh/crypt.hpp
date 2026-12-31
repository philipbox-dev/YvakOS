// ЫвакОС - SSH: шифры пакетов, хеши, подписи.
#pragma once
#include "bytes.hpp"

namespace yvak::net::ssh {
constexpr int HASH = 32, TAG_CHACHA = 16, TAG_HMAC = 32;

void sha256(const void* d, u64 n, u8 out[HASH]);
void poly1305(const u8 key[32], const u8* d, u64 n, u8 tag[16]);

enum class Cipher : u8 { NONE, CHACHA, AES128, AES256 };
constexpr const char* CIPHERS = "chacha20-poly1305@openssh.com,aes256-ctr,aes128-ctr";
constexpr const char* MACS = "hmac-sha2-256-etm@openssh.com,hmac-sha2-256";

inline int keyBytes(Cipher c) { return c == Cipher::CHACHA ? 64 : c == Cipher::AES256 ? 32 : c == Cipher::AES128 ? 16 : 0; }

// Одно направление соединения.
struct Direction {
    Cipher cipher = Cipher::NONE;
    bool etm = false;                             // метка поверх шифра, длина открыта
    u8 key[64] = {}, mac[32] = {}, iv[16] = {};
    u32 seq = 0;
    u64 bytes = 0, packets = 0;                   // с последней смены ключей
    ~Direction() { wipe(key, sizeof(key)); wipe(mac, sizeof(mac)); }

    int block() const { return cipher == Cipher::AES128 || cipher == Cipher::AES256 ? 16 : 8; }
    int tag() const { return cipher == Cipher::NONE ? 0 : cipher == Cipher::CHACHA ? TAG_CHACHA : TAG_HMAC; }
    bool lengthOutside() const { return cipher == Cipher::CHACHA || (cipher != Cipher::NONE && etm); }

    // pkt - длина (4 байта) и тело n байт, за ними место под метку.
    void seal(u8* pkt, u64 n);
    // Сколько байт нужно, чтобы узнать длину; сама длина. pkt не меняется, кроме обычного
    // AES-CTR с HMAC: там первый блок расшифровывается на месте.
    int  headBytes() const { return cipher != Cipher::NONE && !lengthOutside() ? 16 : 4; }
    u32  length(u8* pkt);
    bool open(u8* pkt, u64 n);                    // false - метка не сошлась
private:
    void aes(u8* d, u64 n);
    void hmac(const u8* d, u64 n, u8 out[32]) const;
};

// X25519. false - чужой ключ плохой (общий секрет из нулей).
void dhPublic(u8 pub[32], const u8 secret[32]);
bool dhShared(u8 out[32], const u8 secret[32], const u8 peer[32]);

// Ed25519. secret: 32 байта зерна и 32 байта открытого ключа, как в файле OpenSSH.
void edKeypair(u8 pub[32], u8 secret[64]);
bool edSign(u8 sig[64], const void* d, u64 n, const u8 secret[64]);
bool edVerify(const u8 sig[64], const void* d, u64 n, const u8 pub[32]);

constexpr const char* SIG_ALGS = "ssh-ed25519,ecdsa-sha2-nistp256,rsa-sha2-512,rsa-sha2-256";
// Подпись sig (строка с именем алгоритма внутри) под данными d ключом key в виде SSH.
// alg - алгоритм, о котором договорились: другой не принимаем.
bool verify(Span key, Span alg, Span sig, const void* d, u64 n);
// Какой ключ внутри: "ssh-ed25519", "ssh-rsa"... false - не разобрать или не умеем.
bool keyKind(Span key, char* out, int cap);
// Есть ли имя в списке через запятую.
bool inList(Span list, Span name);
}
