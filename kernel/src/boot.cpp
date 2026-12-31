// ЫвакОС - точка входа ядра. (c) Ывак Inc.

#include "lib/bootwatch.hpp"
#include "ydk/loader.hpp"
#include "version.hpp"
#include "cpu/smp.hpp"
#include "limine.h"
#include "framebuffer.hpp"
#include "drivers/hwinfo.hpp"
#include "drivers/board.hpp"
#include "mem/vmm.hpp"
#include "font.hpp"
#include "icon.hpp"
#include "lx/lx.hpp"
#include "cpu/gdt.hpp"
#include "cpu/fpu.hpp"
#include "cpu/interrupts.hpp"
#include "cpu/pic.hpp"
#include "cpu/pit.hpp"
#include "mem/pmm.hpp"
#include "mem/meminfo.hpp"
#include "mem/heap.hpp"
#include "fs/ramfs.hpp"
#include "fs/writeback.hpp"
#include "fs/paths.hpp"
#include "fs/gpt.hpp"
#include "fs/part.hpp"
#include "fs/mount.hpp"
#include "power.hpp"
#include "sched/sched.hpp"
#include "drivers/ps2.hpp"
#include "drivers/keyboard.hpp"
#include "drivers/mouse.hpp"
#include "drivers/blk.hpp"
#include "drivers/xhci.hpp"
#include "drivers/usb2.hpp"
#include "net/net.hpp"
#include "lib/klog.hpp"
#include "lib/string.h"
#include "fs/journal.hpp"
#include "vpn/vpn.hpp"
#include "acpi/acpi.hpp"
#include "cpu/idle.hpp"
#include "drivers/hda.hpp"
#include "audio/audio.hpp"
#include "gui/gui.hpp"
#include "ui/splash.hpp"
#include "apps/program.hpp"
#include "apps/process.hpp"
#include "ai/service.hpp"
#include "profile.hpp"
#include "fs/linuxpack.hpp"
#include "update/update.hpp"

__attribute__((used, section(".limine_requests")))
static volatile LIMINE_BASE_REVISION(3);

__attribute__((used, section(".limine_requests")))
static volatile limine_framebuffer_request framebuffer_request = {
    .id = LIMINE_FRAMEBUFFER_REQUEST, .revision = 1, .response = nullptr,
};

__attribute__((used, section(".limine_requests")))
static volatile limine_hhdm_request hhdm_request = {
    .id = LIMINE_HHDM_REQUEST, .revision = 0, .response = nullptr,
};

__attribute__((used, section(".limine_requests")))
static volatile LIMINE_MP(request) mp_request = {
#ifdef LIMINE_MP_REQUEST
    .id = LIMINE_MP_REQUEST,
#else
    .id = LIMINE_SMP_REQUEST,
#endif
    .revision = 0,
    .response = nullptr,
    .flags = 0
};

__attribute__((used, section(".limine_requests")))
static volatile limine_rsdp_request rsdp_request = {
    .id = LIMINE_RSDP_REQUEST, .revision = 0, .response = nullptr,
};

__attribute__((used, section(".limine_requests")))
static volatile limine_smbios_request smbios_request = {
    .id = LIMINE_SMBIOS_REQUEST, .revision = 0, .response = nullptr,
};

__attribute__((used, section(".limine_requests")))
static volatile limine_memmap_request memmap_request = {
    .id = LIMINE_MEMMAP_REQUEST, .revision = 0, .response = nullptr,
};

__attribute__((used, section(".limine_requests")))
static volatile limine_module_request module_request = {
    .id = LIMINE_MODULE_REQUEST, .revision = 0, .response = nullptr,
    .internal_module_count = 0, .internal_modules = nullptr,
};

// Строка загрузчика: в ней профиль сборки (profile=text и т.п.).
__attribute__((used, section(".limine_requests")))
static volatile limine_executable_cmdline_request cmdline_request = {
    .id = LIMINE_EXECUTABLE_CMDLINE_REQUEST, .revision = 0, .response = nullptr,
};

// Файл ядра: по нему видно, с какого диска загрузились (GUID диска в GPT).
__attribute__((used, section(".limine_requests")))
static volatile limine_kernel_file_request exefile_request = {
    .id = LIMINE_KERNEL_FILE_REQUEST, .revision = 0, .response = nullptr,
};

__attribute__((used, section(".limine_requests_start_marker")))
static volatile LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests_end_marker")))
static volatile LIMINE_REQUESTS_END_MARKER;

