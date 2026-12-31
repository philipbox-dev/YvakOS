#include "core.hpp"
#include "fs/mkexfat.hpp"
#include "lang.hpp"
#include "sha256.hpp"
#include "update/sign.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <random>

namespace flash {
namespace {
using namespace yvak::update;
using Bytes = std::vector<uint8_t>;

constexpr uint64_t MB = 1 << 20;
constexpr uint64_t ESP_FIRST = 2048;                    // как в make usb: система ждёт ту же разметку
constexpr uint64_t ESP_MIN = 1024 * MB / SECTOR, ESP_ROOM = 512 * MB / SECTOR;   // место под вторую версию при обновлении
constexpr uint64_t SNAPSHOT_COUNT = 175 * MB / SECTOR;
constexpr uint64_t DATA_MIN = 1024 * MB / SECTOR;
constexpr uint64_t STAGE2_FIRST = 34;
constexpr uint32_t GPT_ENTRIES = 128, GPT_ENTRY = 128, GPT_SECTORS = GPT_ENTRIES * GPT_ENTRY / SECTOR;
constexpr size_t STEP = MB;
constexpr size_t LIST_BLOCK = 2048, LIST_MAX = MB;

void w16(uint8_t* p, uint32_t v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); }
void w32(uint8_t* p, uint32_t v) { w16(p, v); w16(p + 2, v >> 16); }
void w64(uint8_t* p, uint64_t v) { w32(p, uint32_t(v)); w32(p + 4, uint32_t(v >> 32)); }
uint32_t r32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }
uint64_t r64(const uint8_t* p) { return r32(p) | uint64_t(r32(p + 4)) << 32; }

uint32_t crc32(const uint8_t* p, size_t n) {
    uint32_t c = ~0u;
    while (n--) { c ^= *p++; for (int i = 0; i < 8; ++i) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0); }
    return ~c;
}

struct FileReader : Reader {
    FILE* f; uint64_t n = 0;
    explicit FileReader(const std::string& path) : f(openUtf8(path)) {
        if (!f) throw Error(L("Файл не открылся: ", "Cannot open the file: ") + path);
        seek(0, SEEK_END);
#ifdef _WIN32
        n = uint64_t(_ftelli64(f));
#else
        n = uint64_t(ftello(f));
#endif
    }
    ~FileReader() override { fclose(f); }
    static FILE* openUtf8(const std::string& path);
    void seek(int64_t off, int from) {
#ifdef _WIN32
        _fseeki64(f, off, from);
#else
        fseeko(f, off, from);
#endif
    }
    uint64_t size() const override { return n; }
    void read(uint64_t off, void* out, size_t len) override {
        seek(int64_t(off), SEEK_SET);
        if (fread(out, 1, len, f) != len) throw Error(L("Образ не читается до конца, скачайте его ещё раз", "The image cannot be read to the end, download it again"));
    }
};
#ifdef _WIN32
extern "C" __declspec(dllimport) int __stdcall MultiByteToWideChar(unsigned, unsigned long, const char*, int, wchar_t*, int);
FILE* FileReader::openUtf8(const std::string& path) {
    wchar_t w[1024];
    return MultiByteToWideChar(65001, 0, path.c_str(), -1, w, 1024) ? _wfopen(w, L"rb") : nullptr;
}
#else
FILE* FileReader::openUtf8(const std::string& path) { return fopen(path.c_str(), "rb"); }
#endif

// ---- раздел EFI: FAT32, файлы подряд одним куском ----
struct Node {
    std::string name;
    std::map<std::string, Node> kids;                   // папка
    bool dir = false;
    const Item* item = nullptr;                         // файл из образа
    Bytes text;                                         // или свой текст
    uint64_t size() const { return item ? item->size : text.size(); }
    uint32_t cluster = 0, clusters = 0;
};
Node& put(Node& root, const std::string& path) {
    Node* n = &root;
    for (size_t at = 0; at < path.size();) {
        size_t e = path.find('/', at);
        std::string part = path.substr(at, e == std::string::npos ? e : e - at);
        n->dir = true;
        n = &n->kids[part];
        n->name = part;
        at = e == std::string::npos ? path.size() : e + 1;
    }
    return *n;
}

