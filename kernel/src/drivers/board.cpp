// ЫвакОС - чтение SMBIOS при загрузке (см. board.hpp).
#include "board.hpp"
#include "../mem/vmm.hpp"
#include "../lib/klog.hpp"

namespace yvak::board {
namespace {
smbios::Info g_info;
bool g_known = false, g_mostech = false;
char g_name[2 * smbios::STR + 2];
constexpr u64 MAX_TABLE = 64 * 1024;

bool readAt(u64 phys) {
    if (!phys) return false;
    const u8* e = static_cast<const u8*>(vmm::mapMmio(phys, 64));
    if (!e) return false;
    u64 addr = 0, len = 0;
    if (!smbios::entry(e, addr, len)) return false;
    if (len > MAX_TABLE) len = MAX_TABLE;
    const u8* t = static_cast<const u8*>(vmm::mapMmio(addr, len));
    return t && smbios::parse(t, len, g_info);
}

void makeName() {
    const char* v = g_info.sysVendor;
    const char* p = g_info.product;
    // Многие платы оставляют заводское "To be filled by O.E.M." и "Default string".
    if (smbios::has(v, "o.e.m") || smbios::has(v, "default string")) v = g_info.boardVendor;
    if (smbios::has(p, "o.e.m") || smbios::has(p, "default string")) p = g_info.boardName;
    int k = 0;
    for (const char* s = v; *s && k < (int)sizeof(g_name) - 2; ++s) g_name[k++] = *s;
    if (k && *p) g_name[k++] = ' ';
    for (const char* s = p; *s && k < (int)sizeof(g_name) - 1; ++s) g_name[k++] = *s;
    g_name[k] = 0;
}
}

void init(u64 entry32, u64 entry64) {
    smbios::clear(g_info);
    g_known = readAt(entry64) || readAt(entry32);
    g_mostech = g_known && smbios::isMostech(g_info);
    makeName();
}

void logInfo() {
    if (!g_known) { klog::f("smbios: нет таблиц\n"); return; }
    klog::f("smbios: \"%s\" \"%s\" \"%s\", плата \"%s\" \"%s\", прошивка \"%s\" %s, корпус %d\n",
            g_info.sysVendor, g_info.product, g_info.family, g_info.boardVendor, g_info.boardName,
            g_info.biosVendor, g_info.biosVersion, g_info.chassis);
    if (g_info.hasHotkeyTable)
        klog::f("smbios: Dell hotkey table B2, записей %u\n", (unsigned)g_info.hotkeyCount);
    if (g_mostech) klog::f("smbios: это панель Мостех\n");
}

const smbios::Info& info() { return g_info; }
bool known() { return g_known; }
bool mostech() { return g_mostech; }
bool hasHotkeyTable() { return g_info.hasHotkeyTable; }
int hotkeyCount() { return g_info.hotkeyCount; }
const smbios::HotkeyEntry* hotkeyAt(int index) {
    return index >= 0 && index < (int)g_info.hotkeyCount ? &g_info.hotkeys[index] : nullptr;
}
const char* name() { return g_name; }
}
