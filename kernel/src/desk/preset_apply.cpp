// ЫвакОС - предустановка: файл ustanovka.txt с раздела данных (формат в lib/preset.hpp).
// Читается, только пока в системе нет ни одного пользователя: положить его на чужую
// настроенную систему и получить вход нельзя. После применения затирается нулями и удаляется.
#include "applist.hpp"
#include "fileutil.hpp"
#include "../apps/shell.hpp"
#include "../drivers/rtc.hpp"
#include "../fs/mount.hpp"
#include "../lib/klog.hpp"
#include "../lib/mutex.hpp"
#include "../lib/preset.hpp"
#include "../lib/string.h"
#include "../net/wifi.hpp"
#include "../profile.hpp"
#include "../ui/locale.hpp"
#include "../version.hpp"

namespace yvak::desk {
namespace {
constexpr const char* PATH = "/home/ustanovka.txt";
int g_badLine = 0;

void destroyFile() {
    MutexGuard g(fs::treeLock());
    fs::Node* f = fs::lookup(PATH, nullptr);
    if (!f) return;
    if (!fs::wipeFile(f)) klog::f("предустановка: файл не затёрся\n");
    if (!fs::remove(f)) klog::f("предустановка: файл не удалился, удалите %s сами\n", PATH);
    fs::sync();
}

void apply(const preset::Preset& p) {
    if (p.ssid[0]) net::wifi::save(p.ssid, p.key);
    if (p.tz != preset::NO_TZ) { setCfgInt("tz", p.tz); rtc::setTzOffset(p.tz); }
    if (p.off[0]) setCfg("admin.off", p.off);
    if (p.login[0] || p.name[0]) {
        shell::createProfile(p.name[0] ? p.name : p.login, p.login[0] ? p.login : p.name, nullptr);
        if (p.pass[0]) setPasswordSum(p.pass);
        else if (p.password[0]) setPassword(p.password);
        setCfg("seen.version", YVAK_VERSION);
    }
    // Язык у каждого пользователя свой, поэтому после создания профиля.
    if (p.lang[0]) { ui::locale::english = p.lang[0] == 'e'; setCfgInt("ui.en", ui::locale::english); }
}
}

int presetBadLine() { return g_badLine; }

void applyOff() { profile::setOff(cfg("admin.off", "")); }

void presetApply() {
    applyOff();
    if (!mount::homeOnDisk() || shell::hasUser()) return;
    char* text = nullptr;
    u64 n = 0;
    {
        MutexGuard g(fs::treeLock());
        fs::Node* f = fs::lookup(PATH, nullptr);
        if (!f || f->isDir) return;
        n = fs::sizeOf(f);
        if (n > (u64)preset::TEXT_MAX) { g_badLine = 1; return; }
        text = static_cast<char*>(allocBytes(n + 1));
        if (!text || fs::readAt(f, 0, text, n) != (i64)n) { if (text) freeBytes(text); return; }
    }
    static preset::Preset p;
    if (preset::parse(text, n, p, g_badLine)) {
        apply(p);
        applyOff();
        destroyFile();
        klog::f("предустановка: применена, пользователь %s, сеть %s, выключено: %s\n",
                p.login[0] || p.name[0] ? shell::userLogin() : "не задан", p.ssid[0] ? "есть" : "нет", p.off[0] ? p.off : "ничего");
    } else klog::f("предустановка: ошибка в строке %d, файл не применён\n", g_badLine);
    sealed::wipe(&p, sizeof(p));
    sealed::wipe(text, n);
    freeBytes(text);
}
}
