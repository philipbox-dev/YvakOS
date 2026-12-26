// ЫвакОС - разбор подписки VPN и конфиг sing-box.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include "vpn/singbox_conf.hpp"
#include "vpn/userinfo.hpp"
#include <fstream>

using namespace yvak::vpn;

static const char* REALITY =
    "vless://0f3c2b6e-1111-4222-8333-944455556666@nl1.example.net:443?type=tcp&security=reality"
    "&pbk=Rg2c8Tvb2lW6EJauoU1K0GKqX98MVf_R1jWfkT9OYQ4&fp=chrome&sni=www.microsoft.com&sid=6ba85179e30d4fc2&spx=%2F&flow=xtls-rprx-vision"
    "#%F0%9F%87%B3%F0%9F%87%B1%20%D0%9D%D0%B8%D0%B4%D0%B5%D1%80%D0%BB%D0%B0%D0%BD%D0%B4%D1%8B";
static const char* HY2 =
    "hysteria2://p%40ss:word@de.example.net:8443/?sni=de.example.net&obfs=salamander&obfs-password=xyz&insecure=1&mport=20000-30000#DE+hy2";

static bool parse(const char* s, Server& out) { return parseLink(s, s + strlen(s), out); }

static void parsesRealityLink() {
    Server s;
    assert(parse(REALITY, s));
    assert(s.proto == P_VLESS && s.security == S_REALITY && s.transport == T_TCP);
    assert(std::string(s.host) == "nl1.example.net" && s.port == 443);
    assert(std::string(s.secret) == "0f3c2b6e-1111-4222-8333-944455556666");
    assert(std::string(s.publicKey) == "Rg2c8Tvb2lW6EJauoU1K0GKqX98MVf_R1jWfkT9OYQ4" && std::string(s.shortId) == "6ba85179e30d4fc2");
    assert(std::string(s.sni) == "www.microsoft.com" && std::string(s.fingerprint) == "chrome");
    assert(std::string(s.flow) == "xtls-rprx-vision");
    assert(std::string(s.name) == "\xF0\x9F\x87\xB3\xF0\x9F\x87\xB1 Нидерланды");
}

static void parsesHysteria2Link() {
    Server s;
    assert(parse(HY2, s));
    assert(s.proto == P_HY2 && s.port == 8443 && std::string(s.host) == "de.example.net");
    assert(std::string(s.secret) == "p@ss:word");
    assert(std::string(s.obfsPassword) == "xyz" && s.insecure);
    assert(std::string(s.ports) == "20000-30000" && std::string(s.name) == "DE hy2");
    assert(parse("hy2://pw@1.2.3.4:443#x", s) && s.port == 443);
}

static void parsesTransports() {
    Server s;
    assert(parse("vless://u@h:80?type=ws&path=%2Fws%3Fed%3D2048&host=cdn.example#w", s));
    assert(s.transport == T_WS && std::string(s.path) == "/ws?ed=2048" && std::string(s.hostHeader) == "cdn.example");
    assert(s.security == S_NONE);
    assert(parse("vless://u@h:443?type=grpc&serviceName=gun&security=tls&sni=h&alpn=h2#g", s));
    assert(s.transport == T_GRPC && std::string(s.path) == "gun" && s.security == S_TLS && std::string(s.alpn) == "h2");
    assert(!parse("vless://u@h:443?type=xhttp&security=tls#x", s));      // sing-box не умеет
}

static void rejectsBroken() {
    Server s;
    assert(!parse("vless://h:443?security=none", s));             // нет uuid
    assert(!parse("vless://u@h?security=none", s));               // нет порта
    assert(!parse("vless://u@h:99999", s));
    assert(!parse("vless://u@h:443?security=reality&sni=x", s));  // REALITY без ключа
    assert(!parse("vmess://eyJ2IjoiMiJ9", s));
    assert(parse("vless://u@[2001:db8::1]:443?security=none#v6", s) && std::string(s.host) == "2001:db8::1");
}

static void plainSubscription() {
    std::string body = std::string(REALITY) + "\r\n\r\n" + HY2 + "\nvmess://abc\n";
    char scratch[4096];
    Server out[8];
    ParseResult r = parseSubscription(body.data(), (int)body.size(), scratch, sizeof scratch, out, 8);
    assert(r.servers == 2 && r.skipped == 1 && !r.wasBase64);
    assert(out[0].proto == P_VLESS && out[1].proto == P_HY2);
}

static std::string b64(const std::string& in, bool url) {
    const char* t = url ? "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"
                        : "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    unsigned v = 0; int bits = 0;
    for (unsigned char c : in) { v = v << 8 | c; bits += 8; while (bits >= 6) { bits -= 6; o += t[(v >> bits) & 63]; } }
    if (bits) o += t[(v << (6 - bits)) & 63];
    if (!url) while (o.size() % 4) o += '=';
    return o;
}

