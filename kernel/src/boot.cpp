// ЫвакОС - точка входа ядра. (c) Ывак Inc.
// Архитектура: x86-64 (AMD Zen3 / Ryzen 9 5950X), long mode, загрузчик Limine.

#include "limine.h"
#include "framebuffer.hpp"
#include "drivers/hwinfo.hpp"
#include "mem/vmm.hpp"
#include "font.hpp"
#include "icon.hpp"
#include "cpu/gdt.hpp"
#include "cpu/fpu.hpp"
#include "cpu/interrupts.hpp"
#include "cpu/pic.hpp"
#include "cpu/pit.hpp"
#include "mem/pmm.hpp"
#include "mem/heap.hpp"
#include "fs/ramfs.hpp"
#include "fs/gpt.hpp"
#include "power.hpp"
#include "sched/sched.hpp"
#include "drivers/ps2.hpp"
#include "drivers/keyboard.hpp"
#include "drivers/mouse.hpp"
#include "drivers/blk.hpp"
#include "drivers/xhci.hpp"
#include "drivers/hda.hpp"
#include "audio/audio.hpp"
#include "gui/gui.hpp"
#include "apps/program.hpp"
#include "apps/process.hpp"
#include "ai/service.hpp"

// ---- Запросы к загрузчику Limine (в секции .limine_requests) ----

__attribute__((used, section(".limine_requests")))
static volatile LIMINE_BASE_REVISION(3);

__attribute__((used, section(".limine_requests")))
static volatile limine_framebuffer_request framebuffer_request = {
    .id = LIMINE_FRAMEBUFFER_REQUEST, .revision = 0, .response = nullptr,
};

__attribute__((used, section(".limine_requests")))
static volatile limine_hhdm_request hhdm_request = {
    .id = LIMINE_HHDM_REQUEST, .revision = 0, .response = nullptr,
};

