// ЫвакОС - разбор ответа clash_api /proxies.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include "vpn/clash_json.hpp"

using namespace yvak::vpn::clash;

static const char* SAMPLE = R"({"proxies":{
 "GLOBAL":{"type":"Fallback","now":"Выбор","all":["Выбор"],"history":[]},
 "Выбор":{"type":"Selector","now":"Авто","all":["Авто","NL"],"history":[]},
 "Авто":{"type":"URLTest","now":"NL","history":[{"time":"2026-11-30T10:00:00Z","delay":250},{"time":"x","delay":120}]},
 "NL":{"type":"VLESS","udp":true,"history":[{"time":"x","delay":120}],"extra":{"a":[1,2,{"b":"c\"}"}]}},
 "🇳🇱 DE":{"type":"Hysteria2","history":[{"time":"x","delay":0}]},
 "direct":{"type":"Direct","history":[]}
}})";

static const Proxy* find(const Proxy* p, int n, const char* name) {
    for (int i = 0; i < n; ++i) if (!strcmp(p[i].name, name)) return &p[i];
    return nullptr;
}

int main() {
    Proxy p[16];
    int n = parseProxies(SAMPLE, (int)strlen(SAMPLE), p, 16);
    assert(n == 6);
    const Proxy* sel = find(p, n, "Выбор");
    assert(sel && std::string(sel->now) == "Авто" && sel->delay == -1);
    const Proxy* au = find(p, n, "Авто");
    assert(au && std::string(au->now) == "NL" && au->delay == 120);
    assert(find(p, n, "NL")->delay == 120);
    const Proxy* de = find(p, n, "\xF0\x9F\x87\xB3\xF0\x9F\x87\xB1 DE");
    assert(de && de->delay == 0);
    assert(parseProxies("{\"x\":1}", 7, p, 16) == -1);
    assert(parseProxies("{\"proxies\":{\"a\":{\"now\":\"b\"", 26, p, 16) == -1);
    assert(parseProxies("not json", 8, p, 16) == -1);
    assert(parseProxies(SAMPLE, (int)strlen(SAMPLE), p, 2) == 2);
    std::puts("vpn clash: OK");
}