namespace {
[[noreturn]] void hcf() {
    asm volatile("cli");
    for (;;) asm volatile("hlt");
}

// Обои едут по четыре размера на картинку, модулей быстро становится много.
constexpr yvak::u64 MAX_MODULES = 256;
char g_modName[MAX_MODULES][32];

bool isImageBlob(const yvak::u8* d, yvak::u64 n) {
    return n >= 8 && d[0] == 'Y' && d[1] == 'K' &&
           ((d[2] == 'R' && d[3] == '1') || (d[2] == 'T' && d[3] == '2'));
}

bool isModelBlob(const yvak::u8* d, yvak::u64 n) {
    return n >= 16 && d[0] == 'Y' && d[1] == 'K' && d[2] == 'M' && d[3] == '1';
}

bool isSoundBlob(const yvak::u8* d, yvak::u64 n) {
    return n >= 16 && d[0] == 'Y' && d[1] == 'K' && d[2] == 'W' && d[3] == '1';
}

bool startsWith(const char* s, const char* pre) {
    for (int i = 0; pre[i]; ++i) if (s[i] != pre[i]) return false;
    return true;
}

void putStripped(yvak::fs::Node* dir, const char* name, const yvak::u8* data, yvak::u64 size) {
    using namespace yvak;
    char buf[48]; int k = 0;
    for (const char* p = name; *p && k < 47; ++p) buf[k++] = *p;
    buf[k] = 0;
    if (!dir) return;
    fs::Node* nf = fs::createFile(dir, buf);
    // Без копии: модуль и так лежит в памяти всю работу системы.
    if (nf) { fs::borrow(nf, reinterpret_cast<const char*>(data), size); nf->flags |= fs::NF_VOLATILE; }
}

bool isPackBlob(const yvak::u8* d, yvak::u64 n) {
    return n > 8 && d[0] == 'Y' && d[1] == 'P' && d[2] == 'A' && d[3] == 'K';
}

// Распаковывает пакет в /usr/share: внутри лежат документация, примеры и
// всё, что проще держать обычными файлами, а не строками в коде.
void unpackPack(const yvak::u8* d, yvak::u64 n) {
    using namespace yvak;
    auto rd32 = [](const u8* p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); };
    auto rd16 = [](const u8* p) { return (u16)((u16)p[0] | ((u16)p[1] << 8)); };
    u64 off = 4;
    if (off + 4 > n) return;
    u32 count = rd32(d + off); off += 4;
    for (u32 i = 0; i < count; ++i) {
        if (off + 2 > n) return;
        u16 plen = rd16(d + off); off += 2;
        if (off + plen + 4 > n || plen > 200) return;
        char path[256];
        for (u16 k = 0; k < plen; ++k) path[k] = (char)d[off + k];
        path[plen] = 0;
        off += plen;
        u32 size = rd32(d + off); off += 4;
        if (off + size > n) return;

        char dirPart[256];
        int cut = -1;
        for (int k = 0; path[k]; ++k) if (path[k] == '/') cut = k;
        fs::Node* dir;
        const char* base = path;
        if (cut >= 0) {
            for (int k = 0; k < cut; ++k) dirPart[k] = path[k];
            dirPart[cut] = 0;
            char full[300] = "/usr/share/";
            int k = 11;
            for (int j = 0; dirPart[j] && k < 299; ++j) full[k++] = dirPart[j];
            full[k] = 0;
            dir = fs::mkdirs(full);
            base = path + cut + 1;
        } else dir = fs::mkdirs("/usr/share");
        if (!dir) { off += size; continue; }
        fs::Node* nf = fs::createFile(dir, base);
        if (nf) {
            fs::borrow(nf, reinterpret_cast<const char*>(d + off), size);
            nf->flags |= fs::NF_VOLATILE;
        }
        off += size;
    }
}

// Подключить корень Linux в фоне и уснуть: потоки у нас не завершаются. Кто
// попросит корень раньше (браузер, VPN), подождёт тот же замок в linuxpack::mountAll.
[[noreturn]] void linuxPackThread() {
    yvak::linuxpack::mountAll();
    for (;;) yvak::sched::nap(3600 * 1000);
}

void startLinuxPack() {
    int t = yvak::sched::create(linuxPackThread, 64 * 1024);
    if (t >= 0) yvak::sched::setName(t, "корень Linux");
}

