// Теги Ogg: настоящий гимн (Opus) и собранный тут поток, где комментарии рвутся на две
// страницы. Заодно проверяю, что FLAC-путь после выноса общей функции не сломался.
#include "media/media.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace yvak::heap {
void* kmalloc(yvak::u64 n) { return malloc(n ? n : 1); }
void kfree(void* p) { free(p); }
}
using namespace yvak;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

struct Mem : media::Source {
    std::vector<u8> d;
    i64 readAt(u64 off, void* buf, u64 len) override {
        if (off >= d.size()) return 0;
        u64 n = d.size() - off < len ? d.size() - off : len;
        memcpy(buf, d.data() + off, n);
        return (i64)n;
    }
    u64 size() override { return d.size(); }
};

static void le32(std::string& s, u32 v) { for (int i = 0; i < 4; ++i) s += (char)(v >> (8 * i)); }

static std::string comments(const char* head, std::initializer_list<const char*> kv) {
    std::string s = head;
    const char* vendor = "ывак";
    le32(s, (u32)strlen(vendor)); s += vendor;
    le32(s, (u32)kv.size());
    for (const char* e : kv) { le32(s, (u32)strlen(e)); s += e; }
    return s;
}

// Страница Ogg без контрольной суммы: разбору тегов она не нужна.
static void page(std::vector<u8>& out, const std::string& body, bool continues) {
    std::vector<u8> segs;
    size_t left = body.size();
    while (left >= 255) { segs.push_back(255); left -= 255; }
    if (!continues) segs.push_back((u8)left);
    u8 h[27] = { 'O', 'g', 'g', 'S' };
    h[26] = (u8)segs.size();
    out.insert(out.end(), h, h + 27);
    out.insert(out.end(), segs.begin(), segs.end());
    out.insert(out.end(), body.begin(), body.end());
}

int main(int argc, char** argv) {
    // Комментарии на двух страницах: первая кончается сегментом 255 (пакет продолжается).
    {
        std::string pad(300, 'x'), big = "COMMENT=" + pad;
        std::string c = comments("OpusTags", { big.c_str(), "TITLE=Марш", "ARTIST=PbFC", "DATE=2026" });
        Mem m;
        page(m.d, "OpusHead", false);
        page(m.d, c.substr(0, 255), true);
        page(m.d, c.substr(255), false);
        media::Tags t;
        CHECK(media::readTags(&m, "x.opus", t, false));
        CHECK(!strcmp(t.title, "Марш"));
        CHECK(!strcmp(t.artist, "PbFC"));
        CHECK(t.year == 2026);
    }
    // Ogg Vorbis: пакет комментариев начинается с 0x03 "vorbis".
    {
        Mem m;
        page(m.d, "\x01vorbis", false);
        page(m.d, comments("\x03vorbis", { "title=Тишина", "album=Ывак" }), false);
        media::Tags t;
        media::readTags(&m, "y.ogg", t, false);
        CHECK(!strcmp(t.title, "Тишина"));
        CHECK(!strcmp(t.album, "Ывак"));
    }
    // FLAC с одним блоком VORBIS_COMMENT.
    {
        Mem m;
        std::string c = comments("", { "TITLE=Флак", "ARTIST=Кто-то" });
        std::string f = "fLaC";
        f += (char)(0x80 | 4); f += (char)(c.size() >> 16); f += (char)(c.size() >> 8); f += (char)c.size();
        f += c;
        m.d.assign(f.begin(), f.end());
        media::Tags t;
        media::readTags(&m, "z.flac", t, false);
        CHECK(!strcmp(t.title, "Флак"));
        CHECK(!strcmp(t.artist, "Кто-то"));
    }
    // Битый поток: без тегов, имя файла идёт в заголовок.
    {
        Mem m;
        page(m.d, "OpusHead", false);
        m.d.push_back('O');
        media::Tags t;
        media::readTags(&m, "/a/03 - Кто - Что.opus", t, false);
        CHECK(!strcmp(t.title, "Что"));
        CHECK(!strcmp(t.artist, "Кто"));
    }
    // M4A: всё лежит в moov, обложка и длительность тоже. Обрезанный файл не роняет разбор.
    {
        auto box = [](const char* type, const std::string& body) {
            const u32 n = (u32)body.size() + 8;
            std::string s;
            for (int i = 3; i >= 0; --i) s += (char)(n >> (8 * i));
            return s + std::string(type, 4) + body;
        };
        auto item = [&](const char* type, const std::string& v) { return box(type, box("data", std::string(8, '\0') + v)); };
        const std::string mvhd = std::string(12, '\0') + std::string("\0\0\x03\xE8", 4) + std::string("\0\x02\x49\xF0", 4) + std::string(80, '\0');
        const std::string ilst = item("\xA9nam", "Песня") + item("\xA9" "ART", "Певец") + item("\xA9" "alb", "Пластинка") +
                                 item("\xA9" "day", "1987-05-01") + item("trkn", std::string("\0\0\0\x07\0\x0C\0\0", 8)) + item("covr", "картинка");
        const std::string f = box("ftyp", "M4A 0000") + box("mdat", std::string(500, 'z')) +
                              box("moov", box("mvhd", mvhd) + box("udta", box("meta", std::string(4, '\0') + box("hdlr", std::string(25, '\0')) + box("ilst", ilst))));
        Mem m;
        m.d.assign(f.begin(), f.end());
        media::Tags t;
        CHECK(media::readTags(&m, "01 файл.m4a", t, true));
        CHECK(!strcmp(t.title, "Песня") && !strcmp(t.artist, "Певец") && !strcmp(t.album, "Пластинка"));
        CHECK(t.year == 1987 && t.track == 7 && t.durationMs == 150000);
        CHECK(t.coverLen == strlen("картинка") && t.cover && !memcmp(t.cover, "картинка", t.coverLen));
        heap::kfree(t.cover);
        for (size_t cut = 0; cut < f.size(); ++cut) {
            Mem c;
            c.d.assign(f.begin(), f.begin() + (long)cut);
            media::readTags(&c, "x.m4a", t, true);
            if (t.cover) heap::kfree(t.cover);
        }
    }
    // Настоящий гимн из репозитория.
    if (argc > 1) {
        FILE* f = fopen(argv[1], "rb");
        CHECK(f);
        if (f) {
            Mem m; u8 b[65536]; size_t k;
            while ((k = fread(b, 1, sizeof b, f)) > 0) m.d.insert(m.d.end(), b, b + k);
            fclose(f);
            media::Tags t;
            media::readTags(&m, "гимн.opus", t, false);
            CHECK(!strcmp(t.title, "yvak main march"));
            CHECK(!strcmp(t.artist, "PbFC"));
        }
    }
    if (!fails) printf("tags: ok\n");
    return fails ? 1 : 0;
}
