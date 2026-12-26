// Радиоточка: список станций, заголовки Icecast, вырезание названий песен из потока.
#include "desk/radio_parse.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
using namespace yvak;
using namespace yvak::desk::radio;
int main() {
    static Station s[4];
    const char* t = "# заметка | http://x\nМаяк | http://a/b \r\nбез адреса\nПлохая | ftp://x\n | http://y\nДжаз|https://j\nТри | http://3\nЧетыре | http://4\nПять | http://5";
    assert(parseStations(t, (int)strlen(t), s, 4) == 4);
    assert(!strcmp(s[0].name, "Маяк") && !strcmp(s[0].url, "http://a/b") && !strcmp(s[1].name, "Джаз"));
    std::string longName(60, 'x'); longName = std::string(46, 'x') + "ЯЯЯ | http://q";
    assert(parseStations(longName.c_str(), (int)longName.size(), s, 1) == 1 && strlen(s[0].name) == 46);
    Head h;
    for (const char* l : { "ICY 200 OK", "ICY-MetaInt:8", "icy-br: 192, 192", "Content-Type: audio/mpeg" }) parseHead(l, h);
    assert(h.status == 200 && h.metaInt == 8 && h.kbps == 192 && h.mp3);
    Head r; parseHead("HTTP/1.1 302 Found", r); parseHead("Location: http://z/", r); parseHead("content-type: audio/aacp", r);
    assert(r.status == 302 && !strcmp(r.location, "http://z/") && !r.mp3);
    // 8 байт звука, название в 32 байта, 8 байт, пустое название, 8 байт. Любыми кусками.
    std::string meta = "StreamTitle='It's Мы';StreamUrl"; meta.resize(48, 0);
    std::string in = "AAAAAAAA" + std::string(1, 3) + meta + "BBBBBBBB" + std::string(1, 0) + "CCCCCCCC" + std::string(1, 0) + "DD";
    for (int step = 1; step < 70; ++step) {
        static Demux d; d.reset(8);
        std::string out;
        for (size_t i = 0; i < in.size(); i += step)
            d.feed((const u8*)in.data() + i, (int)std::min<size_t>(step, in.size() - i), [&](const u8* p, int n) { out.append((const char*)p, n); });
        assert(out == "AAAAAAAABBBBBBBBCCCCCCCCDD" && d.fresh && !strcmp(d.title, "It's Мы"));
    }
    static Demux d; d.reset(0);
    int got = 0; d.feed((const u8*)"xyz", 3, [&](const u8*, int n) { got += n; }); assert(got == 3);
    puts("test_radio: ok");
}
