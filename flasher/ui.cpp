// Окно прошивальщика: что ставим, куда, ход записи.
#include "ui.hpp"
#include "disk.hpp"
#include "lang.hpp"
#include "net.hpp"
#include "os.hpp"
#include "setup.hpp"
#include "sha256.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

namespace {
using namespace flash;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr const char* VERSION = "1.1";
constexpr const char* SITE = "https://yvak.ru/yvakos";
constexpr const char* LINUX = "https://yvak.ru/static/yvakinc/os/linux-2/";
constexpr int W = 900, H = 660, PAD = 28, COL = 408, ROW = 66;
constexpr uint32_t PAPER = 0xFBF6EC, CARD = 0xFFFFFF, INK = 0x181D28, DIM = 0x5B6272, RED = 0xE04A2F, SOFT = 0xFBE3DC, LINE = 0xD9D3C4, HOVER = 0xF1EADB, GREEN = 0x2F9E5B;
constexpr auto RESCAN = std::chrono::milliseconds(1500);

struct Edition {
    std::string key, version, url, name, about;
    uint64_t build = 0, size = 0;
    std::string file;                                    // свой образ: путь
    bool trusted = true;                                 // для своего: есть ли подпись
};

std::string utf8(const fs::path& p) { auto u = p.u8string(); return { u.begin(), u.end() }; }
fs::path pathOf(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

std::string gb(uint64_t n) {
    char b[32];
    double v = double(n) / 1e9;
    if (v >= 1000) snprintf(b, sizeof b, "%.1f %s", v / 1000, L("ТБ", "TB").c_str());
    else if (v >= 100) snprintf(b, sizeof b, "%.0f %s", v, L("ГБ", "GB").c_str());
    else if (v >= 1) snprintf(b, sizeof b, "%.1f %s", v, L("ГБ", "GB").c_str());
    else snprintf(b, sizeof b, "%.0f %s", double(n) / 1e6, L("МБ", "MB").c_str());
    std::string s = b;
    if (!g_english) std::replace(s.begin(), s.end(), '.', ',');
    return s;
}
std::vector<std::string> split(const std::string& s, char by) {
    std::vector<std::string> v(1);
    for (char c : s) if (c == by) v.emplace_back(); else if (c != '\r') v.back() += c;
    return v;
}
std::string site(const std::string& tail) {
    const char* own = getenv("YVAK_UPDATE_SITE");        // проверка на своём сервере
    return std::string(own ? own : SITE) + tail + (tail.find('?') == std::string::npos ? "?" : "&") + "from=flasher-" + os::NAME + "&v=" + VERSION;
}

class Flasher : public os::App {
    enum Page { PICK, SETUP, ASK, WORK, DONE, FAIL };
    Page page = PICK;
    std::mutex lock;                                     // всё ниже до черты: пишут потоки
    std::vector<Edition> editions;
    std::vector<DiskInfo> list;
    bool loaded = false, online = false, scanned = false, dirty = true;
    std::string newer, picked, error;                    // newer - адрес свежего прошивальщика
    Stage stage = S_PREPARE;
    bool downloading = false;
    uint64_t done = 0, total = 0;
    Clock::time_point stageStart{};
    // ----
    std::atomic<bool> stop{ false }, quit{ false }, picking{ false }, busy{ false };
    std::vector<std::thread> threads;
    std::string edition = "full", disk;                  // выбранное: ключ сборки и диск
    bool wipe = false, sure = false;
    Setup setup;
    int focus = Setup::NAME;
    bool showPass = false;
    bool layer = false;                                  // сейчас качается слой Linux
    int scrollE = 0, scrollD = 0, mx = -1, my = -1;
    struct Hot { Rect r; std::function<void()> act; };
    std::vector<Hot> hot;                                // куда можно щёлкнуть, собирает paint
    std::function<void()> enter, escape;

    void spawn(std::function<void()> f) { threads.emplace_back(std::move(f)); }
    void touch() { dirty = true; }

    // ---- фоновые дела ----
    void loadCatalog() {
        std::string t = net::text(site("/editions"));
        std::vector<Edition> v;
        std::string fresh;
        auto lines = split(t, '\n');
        bool ok = !lines.empty() && lines[0] == "YVAK-EDITIONS 1";
        for (auto& l : lines) {
            auto f = split(l, '\t');
            if (f[0] == "flasher" && f.size() >= 3 && f[1] != VERSION) fresh = f[2];
            if (f[0] != "edition" || f.size() < 10) continue;
            Edition e;
            e.key = f[1]; e.version = f[2]; e.build = strtoull(f[3].c_str(), nullptr, 10); e.size = strtoull(f[4].c_str(), nullptr, 10);
            e.url = f[5]; e.name = g_english ? f[7] : f[6]; e.about = g_english ? f[9] : f[8];
            v.push_back(e);
        }
        std::lock_guard g(lock);
        for (auto& e : editions) if (!e.file.empty()) v.insert(v.begin(), e);
        editions = v; online = ok; loaded = true; newer = fresh; touch();
    }
    void addFile(const std::string& path) {
        Edition e;
        std::string bad;
        try {
            Image i = openImage(openFile(path));
            e.key = "file"; e.version = i.list->version; e.build = i.list->build; e.size = i.src->size(); e.file = path; e.trusted = i.trusted;
            size_t cut = path.find_last_of("/\\");
            e.name = path.substr(cut == std::string::npos ? 0 : cut + 1);
            e.about = L("Свой образ, версия ", "Own image, version ") + e.version + (e.trusted ? "" : L(", без подписи", ", not signed"));
        } catch (const Error& x) { bad = x.what(); }
        std::lock_guard g(lock);
        if (!bad.empty()) { error = bad; page = FAIL; }
        else {
            editions.erase(std::remove_if(editions.begin(), editions.end(), [](auto& x) { return !x.file.empty(); }), editions.end());
            editions.insert(editions.begin(), e);
            edition = "file"; scrollE = 0;
        }
        touch();
    }
    void watchDisks() {
        while (!quit) {
            if (!busy) {
                auto v = disks();
                std::lock_guard g(lock);
                if (!scanned || v != list) { list = v; scanned = true; touch(); }
            }
            for (auto t = Clock::now(); !quit && Clock::now() - t < RESCAN;) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }

    bool report(bool net, Stage s, uint64_t d, uint64_t t) {
        std::lock_guard g(lock);
        if (net != downloading || s != stage || !total) stageStart = Clock::now();
        downloading = net; stage = s; done = d; total = t; touch();
        return !stop;
    }
    std::string fetchImage(const Edition& e) {
        return fetch({ e.url, e.size }, [&](const std::string& p) {
            try { Image i = openImage(openFile(p)); return i.list->build == e.build && i.trusted; } catch (const Error&) { return false; }
        });
    }
    // Слой Linux: версию, размер и сумму говорит каталог на сайте.
    std::string fetchLinux(std::string& version) {
        auto f = split(split(net::text(std::string(LINUX) + "catalog.txt"), '\n')[0], '\t');
        if (f.size() < 5 || f[0] != "linux" || f[4].find('/') != std::string::npos) throw Error(L("Каталог программ Linux не загрузился, проверьте интернет", "The Linux catalog did not load, check the internet"));
        version = f[1];
        layer = true;
        return fetch({ LINUX + f[4], strtoull(f[2].c_str(), nullptr, 10) }, [&](const std::string& p) {
            auto r = openFile(p);
            std::vector<uint8_t> b(1 << 20);
            Sha256 s;
            for (uint64_t at = 0; at < r->size(); at += b.size()) { size_t n = size_t(std::min<uint64_t>(b.size(), r->size() - at)); r->read(at, b.data(), n); s.add(b.data(), n); }
            uint8_t h[32];
            s.done(h);
            std::string hex;
            for (uint8_t x : h) for (int v : { x >> 4, x & 15 }) hex += "0123456789abcdef"[v];
            return hex == f[3];
        });
    }
    // Файл в "Загрузках": готовый берём как есть, недокачанный продолжаем.
    struct Source { std::string url; uint64_t size; };
    std::string fetch(const Source& e, const std::function<bool(const std::string&)>& valid) {
        fs::path dir = pathOf(os::downloads()), to = dir / e.url.substr(e.url.find_last_of('/') + 1), part = to;
        part += ".part";
        auto good = [&](const fs::path& p) {
            std::error_code x;
            if (fs::file_size(p, x) != e.size || x) return false;
            return valid(utf8(p));
        };
        if (good(to)) return utf8(to);
        std::error_code x;
        if (fs::space(dir, x).available < e.size && !x) throw Error(L("В папке загрузок не хватает места: нужно ", "Not enough space in the downloads folder: need ") + gb(e.size));
        for (int attempt = 0; attempt < 6 && !stop; ++attempt) {
            if (attempt) std::this_thread::sleep_for(std::chrono::seconds(attempt));
            uint64_t have = fs::exists(part) ? fs::file_size(part, x) : 0;
            if (have > e.size) { fs::remove(part, x); have = 0; }
            if (have < e.size) {
                std::unique_ptr<FILE, int (*)(FILE*)> f(openPart(part), fclose);
                if (!f) throw Error(L("Не пишется файл в папке загрузок", "Cannot write to the downloads folder"));
                net::Reply r;
                bool full = false;
                const uint64_t from = have;
                net::get(e.url, from, r, [&](const void* p, size_t n) {
                    if (!r.status || r.status == 200 || r.status == 206) {
                        if (from && r.status == 200) { full = true; return false; }     // сервер не умеет продолжать
                        if (fwrite(p, 1, n, f.get()) != n) return false;
                        have += n;
                        return report(true, S_PREPARE, have, e.size);
                    }
                    return false;
                });
                f.reset();
                if (full) fs::remove(part, x);
                if (r.status == 404) throw Error(L("Этого файла на сайте уже нет, обновите список", "This file is no longer on the site, refresh the list"));
            }
            if (good(part)) { fs::rename(part, to, x); if (x) throw Error(L("Не переименовался скачанный файл", "Cannot rename the downloaded file")); return utf8(to); }
            if (fs::exists(part) && fs::file_size(part, x) >= e.size) fs::remove(part, x);   // докачали, а он битый
        }
        if (stop) throw Cancelled();
        throw Error(L("Не скачалось. Проверьте интернет: то, что уже пришло, второй раз качать не придётся", "The download failed. Check the internet: what has arrived will not be downloaded again"));
    }
    static FILE* openPart(const fs::path& p) {
#ifdef _WIN32
        return _wfopen(p.c_str(), L"ab");
#else
        return fopen(p.c_str(), "ab");
#endif
    }

    void start(Edition e, DiskInfo d, bool upd) {
        stop = false; cancelled = false; busy = true; page = WORK;
        { std::lock_guard g(lock); done = total = 0; downloading = e.file.empty() || (!upd && setup.linux); layer = false; stage = S_PREPARE; stageStart = Clock::now(); }
        spawn([this, e, d, upd, want = setup] {
            std::string bad, result = "done";
            try {
                Order o;
                o.image = e.file.empty() ? fetchImage(e) : e.file;
                o.disk = d.id; o.update = upd; o.unsignedOk = !e.file.empty();
                if (!upd) o.setup = want.text();
                if (!upd && want.linux) o.linux = fetchLinux(o.linuxVersion);
                report(false, S_PREPARE, 0, 0);
                os::burn(o, [this](Stage s, uint64_t a, uint64_t b) { return report(false, s, a, b); });
            } catch (const Cancelled&) { bad = (upd || downloading ? L("На диске ничего не испорчено, можно начать сначала.", "Nothing on the disk was damaged, you can start again.") : L("Диск записан не до конца, работать с ним не получится, пока не прошьёте заново.", "The disk is only partly written and will not work until you flash it again.")); cancelled = true; result = "cancel"; }
            catch (const std::exception& x) { bad = x.what(); result = "fail"; }
            {
                std::lock_guard g(lock);
                error = bad; page = bad.empty() ? DONE : FAIL; wasUpdate = upd; wasUsb = d.removable; touch();
            }
            busy = false;
            net::text(site("/update?event=" + result + "&edition=" + (e.file.empty() ? e.key : "file") + "&mode=" + (upd ? "update" : "write") + "&disk=" + (d.removable ? "usb" : "inside")));
        });
    }
    bool wasUpdate = false, wasUsb = true;
    std::atomic<bool> cancelled = false;

    // ---- рисование ----
    bool over(Rect r) const { return r.has(mx, my); }
    void click(Rect r, std::function<void()> f) { hot.push_back({ r, std::move(f) }); }
    void button(Canvas& c, Rect r, const std::string& t, bool primary, bool enabled, std::function<void()> f, int icon = -1) {
        bool h = enabled && over(r);
        if (enabled) c.fill({ r.x + 3, r.y + 3, r.w, r.h }, 7, INK);
        uint32_t bg = !enabled ? HOVER : primary ? (h ? 0xC93E25 : RED) : h ? HOVER : CARD, fg = !enabled ? 0x9A9FAB : primary ? 0xFFFFFF : INK;
        c.frame(r, 7, bg, enabled ? INK : LINE, 2);
        int w = c.measure(t, F_SEMI) + (icon >= 0 ? 28 : 0), x = r.x + (r.w - w) / 2;
        if (icon >= 0) { c.icon({ x, r.y, 20, r.h }, Icon(icon), false, fg); x += 28; }
        c.textIn({ x, r.y, r.right() - x, r.h }, t, F_SEMI, fg);
        if (enabled) click(r, std::move(f));
    }
    void row(Canvas& c, Rect r, bool sel, bool enabled) {
        if (sel) c.frame(r, 8, SOFT, RED, 2);
        else c.fill(r, 8, enabled && over(r) ? HOVER : CARD);
    }
    void listFrame(Canvas& c, Rect r) { c.frame(r, 10, CARD, INK, 2); }
    void scrollbar(Canvas& c, Rect r, int content, int at) {
        if (content <= r.h) return;
        int h = std::max(30, r.h * r.h / content);
        c.fill({ r.right() - 8, r.y + (r.h - h) * at / (content - r.h), 4, h }, 2, 0xB9B4A6);
    }

    Rect left() const { return { PAD, 134, COL, 372 }; }
    Rect right() const { return { W - PAD - COL, 134, COL, chosenDisk() && chosenDisk()->yvak ? 272 : 372 }; }
    const Edition* chosen() const { for (auto& e : editions) if (e.key == edition) return &e; return nullptr; }
    const DiskInfo* chosenDisk() const { for (auto& d : list) if (d.id == disk && d.refuse.empty()) return &d; return nullptr; }

    void header(Canvas& c) {
        c.fill({ PAD + 3, 23, 50, 50 }, 11, INK);
        c.frame({ PAD, 20, 50, 50 }, 11, RED, INK, 2);
        c.icon({ PAD, 20, 50, 50 }, I_USB, true, 0xFFFFFF);
        c.text(PAD + 68, 18, L("Прошивальщик ЫвакОС", "YvakOS Flasher"), F_TITLE, INK);
        c.text(PAD + 68, 50, L("Ставит систему на флешку или на диск компьютера", "Puts the system on a flash drive or a computer disk"), F_BODY, DIM);
        if (!newer.empty()) {
            Rect r{ W - PAD - 250, 28, 250, 34 };
            button(c, r, L("Вышел новый прошивальщик", "New flasher is out"), false, true, [u = newer] { os::openUrl(u); });
        } else c.textIn({ W - PAD - 100, 28, 100, 34 }, VERSION, F_SMALL, DIM, 2);
    }

    void paintPick(Canvas& c) {
        Rect l = left(), r = right();
        c.text(l.x, 104, L("Что ставим", "What to install"), F_SEMI, INK);
        c.text(r.x, 104, L("Куда", "Where to"), F_SEMI, INK);
        if (loaded && !online) {
            c.textIn({ l.x + 120, 100, l.w - 120, 24 }, L("Сайт не отвечает", "The site is unreachable"), F_SMALL, RED, 2);
        }
        listFrame(c, l);
        Rect in = l.in(8);
        int n = int(editions.size()), content = n * ROW;
        scrollE = std::clamp(scrollE, 0, std::max(0, content - in.h));
        c.clip(in);
        for (int i = 0; i < n; ++i) {
            const Edition& e = editions[size_t(i)];
            Rect q{ in.x, in.y + i * ROW - scrollE, in.w - (content > in.h ? 14 : 0), ROW - 4 };
            if (q.bottom() < in.y || q.y > in.bottom()) continue;
            row(c, q, e.key == edition, true);
            c.textIn({ q.x + 14, q.y + 9, q.w - 110, 22 }, e.name, F_SEMI, INK);
            c.textIn({ q.x + 14, q.y + 33, q.w - 28, 18 }, e.about, F_SMALL, DIM);
            c.textIn({ q.right() - 100, q.y + 9, 88, 22 }, gb(e.size), F_SMALL, DIM, 2);
            Rect vis{ q.x, std::max(q.y, in.y), q.w, std::min(q.bottom(), in.bottom()) - std::max(q.y, in.y) };
            click(vis, [this, k = e.key] { edition = k; });
        }
        c.unclip();
        scrollbar(c, in, content, scrollE);
        if (!n) {
            std::string t = loaded ? L("Список сборок не загрузился.\nПроверьте интернет или возьмите образ .iso, скачанный раньше.", "The list of editions did not load.\nCheck the internet or use an .iso downloaded earlier.")
                                   : L("Спрашиваю сайт...", "Asking the site...");
            c.wrap({ in.x + 16, in.y + 14, in.w - 32, 100 }, t, F_BODY, DIM, 23);
        }
        button(c, { l.x, l.bottom() + 16, 190, 40 }, L("Свой образ .iso", "Own .iso image"), false, !picking, [this] {
            picking = true;
            spawn([this] { std::string p = os::pickImage(); if (!p.empty()) addFile(p); picking = false; std::lock_guard g(lock); touch(); });
        }, I_FOLDER);
        if (loaded && !online) button(c, { l.x + 206, l.bottom() + 16, 150, 40 }, L("Ещё раз", "Try again"), false, true, [this] { loaded = false; spawn([this] { loadCatalog(); }); }, I_REFRESH);

        listFrame(c, r);
        in = r.in(8);
        n = int(list.size()); content = n * ROW;
        scrollD = std::clamp(scrollD, 0, std::max(0, content - in.h));
        c.clip(in);
        for (int i = 0; i < n; ++i) {
            const DiskInfo& d = list[size_t(i)];
            Rect q{ in.x, in.y + i * ROW - scrollD, in.w - (content > in.h ? 14 : 0), ROW - 4 };
            if (q.bottom() < in.y || q.y > in.bottom()) continue;
            bool ok = d.refuse.empty();
            row(c, q, ok && d.id == disk, ok);
            uint32_t main = ok ? INK : 0x9A9FAB;
            c.icon({ q.x + 8, q.y, 40, q.h }, d.removable ? I_USB : I_DRIVE, true, main);
            c.textIn({ q.x + 58, q.y + 9, q.w - 150, 22 }, d.name, F_SEMI, main);
            c.textIn({ q.right() - 90, q.y + 9, 78, 22 }, gb(d.size), F_SMALL, ok ? DIM : main, 2);
            std::string sub = !ok ? d.refuse : d.yvak ? L("Здесь уже стоит ЫвакОС", "YvakOS is already here") : d.removable ? L("Съёмный", "Removable") : L("Внутри компьютера", "Inside the computer");
            c.textIn({ q.x + 58, q.y + 33, q.w - 70, 18 }, sub + " · " + d.where, F_SMALL, ok ? DIM : main);
            Rect vis{ q.x, std::max(q.y, in.y), q.w, std::min(q.bottom(), in.bottom()) - std::max(q.y, in.y) };
            if (ok) click(vis, [this, id = d.id] { if (disk != id) wipe = false; disk = id; });
        }
        c.unclip();
        scrollbar(c, in, content, scrollD);
        bool any = std::any_of(list.begin(), list.end(), [](auto& d) { return d.removable; });
        if (scanned && !any && content + 60 <= in.h) c.wrap({ in.x + 16, in.y + content + 14, in.w - 32, 60 }, L("Вставьте флешку, она появится здесь сама.", "Plug in a flash drive, it will show up here."), F_BODY, DIM, 23);

        const DiskInfo* d = chosenDisk();
        const Edition* e = chosen();
        if (d && d->yvak) {
            auto choice = [&](int y, bool on, const std::string& t, const std::string& sub, bool to) {
                Rect q{ r.x, y, r.w, 46 };
                c.frame({ q.x + 4, q.y + 13, 20, 20 }, 10, CARD, INK, 2);
                if (on) c.fill({ q.x + 9, q.y + 18, 10, 10 }, 5, RED);
                c.text(q.x + 36, q.y + 3, t, F_SEMI, INK);
                c.text(q.x + 36, q.y + 25, sub, F_SMALL, DIM);
                click(q, [this, to] { wipe = to; });
            };
            choice(r.bottom() + 10, !wipe, L("Обновить", "Update"), L("Файлы и программы останутся", "Files and apps stay"), false);
            choice(r.bottom() + 58, wipe, L("Поставить начисто", "Install from scratch"), L("Всё на диске сотрётся", "Everything on the disk is erased"), true);
        }
        bool upd = d && d->yvak && !wipe;
        std::string note = !e ? L("Выберите, что поставить", "Choose what to install") : !d ? L("Выберите флешку или диск", "Choose a flash drive or a disk") : L("Сайт узнает только сборку и чем кончилось", "The site only learns the edition and the result");
        std::string chosen = setup.summary();
        if (e && d && !upd && !chosen.empty()) note = L("Сразу задано: ", "Set in advance: ") + chosen;
        bool two = c.measure(note, F_SMALL) > 390;
        c.wrap({ PAD, H - (two ? 62 : 52), 390, 46 }, note, F_SMALL, DIM, 19);
        button(c, { W - PAD - 220 - 196, H - 66, 180, 46 }, L("Возможности", "Options"), false, !upd, [this] { page = SETUP; });
        enter = nullptr;
        auto go = [this] { sure = false; page = ASK; };
        if (e && d) enter = go;
        button(c, { W - PAD - 220, H - 66, 220, 46 }, upd ? L("Обновить", "Update") : L("Прошить", "Flash"), true, e && d, go, I_DOWNLOAD);
    }

    void input(Canvas& c, Rect r, int f, const std::string& label) {
        std::string& v = setup.field[f];
        bool secret = f == Setup::PASS || f == Setup::PASS2 || f == Setup::KEY, now = focus == f;
        c.text(r.x, r.y, label, F_SMALL, DIM);
        Rect b{ r.x, r.y + 20, r.w, 34 };
        c.frame(b, 7, CARD, now ? RED : LINE, 2);
        std::string t = v;
        if (secret && !showPass) { t.clear(); for (char ch : v) if ((ch & 0xC0) != 0x80) t += "*"; }
        // Длинное показываю с конца: там, где сейчас пишут.
        while (c.measure(t, F_BODY) > b.w - 26) { t.erase(0, 1); while (!t.empty() && (t[0] & 0xC0) == 0x80) t.erase(0, 1); }
        c.textIn({ b.x + 10, b.y, b.w - 20, b.h }, t, F_BODY, INK);
        if (now) c.fill({ b.x + 11 + c.measure(t, F_BODY), b.y + 8, 2, b.h - 16 }, 0, RED);
        click({ r.x, r.y, r.w, 56 }, [this, f] { focus = f; });
    }
    void tick(Canvas& c, Rect r, bool on, const std::string& t, std::function<void()> f) {
        if (over(r)) c.fill({ r.x - 6, r.y, r.w + 12, r.h }, 6, HOVER);
        c.frame({ r.x, r.y + 4, 20, 20 }, 5, on ? RED : CARD, INK, 2);
        if (on) c.icon({ r.x, r.y + 4, 20, 20 }, I_CHECK, false, 0xFFFFFF);
        c.textIn({ r.x + 30, r.y, r.w - 30, r.h }, t, F_BODY, INK);
        click(r, std::move(f));
    }
    void paintSetup(Canvas& c) {
        Rect l{ PAD, 92, COL, 474 }, r{ W - PAD - COL, 92, COL, 474 };
        listFrame(c, l); listFrame(c, r);
        int x = l.x + 18, w = l.w - 36, y = l.y + 14, half = (w - 14) / 2;
        c.text(x, y, L("Пользователь", "User"), F_SEMI, INK);
        Rect eye{ l.right() - 18 - 170, y, 170, 24 };
        c.textIn(eye, showPass ? L("Скрыть пароли", "Hide passwords") : L("Показать пароли", "Show passwords"), F_SMALL, over(eye) ? RED : DIM, 2);
        click(eye, [this] { showPass = !showPass; });
        input(c, { x, y + 32, w, 0 }, Setup::NAME, L("Имя", "Name"));
        input(c, { x, y + 94, w, 0 }, Setup::LOGIN, L("Логин, он же папка", "Login, also the folder name"));
        input(c, { x, y + 156, half, 0 }, Setup::PASS, L("Пароль", "Password"));
        input(c, { x + half + 14, y + 156, half, 0 }, Setup::PASS2, L("Ещё раз", "Once more"));
        c.text(x, y + 232, "Wi-Fi", F_SEMI, INK);
        input(c, { x, y + 264, half, 0 }, Setup::SSID, L("Имя сети", "Network name"));
        input(c, { x + half + 14, y + 264, half, 0 }, Setup::KEY, L("Пароль сети", "Network password"));
        c.wrap({ x, y + 338, w, 110 }, L("Можно оставить пустым: тогда всё спросит сама система. На диск ляжет не пароль входа, а его сумма. Пароль Wi-Fi ляжет как есть, система сотрёт этот файл при первом запуске.",
                                        "Leave anything empty and the system will ask. The login password is stored only as a hash. The Wi-Fi password is stored as is, the system erases this file on the first start."), F_SMALL, DIM, 19);
        x = r.x + 18; y = r.y + 14;
        c.text(x, y, L("Что будет в системе", "What the system will have"), F_SEMI, INK);
        for (size_t i = 0; i < FEATURES.size(); ++i)
            tick(c, { x, y + 30 + int(i) * 29, w, 28 }, setup.on[i], L(FEATURES[i].ru, FEATURES[i].en), [this, i] { setup.on[i] = !setup.on[i]; });
        y += 30 + int(FEATURES.size()) * 29 + 12;
        c.fill({ x, y, w, 1 }, 0, LINE);
        tick(c, { x, y + 10, w, 28 }, setup.linux, L("Слой Linux сразу на диск, +0,5 ГБ", "Linux layer right on the disk, +0.5 GB"), [this] { setup.linux = !setup.linux; });
        tick(c, { x, y + 39, w, 28 }, setup.english, L("Язык системы английский", "System language is English"), [this] { setup.english = !setup.english; });
        c.text(x, y + 76, L("Часовой пояс возьму с этого компьютера", "The time zone is taken from this computer"), F_SMALL, DIM);
        std::string bad = setup.problem();
        c.textIn({ PAD, H - 66, 400, 46 }, bad, F_SMALL, RED);
        auto done = [this] { page = PICK; };
        button(c, { W - PAD - 220, H - 66, 220, 46 }, L("Готово", "Done"), true, bad.empty(), done);
        button(c, { W - PAD - 220 - 196, H - 66, 180, 46 }, L("Сбросить", "Reset"), false, true, [this] { setup = Setup(); setup.english = g_english; focus = 0; });
        enter = nullptr;
        if (bad.empty()) enter = escape = done;
    }

    void paintAsk(Canvas& c) {
        const DiskInfo* d = chosenDisk();
        const Edition* e = chosen();
        if (!d || !e) { page = PICK; paintPick(c); return; }
        bool upd = d->yvak && !wipe, inside = !d->removable && !upd;
        hot.clear();
        c.fill({ 0, 0, W, H }, 0, INK, 110);
        Rect r{ 150, 180, 600, inside ? 316 : 262 };
        c.fill({ r.x + 6, r.y + 6, r.w, r.h }, 12, INK);
        c.frame(r, 12, PAPER, INK, 2);
        c.text(r.x + 28, r.y + 24, upd ? L("Обновить систему?", "Update the system?") : L("Стереть диск?", "Erase the disk?"), F_TITLE, INK);
        Rect k{ r.x + 28, r.y + 72, r.w - 56, 58 };
        c.frame(k, 8, CARD, LINE, 1);
        c.icon({ k.x + 8, k.y, 40, k.h }, d->removable ? I_USB : I_DRIVE, true, INK);
        c.textIn({ k.x + 58, k.y + 8, k.w - 170, 22 }, d->name, F_SEMI, INK);
        c.textIn({ k.x + 58, k.y + 31, k.w - 70, 18 }, d->where, F_SMALL, DIM);
        c.textIn({ k.right() - 110, k.y, 96, k.h }, gb(d->size), F_BODY, DIM, 2);
        std::string t = !e->trusted ? L("На образе нет подписи Ывак Inc.: он старше 2.1 или его кто-то изменил. Ставьте, только если знаете, откуда он.", "The image is not signed by Yvak Inc.: it is older than 2.1 or someone changed it. Continue only if you know where it came from.")
                      : upd ? L("Заменю только систему. Файлы, программы и настройки на этом диске останутся.", "Only the system is replaced. Files, apps and settings on this disk stay.")
                            : L("Всё, что на нём есть, пропадёт, вернуть будет нельзя. Проверьте, что это тот диск.", "Everything on it will be gone for good. Make sure this is the right disk.");
        c.wrap({ r.x + 28, r.y + 144, r.w - 56, 50 }, t, F_BODY, INK, 23);
        if (inside) {
            Rect q{ r.x + 28, r.y + 202, r.w - 56, 34 };
            c.frame({ q.x, q.y + 6, 22, 22 }, 5, sure ? RED : CARD, INK, 2);
            if (sure) c.icon({ q.x, q.y + 6, 22, 22 }, I_CHECK, false, 0xFFFFFF);
            c.textIn({ q.x + 34, q.y, q.w - 34, q.h }, L("Это диск внутри компьютера, и я знаю, что он сотрётся", "It is a disk inside the computer and I know it will be erased"), F_BODY, INK);
            click(q, [this] { sure = !sure; });
        }
        auto go = [this, e = *e, d = *d, upd] { start(e, d, upd); };
        bool ok = !inside || sure;
        button(c, { r.right() - 28 - 200, r.bottom() - 66, 200, 42 }, upd ? L("Обновить", "Update") : L("Стереть и поставить", "Erase and install"), true, ok, go);
        button(c, { r.right() - 28 - 200 - 146, r.bottom() - 66, 132, 42 }, L("Отмена", "Cancel"), false, true, [this] { page = PICK; });
        enter = nullptr;                                 // стирать по Enter нельзя
        if (upd) enter = go;
        escape = [this] { page = PICK; };
    }

    void paintWork(Canvas& c) {
        Rect r{ PAD, 134, W - 2 * PAD, 300 };
        listFrame(c, r);
        static const char* const RU[] = { "Готовлю диск", "Записываю систему", "Размечаю место для файлов", "Проверяю записанное", "Заканчиваю" };
        static const char* const EN[] = { "Preparing the disk", "Writing the system", "Formatting space for files", "Checking what was written", "Finishing" };
        std::string t = downloading ? (layer ? L("Скачиваю слой Linux", "Downloading the Linux layer") : L("Скачиваю образ", "Downloading the image")) : (g_english ? EN : RU)[stage];
        if (stop) t = L("Останавливаю", "Stopping");
        c.text(r.x + 32, r.y + 34, t, F_TITLE, INK);
        c.wrap({ r.x + 32, r.y + 78, r.w - 64, 50 }, downloading ? L("Он останется в папке загрузок, второй раз качать не придётся.", "It stays in the downloads folder, so it is downloaded only once.")
                                                                 : L("Не вынимайте диск и не выключайте компьютер.", "Do not unplug the disk or turn off the computer."), F_BODY, DIM, 23);
        Rect b{ r.x + 32, r.y + 140, r.w - 64, 22 };
        c.frame(b, 11, HOVER, INK, 2);
        int w = total ? int(uint64_t(b.w - 8) * std::min(done, total) / total) : 0;
        if (w >= 14) c.fill({ b.x + 4, b.y + 4, w, b.h - 8 }, 7, RED);
        if (total) {
            double sec = std::chrono::duration<double>(Clock::now() - stageStart).count();
            c.textIn({ b.x, b.bottom() + 10, 400, 24 }, std::to_string(std::min(done, total) * 100 / total) + " %", F_SEMI, INK);
            if (!speedFrom || done < speedFrom) speedFrom = done;
            if (sec > 2 && done > speedFrom && done < total) {
                double v = double(done - speedFrom) / sec;
                char s[96];
                int left = int(double(total - std::min(done, total)) / v);
                if (left >= 60) snprintf(s, sizeof s, L("осталось около %d мин", "about %d min left").c_str(), (left + 59) / 60);
                else snprintf(s, sizeof s, L("осталось %d с", "%d s left").c_str(), left);
                c.textIn({ b.right() - 400, b.bottom() + 10, 400, 24 }, gb(uint64_t(v)) + L("/с, ", "/s, ") + s, F_BODY, DIM, 2);
            }
        }
        button(c, { r.x + 32, r.bottom() - 70, 170, 42 }, L("Остановить", "Stop"), false, !stop, [this] { stop = true; }, I_X);
        enter = nullptr;
    }
    uint64_t speedFrom = 0;

    void paintEnd(Canvas& c) {
        bool ok = page == DONE;
        Rect r{ PAD, 134, W - 2 * PAD, 340 };
        listFrame(c, r);
        c.fill({ r.x + 32, r.y + 32, 52, 52 }, 26, ok ? GREEN : RED);
        c.icon({ r.x + 32, r.y + 32, 52, 52 }, ok ? I_CHECK : I_ALERT, true, 0xFFFFFF);
        size_t nl = error.find('\n');
        c.text(r.x + 104, r.y + 42, ok ? (wasUpdate ? L("Система обновлена", "The system is updated") : L("Готово", "Done")) : cancelled ? L("Остановлено", "Stopped") : L("Не вышло", "It did not work"), F_TITLE, INK);
        std::string t = ok && !wasUsb ? L("Записано и проверено. Перезагрузите компьютер и сразу нажимайте F12, F11, F8 или Esc (клавиша зависит от компьютера), в списке выберите этот диск. Чтобы ЫвакОС запускалась сама, поставьте его первым в настройках BIOS.\n\nЕсли диска в списке нет, выключите там же пункт Secure Boot.",
                                          "Written and verified. Restart the computer and press F12, F11, F8 or Esc right away (the key depends on the computer), then choose this disk in the list. To start YvakOS by default, put it first in the BIOS settings.\n\nIf the disk is not in the list, turn off Secure Boot there.")
                      : ok ? L("Записано и проверено. Чтобы запустить: оставьте флешку в компьютере, перезагрузите его и сразу нажимайте F12, F11, F8 или Esc (клавиша зависит от компьютера). В списке выберите эту флешку.\n\nЕсли её в списке нет, выключите в настройках BIOS пункт Secure Boot.",
                               "Written and verified. To start it, keep the drive plugged in, restart the computer and press F12, F11, F8 or Esc right away (the key depends on the computer). Choose this drive in the list.\n\nIf it is not there, turn off Secure Boot in the BIOS settings.")
                           : nl == std::string::npos ? error : error.substr(0, nl) + ". " + error.substr(nl + 1);
        c.wrap({ r.x + 32, r.y + 108, r.w - 64, 160 }, t, F_BODY, INK, 24);
        auto back = [this] { page = PICK; error.clear(); speedFrom = 0; };
        if (ok) {
            button(c, { r.x + 32, r.bottom() - 70, 170, 42 }, L("Закрыть", "Close"), true, true, [] { os::quit(); });
            button(c, { r.x + 218, r.bottom() - 70, 200, 42 }, L("Прошить ещё одну", "Flash another one"), false, true, back);
        } else button(c, { r.x + 32, r.bottom() - 70, 170, 42 }, L("Назад", "Back"), true, true, back);
        enter = back; escape = back;
    }

public:
    explicit Flasher(const char* image) {
        setup.english = g_english;
        spawn([this] { loadCatalog(); });
        spawn([this] { watchDisks(); });
        if (image) addFile(image);
    }
    ~Flasher() override { quit = stop = true; for (auto& t : threads) t.join(); }

    void type(const os::Input& e) {
        std::string& v = setup.field[focus];
        if (e.kind == os::Input::TAB) focus = (focus + 1) % Setup::FIELDS;
        if (e.kind == os::Input::BACKSPACE) { while (!v.empty() && (v.back() & 0xC0) == 0x80) v.pop_back(); if (!v.empty()) v.pop_back(); }
        if (e.kind != os::Input::TEXT) return;
        std::string t = utf8(fs::path(std::u32string(1, char32_t(e.cp))));
        if (v.size() + t.size() <= Setup::limit(Setup::Field(focus))) v += t;
    }
    void input(const os::Input& e) override {
        std::function<void()> act;
        {
            std::lock_guard g(lock);
            touch();
            if (e.kind == os::Input::MOVE || e.kind == os::Input::DOWN) { mx = e.x; my = e.y; }
            if (e.kind == os::Input::DOWN) for (auto& h : hot) if (h.r.has(e.x, e.y)) act = h.act;      // верхний лежит последним
            if (e.kind == os::Input::WHEEL && page == PICK) (mx < W / 2 ? scrollE : scrollD) -= e.y * ROW;
            if (page == SETUP) type(e);
            if (e.kind == os::Input::ENTER) act = enter;
            if (e.kind == os::Input::ESCAPE) act = escape;
        }
        if (act) act();
    }
    bool tick() override { std::lock_guard g(lock); bool d = dirty; dirty = false; return d; }
    bool canClose() override { return !busy; }
    void paint(Canvas& c) override {
        std::lock_guard g(lock);
        hot.clear(); escape = nullptr;
        c.clear(PAPER);
        header(c);
        if (page == PICK || page == ASK) paintPick(c);
        if (page == SETUP) paintSetup(c);
        if (page == ASK) paintAsk(c);
        if (page == WORK) paintWork(c);
        if (page == DONE || page == FAIL) paintEnd(c);
    }
};
}

int runWindow(const char* image) {
    Flasher f(image);
    if (os::window(f, W, H, L("Прошивальщик ЫвакОС", "YvakOS Flasher"))) return 0;
    fprintf(stderr, "%s\n", L("Окно не открылось. Из строки: yvak-flasher list | write ОБРАЗ.iso /dev/ДИСК | update ОБРАЗ.iso /dev/ДИСК",
                              "No window. From the command line: yvak-flasher list | write IMAGE.iso /dev/DISK | update IMAGE.iso /dev/DISK").c_str());
    return 1;
}
