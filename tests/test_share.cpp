// Передача на телефон: разбор запросов, имена файлов, QR.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "desk/share_http.hpp"
extern "C" {
#include "../kernel/third_party/qrcodegen/qrcodegen.h"
}
using namespace yvak::desk::share;
static int fails = 0;
#define OK(c) do { if (!(c)) { printf("ПРОВАЛ %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static const char* T = "abcdefghij0123456789";
static Request P(const std::string& s) { return parse(s.data(), (int)s.size(), T); }
static std::string name(const std::string& s, int cap = 256) { std::string o((size_t)cap, 0); fileName(s.data(), s.data() + s.size(), o.data(), cap); return o.c_str(); }

int main() {
    std::string g = std::string("GET /") + T, h = " HTTP/1.1\r\nHost: x\r\n\r\n";
    OK(P(g + h).what == W_PAGE && P(g + "/" + h).what == W_PAGE && P(g + "/state" + h).what == W_STATE);
    OK(P(g + "/f/12" + h).what == W_FILE && P(g + "/f/12" + h).file == 12);
    for (const char* bad : { "/f/", "/f/1x", "/f/99999", "/f/-1", "/../f/1", "/x", "x" }) OK(P(g + bad + h).what == W_BAD);
    OK(P("GET /abcdefghij0123456788/" + h).what == W_BAD && P("GET /" + h).what == W_BAD && P("GET /abc").what == W_BAD && P("").what == W_BAD);
    std::string none(TOKEN_LEN, 0); OK(parse((std::string("GET /") + none).data(), 25, none.data()).what == W_BAD);
    std::string up = std::string("POST /") + T + "/up?name=%D0%A4%D0%BE%D1%82%D0%BE%201.jpg HTTP/1.1\r\nHost: x\r\nContent-LENGTH: 1048576\r\n\r\n";
    Request r = P(up); OK(r.what == W_UPLOAD && r.length == 1048576 && !strcmp(r.name, "Фото 1.jpg"));
    OK(P(std::string("POST /") + T + "/up?name=a HTTP/1.1\r\n\r\n").what == W_BAD);
    OK(P(std::string("POST /") + T + "/up?name=a HTTP/1.1\r\nContent-Length: 12z\r\n\r\n").what == W_BAD);
    OK(name("..%2F..%2Fetc%2Fpasswd") == "_.._etc_passwd" && name("%00a%0A") == "_a_" && name("...") == "" && name("a.txt. ") == "a.txt" && name("%zz") == "%zz");
    OK(name("%D0%A4%D0%A4", 4) == "Ф" && name("ab%D0") == "ab");
    OK(headEnd(up.data(), (int)up.size()) == (int)up.size() && !headEnd(up.data(), (int)up.size() - 1));
    char o[64]; percentName("Ф 1\"\r\n.jpg", o, sizeof o); OK(!strcmp(o, "%D0%A4%201%22%0D%0A.jpg"));
    for (int i = 0; i < 20000; ++i) { std::string s = up; for (int k = 0; k < 3; ++k) s[(size_t)rand() % s.size()] = (char)rand(); s.resize((size_t)rand() % s.size()); s.shrink_to_fit(); P(s); headEnd(s.data(), (int)s.size()); }

    uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(10)], tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(10)];
    OK(qrcodegen_encodeText("http://192.168.100.200:8088/abcdefghij0123456789", tmp, qr, qrcodegen_Ecc_MEDIUM, 1, 10, qrcodegen_Mask_AUTO, true));
    int n = qrcodegen_getSize(qr); OK(n >= 29 && n <= 37);
    OK(qrcodegen_getModule(qr, 0, 0) && !qrcodegen_getModule(qr, 1, 1) && qrcodegen_getModule(qr, 3, 3) && qrcodegen_getModule(qr, n - 1, 0) && !qrcodegen_getModule(qr, 7, 7));
    if (fails) return 1;
    printf("share: ok\n");
}