class Fat32 {
    static constexpr uint32_t SPC = 8, RESERVED = 32, CLUSTER = SPC * SECTOR, ENTRY = 32;
    uint64_t sectors, first;
    uint32_t fatSectors = 0, clusters = 0, next = 2, serial = 0, names = 0;
    Bytes fat;

    // Короткое имя, если настоящее в него ложится; иначе условное, рядом всегда длинное.
    static bool isShort(const std::string& n, bool anyCase) {
        size_t dot = n.find('.');
        std::string a = n.substr(0, dot), b = dot == std::string::npos ? "" : n.substr(dot + 1);
        if (a.empty() || a.size() > 8 || b.size() > 3 || b.find('.') != std::string::npos) return false;
        return std::all_of(n.begin(), n.end(), [&](char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_' || (anyCase && c >= 'a' && c <= 'z'); });
    }
    static uint32_t longEntries(const std::string& n) { return isShort(n, false) ? 0 : uint32_t(n.size() + 12) / 13; }
    static uint32_t entries(const Node& n) { return 1 + longEntries(n.name); }

    void place(Node& n) {
        uint64_t bytes = n.size();
        if (n.dir) {
            uint32_t count = 3;                                        // "." и "..", у корня метка, и нулевая в конце
            for (auto& k : n.kids) count += entries(k.second);
            bytes = uint64_t(count) * ENTRY;
        }
        n.clusters = uint32_t((bytes + CLUSTER - 1) / CLUSTER);
        if (next + n.clusters > clusters + 2) throw Error(L("Система не помещается на загрузочный раздел", "The system does not fit on the boot partition"));
        n.cluster = n.clusters ? next : 0;
        for (uint32_t i = 0; i < n.clusters; ++i) w32(&fat[(next + i) * 4], i + 1 == n.clusters ? 0x0FFFFFFF : next + i + 1);
        next += n.clusters;
        for (auto& k : n.kids) place(k.second);
    }
    void addEntry(uint8_t*& p, const Node& n) {
        uint8_t s[11];
        memset(s, ' ', 11);
        std::string shown = n.name;
        if (!isShort(shown, true)) {
            size_t dot = shown.rfind('.');
            std::string ext = dot == std::string::npos ? "" : shown.substr(dot, 4);
            char b[16]; snprintf(b, sizeof b, "Y%07u", ++names % 10000000);
            shown = b + ext;
        }
        size_t dot = shown.find('.');
        for (size_t i = 0; i < std::min(dot, shown.size()); ++i) s[i] = uint8_t(toupper(shown[i]));
        if (dot != std::string::npos) for (size_t i = dot + 1; i < shown.size(); ++i) s[8 + i - dot - 1] = uint8_t(toupper(shown[i]));
        uint8_t sum = 0;
        for (uint8_t c : s) sum = uint8_t((sum >> 1 | sum << 7) + c);
        uint32_t k = longEntries(n.name);
        for (uint32_t i = k; i-- > 0; p += ENTRY) {
            memset(p, 0xFF, ENTRY);
            p[0] = uint8_t((i + 1) | (i + 1 == k ? 0x40 : 0)); p[11] = 0x0F; p[12] = 0; p[13] = sum; w16(p + 26, 0);
            static const uint8_t AT[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
            for (uint32_t j = 0; j < 13; ++j) {
                size_t c = i * 13 + j;
                if (c <= n.name.size()) w16(p + AT[j], c < n.name.size() ? uint8_t(n.name[c]) : 0);
            }
        }
        memcpy(p, s, 11);
        stamp(p, n.dir, n.cluster, n.dir ? 0 : uint32_t(n.size()));
        p += ENTRY;
    }
    static void stamp(uint8_t* p, bool dir, uint32_t cluster, uint32_t size) {
        constexpr uint32_t DATE = (2026 - 1980) << 9 | 12 << 5 | 26;
        p[11] = dir ? 0x10 : 0x20;
        w16(p + 16, DATE); w16(p + 18, DATE); w16(p + 24, DATE);
        w16(p + 20, cluster >> 16); w16(p + 26, cluster); w32(p + 28, size);
    }
    void collect(Node& n, uint32_t parent, bool root) {
        if (n.dir) {
            Bytes b(size_t(n.clusters) * CLUSTER);
            uint8_t* p = b.data();
            if (root) { memcpy(p, "YVAKOS     ", 11); p[11] = 0x08; p += ENTRY; }
            else {
                memcpy(p, ".          ", 11); stamp(p, true, n.cluster, 0); p += ENTRY;
                memcpy(p, "..         ", 11); stamp(p, true, parent, 0); p += ENTRY;
            }
            for (auto& k : n.kids) addEntry(p, k.second);
            blocks.push_back({ at(n.cluster), std::move(b) });
        } else if (n.item) files.push_back({ at(n.cluster), n.item });
        else if (n.clusters) { Bytes b = n.text; b.resize(size_t(n.clusters) * CLUSTER); blocks.push_back({ at(n.cluster), std::move(b) }); }
        for (auto& k : n.kids) collect(k.second, root ? 0 : n.cluster, false);
    }
    uint64_t at(uint32_t cluster) const { return (first + RESERVED + 2ull * fatSectors + uint64_t(cluster - 2) * SPC) * SECTOR; }

public:
    struct Block { uint64_t off; Bytes data; };
    struct File { uint64_t off; const Item* item; };
    std::vector<Block> blocks;                          // первый - загрузочный сектор, пишется последним
    std::vector<File> files;

    Fat32(Node& root, uint64_t firstSector, uint64_t count, uint32_t id) : sectors(count), first(firstSector), serial(id) {
        for (;;) {
            clusters = uint32_t((sectors - RESERVED - 2ull * fatSectors) / SPC);
            uint32_t need = uint32_t((uint64_t(clusters + 2) * 4 + SECTOR - 1) / SECTOR);
            if (need <= fatSectors) break;
            fatSectors = need;
        }
        fat.resize(size_t(fatSectors) * SECTOR);
        w32(&fat[0], 0x0FFFFFF8); w32(&fat[4], 0x0FFFFFFF);
        place(root);
        Bytes boot(SECTOR), info(SECTOR);
        uint8_t* b = boot.data();
        memcpy(b, "\xEB\x58\x90YVAKFLSH", 11);
        w16(b + 11, SECTOR); b[13] = SPC; w16(b + 14, RESERVED); b[16] = 2; b[21] = 0xF8;
        w16(b + 24, 63); w16(b + 26, 255); w32(b + 28, uint32_t(first)); w32(b + 32, uint32_t(sectors));
        w32(b + 36, fatSectors); w32(b + 44, 2); w16(b + 48, 1); w16(b + 50, 6);
        b[64] = 0x80; b[66] = 0x29; w32(b + 67, serial);
        memcpy(b + 71, "YVAKOS     FAT32   ", 19);
        b[90] = 0xF4; b[91] = 0xEB; b[92] = 0xFD;       // hlt: сам раздел не загружается, это делает Limine
        b[510] = 0x55; b[511] = 0xAA;
        w32(info.data(), 0x41615252); w32(info.data() + 484, 0x61417272);
        w32(info.data() + 488, clusters + 2 - next); w32(info.data() + 492, next); w32(info.data() + 508, 0xAA550000);
        Bytes head(size_t(RESERVED) * SECTOR);
        for (int copy : { 0, 6 }) { memcpy(&head[copy * SECTOR], b, SECTOR); memcpy(&head[(copy + 1) * SECTOR], info.data(), SECTOR); }
        blocks.push_back({ first * SECTOR, std::move(head) });
        blocks.push_back({ (first + RESERVED) * SECTOR, fat });
        blocks.push_back({ (first + RESERVED + fatSectors) * SECTOR, fat });
        collect(root, 0, true);
        std::sort(files.begin(), files.end(), [](const File& x, const File& y) { return x.off < y.off; });
    }
};

// ---- запись ----
class Job {
    const Image& image;
    Target& disk;
    const Progress& progress;
    Bytes buf = Bytes(STEP);
    uint64_t done = 0, total = 0;

    void tell(Stage s) { if (!progress(s, done, total)) throw Cancelled(); }
    void zero(uint64_t firstSector, uint64_t count) {
        Bytes z(STEP);
        for (uint64_t at = 0; at < count; at += STEP / SECTOR) disk.write((firstSector + at) * SECTOR, z.data(), size_t(std::min<uint64_t>(STEP, (count - at) * SECTOR)));
    }
    Bytes load(const Item* it) {
        if (!it) throw Error(L("В образе нет загрузчика", "The image has no boot loader"));
        Bytes b(size_t(it->size));
        image.src->read(it->off, b.data(), b.size());
        check(b.data(), b.size(), *it);
        return b;
    }
    static void check(const uint8_t* p, size_t n, const Item& it) {
        Sha256 s; s.add(p, n); same(s, it, broken());
    }
    static std::string faulty() { return L("Диск вернул не то, что на него записали. Он неисправен или подделка с завышенным объёмом", "The disk returned something else than was written. It is faulty or a fake with inflated capacity"); }
    static std::string broken() { return L("Образ повреждён, скачайте его ещё раз", "The image is damaged, download it again"); }
    static void same(Sha256& s, const Item& it, const std::string& why) {
        uint8_t h[32]; s.done(h);
        if (memcmp(h, it.sha, 32)) throw Error(why);
    }
    // Файл с хвостом до сектора: read берёт кусок, write отдаёт.
    template <typename F> void eachPiece(uint64_t size, F f) {
        for (uint64_t off = 0; off < size; off += STEP) {
            size_t n = size_t(std::min<uint64_t>(STEP, size - off)), padded = (n + SECTOR - 1) / SECTOR * SECTOR;
            f(off, n, padded);
            done += n;
        }
    }

public:
    Job(const Image& i, Target& d, const Progress& p) : image(i), disk(d), progress(p) {}

    std::unique_ptr<Fat32> esp;
    Node root;
    std::vector<Bytes> confs;

    void buildEsp(uint64_t first, uint64_t count) {
        const List& l = *image.list;
        for (int i = 0; i < l.n; ++i) {
            const Item& it = l.f[i];
            if (it.kind == K_FILE || it.kind == K_BASE || it.kind == K_IDX) put(root, it.path).item = &it;
        }
        Bytes conf = load(yvak::update::first(l, K_CONF));
        for (const char* p : { "limine.conf", "EFI/BOOT/limine.conf", "boot/limine/limine.conf" }) put(root, p).text = conf;
        Bytes list(LIST_MAX);
        auto n = renderList(l, reinterpret_cast<char*>(list.data()), list.size());
        if (n <= 0) throw Error(broken());
        list.resize(size_t(n));
        put(root, FRESH_LIST).text = list;
        root.dir = true;
        esp = std::make_unique<Fat32>(root, first, count, std::random_device{}());
        total = image.bytes() * 2;
    }

    void writeEsp() {
        // Пока раздел не готов, начала у него нет: оборванная запись не притворяется системой.
        zero(esp->blocks[0].off / SECTOR, esp->blocks[0].data.size() / SECTOR);
        for (size_t i = 1; i < esp->blocks.size(); ++i) disk.write(esp->blocks[i].off, esp->blocks[i].data.data(), esp->blocks[i].data.size());
        for (auto& f : esp->files) {
            Sha256 s;
            eachPiece(f.item->size, [&](uint64_t off, size_t n, size_t padded) {
                tell(S_WRITE);
                image.src->read(f.item->off + off, buf.data(), n);
                s.add(buf.data(), n);
                memset(buf.data() + n, 0, padded - n);
                disk.write(f.off + off, buf.data(), padded);
            });
            same(s, *f.item, broken());
        }
        disk.flush();
    }

    void verifyEsp() {
        std::string bad = faulty();
        for (size_t i = 1; i < esp->blocks.size(); ++i) compare(esp->blocks[i].off, esp->blocks[i].data, bad);
        for (auto& f : esp->files) {
            Sha256 s;
            eachPiece(f.item->size, [&](uint64_t off, size_t n, size_t padded) {
                tell(S_VERIFY);
                disk.read(f.off + off, buf.data(), padded);
                s.add(buf.data(), n);
            });
            same(s, *f.item, bad);
        }
    }
    void compare(uint64_t off, const Bytes& want, const std::string& why) {
        Bytes got(want.size());
        disk.read(off, got.data(), got.size());
        if (got != want) throw Error(why);
    }
    void sealEsp() { disk.write(esp->blocks[0].off, esp->blocks[0].data.data(), esp->blocks[0].data.size()); }

    Bytes head() {
        Bytes h = load(yvak::update::first(*image.list, K_HEAD));
        if (h.size() != ESP_FIRST * SECTOR) throw Error(broken());
        return h;
    }

    // Файл раздела данных: при записи считается сумма, при проверке она же ждётся с диска.
    struct Seeded { Job* job; Reader* src; Sha256 sum; };
    static bool readSeed(void* c, yvak::u64 off, void* to, yvak::u32 n) {
        auto* s = static_cast<Seeded*>(c);
        s->job->tell(S_DATA);
        s->src->read(off, to, n);
        s->sum.add(static_cast<uint8_t*>(to), n);
        s->job->done += n;
        return true;
    }
    struct Text : Reader {
        std::string s;
        explicit Text(std::string t) : s(std::move(t)) {}
        uint64_t size() const override { return s.size(); }
        void read(uint64_t off, void* out, size_t n) override { memcpy(out, s.data() + off, n); }
    };
    void verifySeed(uint64_t first, Seeded& s) {
        uint8_t want[32], got[32];
        s.sum.done(want);
        Sha256 sum;
        eachPiece(s.src->size(), [&](uint64_t off, size_t n, size_t padded) {
            tell(S_VERIFY);
            disk.read(first * SECTOR + off, buf.data(), padded);
            sum.add(buf.data(), n);
        });
        sum.done(got);
        if (memcmp(want, got, 32)) throw Error(faulty());
    }

    void installAll(const Extra& extra) {
        uint64_t last = disk.size() / SECTOR - 1, espCount = espSectors(image);
        uint64_t snapshot = ESP_FIRST + espCount, dataFirst = snapshot + SNAPSHOT_COUNT;
        uint64_t dataEnd = (last - GPT_SECTORS) / 2048 * 2048;              // первый сектор после данных
        bool data = dataEnd > dataFirst && dataEnd - dataFirst >= DATA_MIN;
        std::vector<std::pair<yvak::mkexfat::Seed, std::shared_ptr<Reader>>> files;
        auto put = [&](const char* dir, const char* name, std::shared_ptr<Reader> r) { files.push_back({ { dir, name, r->size(), readSeed, nullptr }, r }); };
        if (!extra.setup.empty()) put(nullptr, "ustanovka.txt", std::make_shared<Text>(extra.setup));
        if (extra.linux) { put("linux", "root.ylx", extra.linux); put("linux", "root.version", std::make_shared<Text>(extra.linuxVersion)); }
        uint64_t extraBytes = 0;
        for (auto& f : files) extraBytes += f.first.size;
        if (!files.empty() && (!data || (dataEnd - dataFirst) * SECTOR < extraBytes + 64 * MB))
            throw Error(L("На диске не хватит места для выбранных возможностей", "The disk is too small for the chosen options"));
        std::vector<Seeded> seeded;
        std::vector<yvak::mkexfat::Seed> seeds;
        for (auto& f : files) seeded.push_back({ this, f.second.get(), {} });
        for (size_t i = 0; i < files.size(); ++i) { seeds.push_back(files[i].first); seeds.back().ctx = &seeded[i]; }
        yvak::mkexfat::Params p;
        Bytes boot = head();
        buildEsp(ESP_FIRST, espCount);
        total += extraBytes * 2;
        tell(S_PREPARE);
        zero(0, ESP_FIRST);
        zero(last + 1 - 2048, 2048);
        writeEsp();
        // Снимок старой системы в этом разделе ожил бы: заголовки обоих слотов в ноль.
        zero(snapshot, 2048);
        zero(snapshot + SNAPSHOT_COUNT / 2, 2048);
        if (data) {
            tell(S_DATA);
            struct Ctx { Target* d; uint64_t first; } ctx{ &disk, dataFirst };
            p.seeds = seeds.data(); p.nseeds = int(seeds.size());
            p.sectors = dataEnd - dataFirst; p.partitionOffset = dataFirst; p.serial = std::random_device{}();
            bool ok = yvak::mkexfat::format(p, [](void* c, yvak::u64 lba, const void* b, yvak::u32 n) {
                Ctx* x = static_cast<Ctx*>(c);
                x->d->write((x->first + lba) * SECTOR, b, size_t(n) * SECTOR);
                return true;
            }, &ctx);
            if (!ok) throw Error(L("Не разметился раздел для файлов", "Could not format the data partition"));
        }
        disk.flush();
        verifyEsp();
        for (size_t i = 0; i < seeds.size(); ++i) verifySeed(dataFirst + yvak::mkexfat::seedLba(p, int(i)), seeded[i]);
        tell(S_FINISH);
        sealEsp();
        disk.write(STAGE2_FIRST * SECTOR, &boot[STAGE2_FIRST * SECTOR], size_t((ESP_FIRST - STAGE2_FIRST) * SECTOR));
        writeGpt(boot, espCount, snapshot, dataFirst, data ? dataEnd : 0, last);
        disk.flush();
        compare(esp->blocks[0].off, esp->blocks[0].data, L("Диск не сохранил запись", "The disk did not keep the data"));
    }

    void updateSystem(const Installed& in) {
        Bytes boot = head();
        buildEsp(in.espFirst, in.espCount);
        tell(S_PREPARE);
        writeEsp();
        verifyEsp();
        tell(S_FINISH);
        if (in.bios) {
            // Вторая ступень загрузчика той же версии, что limine-bios.sys на разделе EFI.
            disk.write(STAGE2_FIRST * SECTOR, &boot[STAGE2_FIRST * SECTOR], size_t((ESP_FIRST - STAGE2_FIRST) * SECTOR));
            Bytes mbr(SECTOR);
            disk.read(0, mbr.data(), SECTOR);
            memcpy(mbr.data(), boot.data(), MBR_CODE);
            disk.write(0, mbr.data(), SECTOR);
        }
        sealEsp();
        disk.flush();
        compare(esp->blocks[0].off, esp->blocks[0].data, L("Диск не сохранил запись", "The disk did not keep the data"));
    }

    static uint64_t espSectors(const Image& i) {
        uint64_t need = i.bytes() / SECTOR + ESP_ROOM;
        return std::max(ESP_MIN, (need + 2047) / 2048 * 2048);
    }

private:
    static constexpr size_t MBR_CODE = 440;

    static void guid(uint8_t* g) {
        std::random_device rd;
        for (int i = 0; i < 16; i += 4) w32(g + i, rd());
        g[7] = uint8_t((g[7] & 0x0F) | 0x40); g[8] = uint8_t((g[8] & 0x3F) | 0x80);
    }
    void writeGpt(const Bytes& boot, uint64_t espCount, uint64_t snapshot, uint64_t dataFirst, uint64_t dataEnd, uint64_t last) {
        static const uint8_t ESP[16] = { 0x28,0x73,0x2A,0xC1,0x1F,0xF8,0xD2,0x11,0xBA,0x4B,0x00,0xA0,0xC9,0x3E,0xC9,0x3B };
        static const uint8_t LINUX[16] = { 0xAF,0x3D,0xC6,0x0F,0x83,0x84,0x72,0x47,0x8E,0x79,0x3D,0x69,0xD8,0x47,0x7D,0xE4 };
        static const uint8_t DATA[16] = { 0xA2,0xA0,0xD0,0xEB,0xE5,0xB9,0x33,0x44,0x87,0xC0,0x68,0xB6,0xB7,0x26,0x99,0xC7 };
        static const uint8_t BIOS[16] = { 0x48,0x61,0x68,0x21,0x49,0x64,0x6F,0x6E,0x74,0x4E,0x65,0x65,0x64,0x45,0x46,0x49 };
        Bytes ent(GPT_ENTRIES * GPT_ENTRY);
        auto part = [&](int i, const uint8_t* type, uint64_t from, uint64_t to, const char16_t* name) {
            uint8_t* e = &ent[size_t(i) * GPT_ENTRY];
            memcpy(e, type, 16); guid(e + 16); w64(e + 32, from); w64(e + 40, to);
            for (int k = 0; name[k]; ++k) w16(e + 56 + k * 2, name[k]);
        };
        part(0, ESP, ESP_FIRST, ESP_FIRST + espCount - 1, u"ЫвакОС");
        part(1, LINUX, snapshot, snapshot + SNAPSHOT_COUNT - 1, u"YVAK");
        if (dataEnd) part(2, DATA, dataFirst, dataEnd - 1, u"Данные");
        part(3, BIOS, STAGE2_FIRST, ESP_FIRST - 1, u"BIOS");
        uint8_t id[16]; guid(id);
        auto header = [&](uint64_t self, uint64_t other, uint64_t entries) {
            Bytes h(SECTOR);
            memcpy(h.data(), "EFI PART", 8); w32(&h[8], 0x10000); w32(&h[12], 92);
            w64(&h[24], self); w64(&h[32], other); w64(&h[40], STAGE2_FIRST); w64(&h[48], last - GPT_SECTORS - 1);
            memcpy(&h[56], id, 16); w64(&h[72], entries); w32(&h[80], GPT_ENTRIES); w32(&h[84], GPT_ENTRY);
            w32(&h[88], crc32(ent.data(), ent.size())); w32(&h[16], crc32(h.data(), 92));
            return h;
        };
        Bytes mbr(SECTOR);
        memcpy(mbr.data(), boot.data(), MBR_CODE);
        uint8_t* p = &mbr[446];
        p[2] = 2; p[4] = 0xEE; p[5] = p[6] = p[7] = 0xFF; w32(p + 8, 1); w32(p + 12, uint32_t(std::min<uint64_t>(last, ~0u)));
        mbr[510] = 0x55; mbr[511] = 0xAA;
        disk.write((last - GPT_SECTORS) * SECTOR, ent.data(), ent.size());
        disk.write(last * SECTOR, header(last, 1, last - GPT_SECTORS).data(), SECTOR);
        disk.write(2 * SECTOR, ent.data(), ent.size());
        disk.write(SECTOR, header(1, last, 2).data(), SECTOR);
        disk.write(0, mbr.data(), SECTOR);
    }
};
}

Cancelled::Cancelled() : Error(L("Остановлено", "Stopped")) {}

std::shared_ptr<Reader> openFile(const std::string& path) { return std::make_shared<FileReader>(path); }

uint64_t Image::bytes() const {
    uint64_t n = 0;
    for (int i = 0; i < list->n; ++i) if (list->f[i].kind != K_CONF && list->f[i].kind != K_HEAD) n += list->f[i].size;
    return n;
}

Image openImage(std::shared_ptr<Reader> src) {
    Error bad(L("Это не образ ЫвакОС, или он старше 2.0.5: такие прошивальщик не понимает", "This is not a YvakOS image, or it is older than 2.0.5, which this flasher cannot read"));
    uint64_t size = src->size();
    uint8_t tail[24];
    if (size < 2 * LIST_BLOCK) throw bad;
    src->read(size - LIST_BLOCK, tail, sizeof tail);
    uint64_t at = r64(tail + 8), n = r64(tail + 16);
    if (memcmp(tail, "YVAKUPD1", 8)) throw bad;
    if (!n || n > LIST_MAX || at > size - LIST_BLOCK || n > size - LIST_BLOCK - at) throw bad;
    std::string text(size_t(n), 0);
    src->read(at, text.data(), text.size());
    Image i;
    i.src = std::move(src);
    i.list = std::make_unique<List>();
    i.trusted = signedBy(text.data(), text.size(), RELEASE_KEY);
    if (!parse(text.data(), text.size(), *i.list) || !first(*i.list, K_CONF) || !first(*i.list, K_HEAD)) throw bad;
    return i;
}

Installed inspect(Reader& disk) {
    Installed r;
    if (disk.size() < 64 * MB) return r;
    Bytes b((1 + GPT_SECTORS) * SECTOR);
    disk.read(SECTOR, b.data(), b.size());
    if (memcmp(b.data(), "EFI PART", 8) || r64(&b[72]) != 2 || r32(&b[80]) != GPT_ENTRIES || r32(&b[84]) != GPT_ENTRY) return r;
    if (crc32(&b[SECTOR], GPT_ENTRIES * GPT_ENTRY) != r32(&b[88])) return r;
    bool snapshot = false;
    for (uint32_t i = 0; i < GPT_ENTRIES; ++i) {
        const uint8_t* e = &b[SECTOR + i * GPT_ENTRY];
        std::u16string name;
        for (int k = 0; k < 36 && (e[56 + k * 2] | e[57 + k * 2]); ++k) name += char16_t(e[56 + k * 2] | e[57 + k * 2] << 8);
        uint64_t from = r64(e + 32), to = r64(e + 40);
        if (to < from || to >= disk.size() / SECTOR) continue;
        if (name == u"ЫвакОС" && !r.espCount) { r.espFirst = from; r.espCount = to - from + 1; }
        else if (name == u"YVAK") snapshot = true;
        else if (name == u"Данные") r.data = true;
        else if (name == u"BIOS" && from == STAGE2_FIRST && to == ESP_FIRST - 1) r.bios = true;
    }
    r.yvak = snapshot && r.espCount;
    return r;
}

uint64_t minimumDisk(const Image& image) { return (ESP_FIRST + Job::espSectors(image) + SNAPSHOT_COUNT + 2048) * SECTOR; }

namespace {
// Кусок другого файла.
struct Slice : Reader {
    std::shared_ptr<Reader> src;
    uint64_t from, len;
    Slice(std::shared_ptr<Reader> s, uint64_t f, uint64_t l) : src(std::move(s)), from(f), len(l) {}
    uint64_t size() const override { return len; }
    void read(uint64_t off, void* out, size_t n) override {
        if (off > len || n > len - off) throw Error(L("Слой Linux обрывается", "The Linux layer is cut short"));
        src->read(from + off, out, n);
    }
};
}

std::shared_ptr<Reader> openLinux(const std::string& path) {
    Error bad(L("Это не слой Linux для ЫвакОС", "This is not a YvakOS Linux layer"));
    auto f = openFile(path);
    uint8_t h[30], magic[4];
    if (f->size() < 4096) throw bad;
    f->read(0, h, sizeof h);
    uint64_t from = 0, len = f->size();
    if (!memcmp(h, "PK\3\4", 4)) {                       // в архиве он лежит первым и без сжатия
        uint64_t size = r32(h + 18);
        from = 30 + uint64_t(h[26] | h[27] << 8) + uint64_t(h[28] | h[29] << 8);
        if ((h[6] & 8) || h[8] || h[9] || size < 4096 || from > len || size > len - from) throw bad;
        len = size;
    }
    f->read(from, magic, 4);
    if (memcmp(magic, "YLX1", 4)) throw bad;
    return std::make_shared<Slice>(f, from, len);
}

void install(const Image& image, Target& disk, const Progress& progress, const Extra& extra) {
    if (disk.size() < minimumDisk(image)) throw Error(L("Диск слишком маленький для этой сборки", "The disk is too small for this edition"));
    Job(image, disk, progress).installAll(extra);
}

void update(const Image& image, Target& disk, const Progress& progress) {
    Installed in = inspect(disk);
    if (!in.yvak) throw Error(L("На этом диске нет ЫвакОС, обновлять нечего", "There is no YvakOS on this disk to update"));
    Job(image, disk, progress).updateSystem(in);
}
}