void registerPrograms() {
    using namespace yvak;
    if (!module_request.response) return;
    auto* resp = module_request.response;
    fs::Node* pics = fs::mkdirs(paths::PICTURES);
    fs::Node* share = fs::mkdirs(paths::SHARE);
    fs::Node* walls = fs::mkdirs(paths::BACKGROUNDS);
    fs::Node* avatars = fs::mkdirs(paths::FACES);
    fs::Node* sounds = fs::mkdirs(paths::SOUNDS);
    fs::Node* bin = fs::mkdirs("/bin");
    if (resp->module_count > MAX_MODULES)
        klog::f("модули: %u из %u, лишние пропущены\n", (unsigned)MAX_MODULES, (unsigned)resp->module_count);
    for (u64 i = 0; i < resp->module_count && i < MAX_MODULES; ++i) {
        limine_file* f = resp->modules[i];

        if (f->cmdline && startsWith(f->cmdline, "ydk:")) {
            ydk::loadBootDriver(static_cast<const u8*>(f->address), f->size);
            continue;
        }
        const char* base = f->cmdline;
        if (!base || !base[0]) {
            base = f->path;
            for (const char* p = f->path; *p; ++p) if (*p == '/') base = p + 1;
        }
        const u8* data = reinterpret_cast<const u8*>(f->address);

        // Набор обоев едет сжатым: в несжатом виде версия под 4K весила бы 44 МБ.
        if (f->size > 2 && data[0] == 0xFF && data[1] == 0xD8 && startsWith(base, "oboi-")) {
            putStripped(walls, base + 5, data, f->size);
            continue;
        }

        if (isImageBlob(data, f->size)) {
            bool isLogo = base[0]=='l'&&base[1]=='o'&&base[2]=='g'&&base[3]=='o'&&(base[4]=='.'||base[4]==0);
            bool isWall = base[0]=='w'&&base[1]=='a'&&base[2]=='l'&&base[3]=='l'&&(base[4]=='.'||base[4]==0);
            if (isLogo) { putStripped(share, "logo.ykt", data, f->size); continue; }
            if (startsWith(base, "yvakOS.") || startsWith(base, "yvakinc.")) { putStripped(share, base, data, f->size); continue; }
            if (isWall) { putStripped(walls, "Шестерёнки.ykt", data, f->size); continue; }
            if (startsWith(base, "oboi-")) { putStripped(walls, base + 5, data, f->size); continue; }
            if (startsWith(base, "avatar-")) { putStripped(avatars, base + 7, data, f->size); continue; }
            putStripped(pics, base, data, f->size);
            continue;
        }

        if (isPackBlob(data, f->size)) { unpackPack(data, f->size); continue; }

        if (isModelBlob(data, f->size)) {
            ai::service::setBlob(data, f->size);
            continue;
        }

        if (isSoundBlob(data, f->size) && startsWith(base, "zvuk-")) { putStripped(sounds, base + 5, data, f->size); continue; }

        int j = 0;
        for (; base[j] && base[j] != '.' && j < 31; ++j) g_modName[i][j] = base[j];
        g_modName[i][j] = 0;
        program::registerProg(g_modName[i], data, f->size);
        if (fs::Node* e = bin ? fs::createFile(bin, g_modName[i]) : nullptr) {
            e->flags |= fs::NF_VOLATILE;
            e->mode = 0755;
        }
    }
}
}

extern "C" void yvak_run_ctors();

