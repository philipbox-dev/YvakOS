#include "net/wpa.hpp"
#include <cstdio>
#include <cstring>
#include <cstdlib>
using namespace yvak::net::wpa;
static void hex(const char* tag, const u8* p, int n) { printf("%s ", tag); for (int i = 0; i < n; ++i) printf("%02x", p[i]); printf("\n"); }
static int unhex(const char* s, u8* o) { int n = 0; while (s[0] && s[1]) { unsigned v; sscanf(s, "%2x", &v); o[n++] = (u8)v; s += 2; } return n; }
int main(int argc, char** argv) {
    u8 p[32]; pmk(argv[1], (const u8*)argv[2], (int)strlen(argv[2]), p); hex("PMK", p, 32);
    u8 aa[6], spa[6], sn[32]; unhex(argv[3], aa); unhex(argv[4], spa); unhex(argv[5], sn);
    Handshake h; start(h, p, aa, spa, sn, 4);
    static u8 f[2048], out[2048];
    int n = unhex(argv[6], f);
    int r = onEapol(h, f, n, out, sizeof out);
    if (r < 0) { printf("ERR %s\n", h.err); return 1; }
    hex("M2", out, r);
    hex("PTK", h.ptk, 48);
    if (argc > 7) {
        n = unhex(argv[7], f);
        r = onEapol(h, f, n, out, sizeof out);
        if (r < 0) { printf("ERR %s\n", h.err); return 1; }
        hex("M4", out, r);
        hex("GTK", h.gtk, h.gtkLen);
        printf("IDX %d INST %d %d\n", h.gtkIdx, h.installPtk, h.installGtk);
    }

    u8 kek[16], c[24], o[16]; unhex("000102030405060708090A0B0C0D0E0F", kek); unhex("1FA68B0A8112B447AEF34BD8FB5A7B829D3E862371D2CFE5", c);
    printf("UNWRAP %d ", aesUnwrap(kek, 16, c, 24, o)); hex("", o, 16);
    return 0;
}
