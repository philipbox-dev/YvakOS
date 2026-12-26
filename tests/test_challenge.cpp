// ЫвакОС - узнаём капчи Cloudflare и Google, достаём запрос для DuckDuckGo.
#include <cassert>
#include <cstdio>
#include <cstring>
#include "web/challenge.hpp"

using namespace yvak::web;

static Challenge kind(const char* url, const char* body) { return challengeKind(url, body, strlen(body)); }

static void cloudflareChallengeIsRecognized() {
    assert(kind("https://example.org/", "<title>Just a moment...</title><script>window._cf_chl_opt={cvId:'3'}</script>") == CH_CLOUDFLARE);
}

static void blockAndOtherBotWalls() {
    assert(kind("https://a/", "<div id=cf-wrapper><div id=\"cf-error-details\"><h1>Sorry, you have been blocked</h1>") == CH_CLOUDFLARE_BLOCK);
    // Страница ошибки Cloudflare без блокировки (например 522) не наша забота.
    assert(kind("https://a/", "<div id=\"cf-error-details\">Connection timed out</div>") == CH_NONE);
    assert(kind("https://www.g2.com/", "<script>var dd={'host':'geo.captcha-delivery.com'}</script>") == CH_BOTWALL);
}

static void ordinaryCloudflareSiteIsNotChallenge() {
    // Обычная страница за Cloudflare тоже тянет скрипт challenge-platform, это не капча.
    assert(kind("https://discord.com/", "<title>Discord</title><script src=\"/cdn-cgi/challenge-platform/scripts/jsd/main.js\"></script>") == CH_NONE);
}

static void googleSorryAndEnableJs() {
    assert(kind("https://www.google.com/sorry/index?continue=x", "<div class=g-recaptcha>") == CH_GOOGLE_SORRY);
    assert(kind("https://www.google.ru/search?q=a", "<a href=\"/httpservice/retry/enablejs?sei=1\">") == CH_GOOGLE_JS);
    assert(kind("https://www.google.com/", "<title>Google</title>") == CH_NONE);
    // Чужой сайт со словом enablejs Google-страницей не считается.
    assert(kind("https://blog.example/", "/httpservice/retry/enablejs") == CH_NONE);
}

static void bodyWithoutTerminatorIsBounded() {
    const char body[] = { '_', 'c', 'f', '_', 'c', 'h' };   // обрывается до "_cf_chl_opt"
    assert(challengeKind("https://a/", body, sizeof(body)) == CH_NONE);
}

static void queryFromPlainSearch() {
    char q[256];
    assert(searchQuery("https://www.google.com/search?q=%D1%8B%D0%B2%D0%B0%D0%BA+os&hl=ru", q, sizeof(q)));
    assert(!strcmp(q, "\xD1\x8B\xD0\xB2\xD0\xB0\xD0\xBA os"));
    assert(searchQuery("https://yandex.ru/search/?lr=1&text=kot", q, sizeof(q)) && !strcmp(q, "kot"));
}

static void queryFromSorryContinue() {
    char q[256];
    assert(searchQuery("https://www.google.com/sorry/index?continue=https://www.google.com/search%3Fq%3Dyvak%2Bos%26hl%3Dru&q=EgQ", q, sizeof(q)));
    assert(!strcmp(q, "yvak os"));
}

static void noQuery() {
    char q[16];
    assert(!searchQuery("https://example.org/page?x=1", q, sizeof(q)));
    assert(!searchQuery("https://example.org/?q=", q, sizeof(q)));
    assert(searchQuery("https://a/?q=abcdefghijklmnopqrstuvwxyz", q, sizeof(q)) && strlen(q) == 15);
}

int main() {
    cloudflareChallengeIsRecognized();
    ordinaryCloudflareSiteIsNotChallenge();
    blockAndOtherBotWalls();
    googleSorryAndEnableJs();
    bodyWithoutTerminatorIsBounded();
    queryFromPlainSearch();
    queryFromSorryContinue();
    noQuery();
    puts("test_challenge: ok");
    return 0;
}