extern "C" [[noreturn]] void kmain() {
    if (!LIMINE_BASE_REVISION_SUPPORTED) hcf();

    if (framebuffer_request.response == nullptr ||
        framebuffer_request.response->framebuffer_count < 1 ||
        hhdm_request.response == nullptr ||
        memmap_request.response == nullptr) {
        hcf();
    }

    limine_framebuffer* lfb = framebuffer_request.response->framebuffers[0];
    if (!yvak::fb::init(lfb)) hcf();
    if (!yvak::font::init()) hcf();
    yvak::icon::init();

    using namespace yvak;

    fpu::init();

    gdt::init();
    interrupts::init();
    lx::initCpu(0);           // инструкция syscall для программ Linux
    pic::remap();

    pmm::init(hhdm_request.response->offset, memmap_request.response);
    heap::init();
    vmm::init();
    yvak_run_ctors();
    // Профиль нужен раньше заставки: у Ывак-95 и Табло она своя.
    profile::init(cmdline_request.response ? static_cast<const char*>(cmdline_request.response->cmdline) : nullptr);
    update::init(cmdline_request.response ? static_cast<const char*>(cmdline_request.response->cmdline) : nullptr);

    if (rsdp_request.response) power::init((yvak::u64)(yvak::usize)rsdp_request.response->address);
    if (cmdline_request.response) {
        const char* line = static_cast<const char*>(cmdline_request.response->cmdline);
        if (profile::hasWord(line, "idle=hlt")) idle::limit(idle::Sleep::HLT);
        if (profile::hasWord(line, "idle=c1")) idle::limit(idle::Sleep::LIGHT);
        if (profile::hasWord(line, "idle=deep")) idle::limit(idle::Sleep::DEEP);
    }
    // acpi=off в строке загрузчика: ни перехода, ни разбора AML.
    if (cmdline_request.response && profile::hasWord(static_cast<const char*>(cmdline_request.response->cmdline), "acpi=off")) acpi::disable();
    else power::enterAcpiMode();
    if (smbios_request.response)
        board::init((u64)(usize)smbios_request.response->entry_32, (u64)(usize)smbios_request.response->entry_64);

    fb::initOutputs(framebuffer_request.response);
    fb::enableDoubleBuffer();
    if (cmdline_request.response && profile::hasWord(static_cast<const char*>(cmdline_request.response->cmdline), "splash=slow")) ui::splash::slowDown();
    ui::splash::show("Запуск ядра", 5);

    // Таймер идёт раньше дисков: шестерню на заставке крутит он, а опрос дисков
    // на настоящем железе бывает самым долгим шагом всей загрузки.
    pit::init(1000);
    interrupts::enable();
    // 8254 на новых платах бывает выключен, и тогда раньше всё вставало на шаге
    // "Оборудование" в ожидании первого тика. Тогда тикает локальный APIC.
    bool pitDead = !pit::alive(100);
    bool apicTick = pitDead && smp::startBspTick(1000);
    if (pitDead) ui::splash::show(apicTick ? "Таймер APIC" : "Таймер не идёт", 6);

    fs::init();
    blk::init();
    ui::splash::show("Диски", 10);

    klog::init();
    klog::f(YDRO_VERSION_FULL " (" YVAK_VERSION_FULL "): ядро запущено\n");
    klog::f("сборка: %s (profile=%s)\n", profile::info().name, profile::info().key);
    klog::f("таймер ACPI: порт 0x%x, %u бит\n", (unsigned)power::pmTimerPort(), power::pmTimerBits());
    klog::f("режим ACPI: %s\n", power::acpiModeText());
    power::logOff();
    board::logInfo();
    if (pitDead) klog::f(apicTick ? "таймер: 8254 молчит, тикает локальный APIC\n"
                                   : "таймер: 8254 молчит, APIC выключен, тиков нет\n");

    ui::splash::show(board::mostech() ? "Оборудование: панель Мостех" : "Оборудование", 17);
    hw::init();
    klog::f("Ыпамять: %llu МиБ, свободно %llu МиБ\n", (unsigned long long)(pmm::totalBytes() >> 20),
            (unsigned long long)((pmm::totalBytes() - meminfo::used()) >> 20));

    ui::splash::show("Шина USB", 28);
    xhci::initSync();
    usb2::init();

    // GUID диска, с которого Limine загрузил ядро. С ним системным станет именно он,
    // а не первый диск с YVAK: после установки на SSD флешка и SSD устроены одинаково.
    u8 bootGuid[16] = {};
    bool haveBootGuid = false, fromDisc = false;
    if (exefile_request.response && exefile_request.response->kernel_file) {
        const limine_uuid& g = exefile_request.response->kernel_file->gpt_disk_uuid;
        memcpy(bootGuid, &g, 16);
        fromDisc = exefile_request.response->kernel_file->media_type == LIMINE_MEDIA_TYPE_OPTICAL;
        for (u8 b : bootGuid) haveBootGuid = haveBootGuid || b;
    }
    auto isBootDisk = [&](int d) {
        static u8 sec[512];
        return blk::readDev(d, 1, sec, 1) && !memcmp(sec, "EFI PART", 8) && !memcmp(sec + 56, bootGuid, 16);
    };
    int devsSeen = 0;
    auto mountYvak = [&devsSeen, &haveBootGuid, &isBootDisk](int waited) -> bool {
        devsSeen = 0;
        // Есть GUID и такой диск виден: смотрим только его. Нет - как раньше, первый с YVAK.
        int only = -1;
        if (haveBootGuid)
            for (int d = 0; d < blk::MAX_DEV && only < 0; ++d) if (blk::info(d).present && isBootDisk(d)) only = d;
        for (int d = 0; d < blk::MAX_DEV; ++d) {
            if (only >= 0 && d != only) { if (blk::info(d).present) ++devsSeen; continue; }
            blk::Info bi = blk::info(d);
            if (!bi.present) continue;
            ++devsSeen;
            part::Part ps[part::MAX_PARTS];
            int np = part::scan(d, ps, part::MAX_PARTS);
            klog::f("YVAK: %d мс, диск %d \"%s\", секторов %llu, таблица %s, разделов %d\n",
                    waited, d, bi.model, bi.sectors, part::tableName(d), np);
            for (int i = 0; i < np; ++i)
                klog::f("YVAK:   раздел %d \"%s\", с %llu, %llu секторов, ФС %d%s%s\n",
                        ps[i].index, ps[i].name, ps[i].first, ps[i].count, (int)ps[i].fs,
                        ps[i].esp ? ", EFI" : "", ps[i].yvak ? ", это YVAK" : "");
            for (int i = 0; i < np; ++i) {
                if (!ps[i].yvak) continue;
                blk::setSystemDev(d);
                u64 last = ps[i].first + ps[i].count - 1;
                bool ok = fs::mount(ps[i].first, last);
                klog::f("YVAK: %s\n", ok ? "снимок прочитан" : "снимка нет, размечаю заново");
                if (!ok) fs::format(ps[i].first, last);
                return true;
            }
        }
        klog::f("YVAK: %d мс, раздела нет%s\n", waited, xhci::pending() ? ", USB ещё отвечает, уродина." : "");
        return false;
    };
    ui::splash::show("Системный раздел", 35);
    bool sysMounted = mountYvak(0);

    // Флешка на живом железе отвечает не сразу, иногда очень не сразу.
    // Пока ни одного диска не видно, ждём долго: без своего раздела система забудет всё.
    // С диска или ISO в виртуальной машине своего раздела обычно и нет: там 20 с ждать нечего.
    const int patience = fromDisc ? 4000 : 20000;
    for (int waited = 500; !sysMounted && waited <= patience; waited += 500) {
        if (waited > 6000 && devsSeen && !xhci::pending()) break;
        ui::splash::show("Ищу системный раздел", 35 + waited / 1000);
        // Без xHCI его rescanFor сразу выходит: тогда ждём на USB 2.0, иначе 20 с пролетали мгновенно.
        if (usb2::controllers()) { u64 t0 = pit::ticks(); xhci::rescanFor(100); u64 hz = pit::hz() ? pit::hz() : 100;
                                   u64 spent = (pit::ticks() - t0) * 1000 / hz; usb2::rescanFor(spent < 500 ? 500 - spent : 0); }
        else xhci::rescanFor(500);
        sysMounted = mountYvak(waited);
    }
    if (!sysMounted) klog::f("YVAK: системный раздел не найден, работаю без него, так трудно воткнуть флешку?\n");

    // Домашняя папка живёт прямо на флешке: файлы пишутся сразу, а не ждут снимка.
    ui::splash::show("Домашняя папка", 43);
    if (mount::mountHome() && sysMounted) fs::saveToDisk();
    // Корень Linux с раздела EFI (браузер, видео) подключается отдельным потоком после
    // старта, см. startLinuxPack: на медленном диске его таблицы читались 11 с загрузки.

    ui::splash::show("Программы", 49);
    registerPrograms();

    ai::service::loadChats();

    ui::splash::show("Звук", 56);
    audio::init();
    klog::f("ЫвакЗвук: %s\n", audio::deviceName());

    ui::splash::show("Сеть", 59);
    net::init();

    ui::splash::show("Клавиатура и тачпад", 63);
    ps2::init();
    keyboard::init();
    mouse::init();

    ui::splash::show("Интерфейс", 70);
    // Заставку закрывает поток интерфейса: ему ещё ждать видеокарту, а тут планировщика нет.
    gui::init();
    ui::splash::handOver();

    sched::init();
    // Журнал ядра на раздел данных: всё с начала загрузки (курсор с нуля) и дальше раз в 3 с.
    // Только после sched::init: он обнуляет таблицу потоков.
    journal::start();
    fs::startWriteback();
    // Встанет загрузка - сторож через 50 с покажет журнал прямо на экране.
    bootwatch::start();
    // VPN: сам решит по /home/.vpn/state.txt, включаться ли.
    vpn::start();
    startLinuxPack();
    // ACPI целиком (батарея, крышка, события EC): фоном, через 3 с.
    acpi::start();
    sched::setName(sched::create(gui::run, 512 * 1024), "интерфейс");
    sched::setName(sched::create(xhci::thread), "USB");
    if (usb2::controllers()) sched::setName(sched::create(usb2::thread), "USB 2.0");
    net::startThread();
    if (hda::ready()) sched::setName(sched::create(hda::thread), "звук");
    process::init();

    // Простой и частота: до запуска остальных ядер, они сразу уходят в idle::loop.
    idle::init(mp_request.response ? (int)mp_request.response->cpu_count : 1);
    smp::start(const_cast<const void*>(reinterpret_cast<const volatile void*>(mp_request.response)));
    sched::start();

    // Холостой поток первого ядра: глубокий сон до ближайшего прерывания.
    idle::loop();
}
