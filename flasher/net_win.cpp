#include "net.hpp"
#include "wide.hpp"
#include <winhttp.h>
#include <vector>

namespace net {
namespace {
struct Net {
    HINTERNET h;
    ~Net() { if (h) WinHttpCloseHandle(h); }
};
constexpr int WAIT_MS = 20000;
}
bool get(const std::string& url, uint64_t from, Reply& reply, const std::function<bool(const void*, size_t)>& sink) {
    std::wstring u = wide(url);
    URL_COMPONENTS c{};
    wchar_t host[256], path[2048];
    c.dwStructSize = sizeof c;
    c.lpszHostName = host; c.dwHostNameLength = 256; c.lpszUrlPath = path; c.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(u.c_str(), 0, 0, &c)) return false;
    Net s{ WinHttpOpen(L"YvakFlasher/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0) };
    if (!s.h) s.h = WinHttpOpen(L"YvakFlasher/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
    if (!s.h) return false;
    WinHttpSetTimeouts(s.h, WAIT_MS, WAIT_MS, WAIT_MS, WAIT_MS);
    Net k{ WinHttpConnect(s.h, host, c.nPort, 0) };
    if (!k.h) return false;
    Net r{ WinHttpOpenRequest(k.h, L"GET", path, nullptr, nullptr, nullptr, c.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) };
    if (!r.h) return false;
    std::wstring range = from ? L"Range: bytes=" + std::to_wstring(from) + L"-" : L"";
    if (!WinHttpSendRequest(r.h, from ? range.c_str() : nullptr, from ? DWORD(-1) : 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(r.h, nullptr)) return false;
    DWORD status = 0, n = sizeof status;
    WinHttpQueryHeaders(r.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &n, nullptr);
    wchar_t len[32]; n = sizeof len;
    reply.status = int(status);
    if (WinHttpQueryHeaders(r.h, WINHTTP_QUERY_CONTENT_LENGTH, nullptr, len, &n, nullptr)) reply.length = _wcstoui64(len, nullptr, 10);
    std::vector<char> b(256 << 10);
    for (uint64_t got = 0;;) {
        if (!WinHttpReadData(r.h, b.data(), DWORD(b.size()), &n)) return false;
        if (!n) return !reply.length || got == reply.length;
        got += n;
        if (!sink(b.data(), n)) return false;
    }
}
}