static void base64Subscription() {
    std::string links = std::string(REALITY) + "\n" + HY2 + "\n";
    char scratch[4096];
    Server out[8];
    for (bool url : { false, true }) {
        std::string body = b64(links, url);
        body.insert(40, "\n");                       // некоторые панели режут строки
        ParseResult r = parseSubscription(body.data(), (int)body.size(), scratch, sizeof scratch, out, 8);
        assert(r.wasBase64 && r.servers == 2 && r.skipped == 0);
        assert(std::string(out[1].obfsPassword) == "xyz");
    }
}

static void nameFallsBackToHost() {
    const char* body = "vless://u@solo.example:443?security=none\n";
    char scratch[256];
    Server out[2];
    ParseResult r = parseSubscription(body, (int)strlen(body), scratch, sizeof scratch, out, 2);
    assert(r.servers == 1 && std::string(out[0].name) == "solo.example");
}

static void capacityIsRespected() {
    std::string body;
    for (int i = 0; i < 5; ++i) body += std::string("vless://u@h") + char('0' + i) + ":443?security=none\n";
    char scratch[512];
    Server out[3];
    ParseResult r = parseSubscription(body.data(), (int)body.size(), scratch, sizeof scratch, out, 3);
    assert(r.servers == 3 && r.skipped == 2);
}

static const char* g_out = nullptr;

static void buildsConfigForBothKinds() {
    std::string body = std::string(REALITY) + "\n" + HY2 + "\n" + REALITY + "\n" +
        "vless://u@w.example:443?type=ws&security=tls&sni=w.example&path=%2Fws%3Fed%3D2048&host=w.example#WS\n" +
        "vless://u@g.example:443?type=grpc&security=tls&serviceName=gun&alpn=h2#gRPC \"q\"\n";
    char scratch[8192];
    Server s[8];
    ParseResult r = parseSubscription(body.data(), (int)body.size(), scratch, sizeof scratch, s, 8);
    assert(r.servers == 5);
    char names[8][STR];
    uniqueNames(s, r.servers, names);
    assert(std::string(names[2]) == std::string(names[0]) + " (2)");
    ConfOptions o;
    o.selected = names[1];
    o.cachePath = "/vpn/cache.db";
    static char conf[65536];
    int len = buildConfig(s, r.servers, names, o, conf, sizeof conf);
    assert(len > 0);
    std::string c(conf, (size_t)len);
    assert(c.find("\"reality\":{\"enabled\":true,\"public_key\":\"Rg2c8Tvb2lW6EJauoU1K0GKqX98MVf_R1jWfkT9OYQ4\"") != std::string::npos);
    assert(c.find("\"server_ports\":[\"20000:30000\"]") != std::string::npos);
    assert(c.find("\"max_early_data\":2048") != std::string::npos);
    assert(c.find("\"path\":\"/ws\"") != std::string::npos);
    assert(c.find("gRPC \\\"q\\\"") != std::string::npos);      // кавычки в имени экранированы
    assert(buildConfig(s, r.servers, names, o, conf, 100) == -1);
    if (g_out) { std::ofstream f(g_out); f << c; }
}

static void reservedNamesAreRenamed() {
    Server s[2];
    const char* a = "vless://u@h:1?security=none#Авто";
    const char* b = "vless://u@h:2?security=none#direct";
    assert(parseLink(a, a + strlen(a), s[0]) && parseLink(b, b + strlen(b), s[1]));
    char names[2][STR];
    uniqueNames(s, 2, names);
    assert(std::string(names[0]) == "Авто (2)" && std::string(names[1]) == "direct (2)");
}

static void parsesUserInfo() {
    UserInfo u = parseUserInfo("upload=1073741824; download=12171161600; total=107374182400; expire=1798675200");
    assert(u.valid && u.used == 1073741824ull + 12171161600ull && u.total == 107374182400ull && u.expire == 1798675200ull);
    char b[64];
    formatTraffic(u, b, sizeof b);
    assert(std::string(b) == "12,3 из 100,0 ГБ");
    UserInfo z = parseUserInfo("upload=0;download=0;total=0");
    formatTraffic(z, b, sizeof b);
    assert(z.valid && std::string(b) == "0,0 ГБ, без лимита");
    assert(!parseUserInfo("").valid && !parseUserInfo("garbage").valid);
}

int main(int argc, char** argv) {
    parsesUserInfo();
    g_out = argc > 1 ? argv[1] : nullptr;
    buildsConfigForBothKinds();
    reservedNamesAreRenamed();
    parsesRealityLink();
    parsesHysteria2Link();
    parsesTransports();
    rejectsBroken();
    plainSubscription();
    base64Subscription();
    nameFallsBackToHost();
    capacityIsRespected();
    std::puts("vpn sub: OK");
}
