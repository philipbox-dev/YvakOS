#include "net.hpp"
namespace net {
std::string text(const std::string& url) {
    std::string s;
    Reply r;
    bool ok = get(url, 0, r, [&](const void* p, size_t n) { s.append(static_cast<const char*>(p), n); return s.size() <= TEXT_MAX; });
    return ok && r.status == 200 ? s : "";
}
}
