#include "net.hpp"
#include <curl/curl.h>
#include <dlfcn.h>

// libcurl есть почти везде, но версии разные, поэтому беру её на ходу, а не при сборке.
namespace net {
namespace {
struct Curl {
    decltype(&curl_easy_init) init = nullptr;
    decltype(&curl_easy_setopt) opt = nullptr;
    decltype(&curl_easy_perform) run = nullptr;
    decltype(&curl_easy_getinfo) info = nullptr;
    decltype(&curl_easy_cleanup) end = nullptr;
    Curl() {
        void* h = nullptr;
        for (const char* n : { "libcurl.so.4", "libcurl-gnutls.so.4", "libcurl.so" }) if ((h = dlopen(n, RTLD_NOW))) break;
        if (!h) return;
        auto load = [&](auto& f, const char* n) { f = reinterpret_cast<std::decay_t<decltype(f)>>(dlsym(h, n)); return f != nullptr; };
        if (!load(init, "curl_easy_init") || !load(opt, "curl_easy_setopt") || !load(run, "curl_easy_perform") || !load(info, "curl_easy_getinfo") || !load(end, "curl_easy_cleanup")) init = nullptr;
    }
};
struct Pass { Reply* reply; const std::function<bool(const void*, size_t)>* sink; CURL* c; Curl* api; bool first = true; };
size_t onData(char* p, size_t a, size_t b, void* ctx) {
    Pass* s = static_cast<Pass*>(ctx);
    if (s->first) {
        long code = 0; curl_off_t len = 0;
        s->api->info(s->c, CURLINFO_RESPONSE_CODE, &code);
        s->api->info(s->c, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &len);
        s->reply->status = int(code); s->reply->length = len > 0 ? uint64_t(len) : 0;
        s->first = false;
    }
    return (*s->sink)(p, a * b) ? a * b : 0;
}
constexpr long WAIT_S = 20;
}
bool get(const std::string& url, uint64_t from, Reply& reply, const std::function<bool(const void*, size_t)>& sink) {
    static Curl api;
    if (!api.init) return false;
    CURL* c = api.init();
    Pass pass{ &reply, &sink, c, &api };
    api.opt(c, CURLOPT_URL, url.c_str());
    api.opt(c, CURLOPT_USERAGENT, "YvakFlasher/1.0");
    api.opt(c, CURLOPT_FOLLOWLOCATION, 1L);
    api.opt(c, CURLOPT_NOSIGNAL, 1L);
    api.opt(c, CURLOPT_CONNECTTIMEOUT, WAIT_S);
    api.opt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
    api.opt(c, CURLOPT_LOW_SPEED_TIME, WAIT_S);
    api.opt(c, CURLOPT_WRITEFUNCTION, onData);
    api.opt(c, CURLOPT_WRITEDATA, &pass);
    if (from) api.opt(c, CURLOPT_RESUME_FROM_LARGE, curl_off_t(from));
    bool ok = api.run(c) == CURLE_OK;
    long code = 0;
    api.info(c, CURLINFO_RESPONSE_CODE, &code);
    reply.status = int(code);
    api.end(c);
    return ok;
}
}
