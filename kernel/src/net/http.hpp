// ЫвакОС - HTTP/1.1-клиент (и HTTPS поверх TLS) для wget и браузера.
#pragma once
#include "../types.h"

namespace yvak::net::http {
struct Url {
    bool secure = false;
    char host[256] = {};
    yvak::u16 port = 80;
    char path[2048] = {};
};
bool parseUrl(const char* s, Url& u);

void resolveUrl(const char* base, const char* ref, char* out, int cap);

struct Response {
    int  status = 0;
    char contentType[128] = {};
    char location[2048] = {};
    char finalUrl[2048] = {};
    char error[160] = {};
    char charset[32] = {};
    char header[512] = {};          // значение заголовка Options::wantHeader, если пришёл
    yvak::u8* body = nullptr;
    yvak::u64 len = 0;
    yvak::u64 total = 0;
};

using Progress = bool (*)(void* ctx, yvak::u64 got, yvak::u64 total);

struct Options {
    int maxRedirects = 8;
    yvak::u64 maxBody = 64ull << 20;
    const char* method = "GET";
    const char* postData = nullptr;
    const char* postType = "application/x-www-form-urlencoded";
    const char* accept = "*/*";
    const char* headers = nullptr;   // свои строки "Имя: значение\r\n" (XHR, fetch)
    const char* userAgent = nullptr; // свой User-Agent вместо общего (подписки VPN смотрят на него)
    const char* wantHeader = nullptr; // какой заголовок ответа сохранить в Response::header
    bool noLocal = false;            // запрос от страницы из сети: к 127.0.0.1 нельзя
    bool direct = false;             // мимо VPN (подписка VPN, когда сам VPN не работает)
    bool quiet = false;              // адрес в журнал не писать: частый опрос
    Progress progress = nullptr;
    void* ctx = nullptr;
};

bool get(const char* url, Response& r, const Options& o = Options{});
void free(Response& r);

void cookiesClear();
void setUserAgent(const char* ua);
const char* userAgent();
void cookieString(const char* host, char* out, int cap, bool secure);   // "a=1; b=2" для document.cookie
void cookieSet(const char* host, const char* v, bool secure);
}