__attribute__((used, section(".limine_requests")))
static volatile limine_rsdp_request rsdp_request = {
    .id = LIMINE_RSDP_REQUEST, .revision = 0, .response = nullptr,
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

__attribute__((used, section(".limine_requests_start_marker")))
static volatile LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests_end_marker")))
static volatile LIMINE_REQUESTS_END_MARKER;

namespace {
[[noreturn]] void hcf() {
    asm volatile("cli");
    for (;;) asm volatile("hlt");
}

// Лимит модулей. Раньше стояло 16 - ровно столько, сколько было программ с
// лого и обоями. Всё, что не влезало, молча пропадало: положил пару обоев в
// wallpapers/, а в системе их нет, и никакой ошибки. Теперь запас с головой,
// а массив имён и лимит цикла завязаны на одну константу.
constexpr yvak::u64 MAX_MODULES = 64;
char g_modName[MAX_MODULES][32];

// Это картинка ЫвакОС? (палитра .ыкр = YKR1, фото труколор = YKT2)
bool isImageBlob(const yvak::u8* d, yvak::u64 n) {
    return n >= 8 && d[0] == 'Y' && d[1] == 'K' &&
           ((d[2] == 'R' && d[3] == '1') || (d[2] == 'T' && d[3] == '2'));
}

// Это языковая модель? (см. tools/model2ykm.py)
bool isModelBlob(const yvak::u8* d, yvak::u64 n) {
    return n >= 16 && d[0] == 'Y' && d[1] == 'K' && d[2] == 'M' && d[3] == '1';
}

// Это звук ЫвакОС? (48 кГц стерео 16 бит, см. tools/wav2ykw.py)
bool isSoundBlob(const yvak::u8* d, yvak::u64 n) {
    return n >= 16 && d[0] == 'Y' && d[1] == 'K' && d[2] == 'W' && d[3] == '1';
}

// Совпадает ли начало строки с префиксом.
bool startsWith(const char* s, const char* pre) {
    for (int i = 0; pre[i]; ++i) if (s[i] != pre[i]) return false;
    return true;
}

// Положить модуль в каталог под именем без служебного префикса.
void putStripped(yvak::fs::Node* dir, const char* name, const yvak::u8* data, yvak::u64 size) {
    using namespace yvak;
    char buf[48]; int k = 0;
    for (const char* p = name; *p && k < 47; ++p) buf[k++] = *p;
    buf[k] = 0;
    fs::Node* nf = fs::createFile(dir, buf);
    if (nf) fs::write(nf, reinterpret_cast<const char*>(data), size, false);
}

// Зарегистрировать модули Limine: программы - в реестр программ, картинки - в ФС
// как файлы (папка "Картинки"), чтобы их можно было открыть в "Файлы"/просмотрщике.
// Обои (модули с префиксом "oboi-", см. Makefile) - в папку "Обои": оттуда их
// показывают Настройки.
void registerPrograms() {
    using namespace yvak;
    if (!module_request.response) return;
    auto* resp = module_request.response;
    fs::Node* pics = fs::find(fs::root(), "Картинки");
    if (!pics) pics = fs::mkdir(fs::root(), "Картинки");
    fs::Node* walls = nullptr, *avatars = nullptr, *sounds = nullptr;
    for (u64 i = 0; i < resp->module_count && i < MAX_MODULES; ++i) {
        limine_file* f = resp->modules[i];

        // Настоящее имя ресурса берём из module_string, а НЕ из имени файла.
        // На загрузочном разделе ESP файловая система FAT32, и кириллица там
        // выживает только в длинном имени: "старт.ykw" на диске становится
        // "ZVUK-_~1.YKW", Limine такой модуль не открывает и падает ещё до
        // старта ядра. Поэтому файлы лежат под ASCII-именами (mod01.ykw...),
        // а как их зовут на самом деле - сказано отдельной строкой в конфиге.
        const char* base = f->cmdline;
        if (!base || !base[0]) {                       // на всякий случай - из пути
            base = f->path;
            for (const char* p = f->path; *p; ++p) if (*p == '/') base = p + 1;
        }
        const u8* data = reinterpret_cast<const u8*>(f->address);

        if (isImageBlob(data, f->size)) {                  // картинка -> файл в ФС
            bool isLogo = base[0]=='l'&&base[1]=='o'&&base[2]=='g'&&base[3]=='o'&&(base[4]=='.'||base[4]==0);
            bool isWall = base[0]=='w'&&base[1]=='a'&&base[2]=='l'&&base[3]=='l'&&(base[4]=='.'||base[4]==0);
            const char* dst = isLogo ? "logo.ykt" : (isWall ? "wall.ykt" : nullptr);
            if (dst) {                                      // лого/обои по умолчанию -> в корень ФС
                fs::Node* rf = fs::createFile(fs::root(), dst);
                if (rf) fs::write(rf, reinterpret_cast<const char*>(data), f->size, false);
                continue;
            }
            if (startsWith(base, "oboi-")) {                // сменные обои -> папка "Обои"
                if (!walls) {
                    walls = fs::find(fs::root(), "Обои");
                    if (!walls) walls = fs::mkdir(fs::root(), "Обои");
                }
                putStripped(walls ? walls : fs::root(), base + 5, data, f->size);
                continue;
            }
            if (startsWith(base, "avatar-")) {               // аватарки -> папка "Аватары"
                if (!avatars) {
                    avatars = fs::find(fs::root(), "Аватары");
                    if (!avatars) avatars = fs::mkdir(fs::root(), "Аватары");
                }
                putStripped(avatars ? avatars : fs::root(), base + 7, data, f->size);
                continue;
            }
            char nameExt[40]; int k = 0;                    // прочие картинки -> папка "Картинки"
            for (; base[k] && k < 39; ++k) nameExt[k] = base[k];   // с расширением
            nameExt[k] = 0;
            fs::Node* nf = fs::createFile(pics ? pics : fs::root(), nameExt);
            if (nf) fs::write(nf, reinterpret_cast<const char*>(data), f->size, false);
            continue;
        }

        // Модель - самый крупный модуль в системе (около гигабайта). Её нельзя
        // класть в RAMFS: копия просто не влезет в память. Запоминаем указатель
        // на то, что уже загрузил Limine, и работаем прямо по нему.
        if (isModelBlob(data, f->size)) {
            ai::service::setBlob(data, f->size);
            continue;
        }

        if (isSoundBlob(data, f->size) && startsWith(base, "zvuk-")) {
            if (!sounds) {
                sounds = fs::find(fs::root(), "Звуки");
                if (!sounds) sounds = fs::mkdir(fs::root(), "Звуки");
            }
            putStripped(sounds ? sounds : fs::root(), base + 5, data, f->size);
            continue;
        }

        int j = 0;                                          // программа -> имя без расширения
        for (; base[j] && base[j] != '.' && j < 31; ++j) g_modName[i][j] = base[j];
        g_modName[i][j] = 0;
        program::registerProg(g_modName[i], data, f->size);
    }
}
} // namespace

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
    yvak::icon::init();   // необязательно для загрузки - иконки просто не отрисуются, если формат не распознан

    using namespace yvak;

    // FPU/SSE. Включаем до всего остального: планировщик при создании потоков
    // забирает отсюда эталонное состояние, а модуль ai без этого не считает.
    fpu::init();

    // Системные таблицы и прерывания.
    gdt::init();
    interrupts::init();
    pic::remap();

    // Память.
    pmm::init(hhdm_request.response->offset, memmap_request.response);
    heap::init();
    vmm::init();                       // запомнить корень таблиц ядра (общая верхняя половина)

    // ACPI - для выключения (S5) и перезагрузки.
    if (rsdp_request.response) power::init((yvak::u64)(yvak::usize)rsdp_request.response->address);

    // Двойная буферизация + масштаб интерфейса (теперь, когда есть ОЗУ под back-буфер).
    fb::enableDoubleBuffer();

    // Файловая система: дефолтное дерево в ОЗУ.
    fs::init();
    blk::init();

    // Таймер + прерывания включаем ЗДЕСЬ: USB-инициализация опрашивает PIT (msleep/waitEvent),
    // а на реальном железе ОС грузится с USB-флешки - её надо энумерировать ДО монтирования
    // ФС. Планировщик ещё выключен (g_enabled=false), поэтому onTimer - no-op: безопасно.
    // 1000 Гц, а не 100. Планировщик переключает потоки ровно по этому таймеру,
    // поэтому его частота задаёт задержку ВСЕГО, что живёт в потоках: опрос USB-мыши,
    // долив звукового кольца, кадры оболочки. На 100 Гц поток USB получал управление
    // раз в 10 мс и отдавал накопленные отчёты мыши пачками - курсор дёргался.
    pit::init(1000);           // 1000 Гц
    interrupts::enable();

    // Опрос железа: CPUID, измерение частоты TSC по PIT, счётчики. Строго после
    // включения PIT - без него мерить частоту нечем.
    hw::init();

    // USB (xHCI): энумерация контроллеров и устройств - клавиатура/мышь + загрузочная флешка
    // (mass storage). После этого blk::present() "видит" флешку как блочное устройство.
    xhci::initSync();

    // Монтирование собственного раздела YVAK. При первом старте раздел "сырой" → форматируем.
    if (blk::present() && gpt::init()) {
        gpt::Part yv = gpt::findByName("YVAK");
        if (yv.valid) {
            if (!fs::mount(yv.firstLba, yv.lastLba))   // нет YVKF на разделе
                fs::format(yv.firstLba, yv.lastLba);   //   → первый запуск
        }
    }

    // Реестр программ (модули Limine).
    registerPrograms();

    // Сохранённые чаты с языковой моделью. Строго после монтирования раздела:
    // именно ради этого они и живут на диске - чтобы пережить выключение
    // машины, а не только перезапуск системы.
    ai::service::loadChats();

    // Звук: драйвер HDA + микшер. После registerPrograms, потому что звуки из
    // папки "Звуки" приезжают именно модулями.
    audio::init();

    // Устройства ввода PS/2.
    ps2::init();
    keyboard::init();
    mouse::init();

    // Графическая оболочка (рисуем рабочий стол и окно).
    gui::init();

    // Потоки: gui-поток + пул процессов. Поток 0 - текущий (idle).
    sched::init();
    sched::setName(sched::create(gui::run), "интерфейс");
    sched::setName(sched::create(xhci::thread), "USB");   // опрос HID + сервис очереди blk (initSync уже был)
    if (hda::ready()) sched::setName(sched::create(hda::thread), "звук");
    process::init();                   // пул потоков-исполнителей программ кольца 3

    // Поехали: включаем многозадачность (прерывания уже включены выше).
    sched::start();

    // Этот контекст становится потоком 0 (idle).
    for (;;) asm volatile("hlt");
}
