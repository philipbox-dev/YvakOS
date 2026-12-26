// ЫвакОС - WPA2-PSK (802.11i): ключи и четырёхстороннее рукопожатие EAPOL.

#pragma once
#include "../types.h"

namespace yvak::net::wpa {
using yvak::u8;
using yvak::u16;
using yvak::u32;
using yvak::u64;

void pmk(const char* pass, const u8* ssid, int ssidLen, u8 out[32]);

void prf(const u8* key, int klen, const char* label, const u8* data, int dlen, u8* out, int outLen);

bool aesUnwrap(const u8* kek, int kekLen, const u8* in, int inLen, u8* out);

void micSha1(const u8 kck[16], const u8* data, int len, u8 mic[16]);

int rsnIe(u8* out, u8 groupCipher);

enum State { S_IDLE, S_WAIT_M1, S_WAIT_M3, S_DONE, S_FAILED };

struct Handshake {
    int state = S_IDLE;
    u8 pmk[32];
    u8 aa[6], spa[6];
    u8 anonce[32], snonce[32];
    u8 ptk[48];
    bool havePtk = false;
    u64 replay = 0;
    bool replaySet = false;
    u8 ie[64]; int ieLen = 0;
    u8 gtk[32]; int gtkLen = 0; int gtkIdx = 0;
    bool installPtk = false;
    bool installGtk = false;
    char err[96] = {};
};

void start(Handshake& h, const u8 pmk[32], const u8 aa[6], const u8 spa[6], const u8 snonce[32], u8 groupCipher);

int onEapol(Handshake& h, const u8* frame, int len, u8* out, int cap);
}
