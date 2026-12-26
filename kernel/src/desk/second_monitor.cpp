// ЫвакОС - включение второго монитора на видеокарте NVIDIA из настроек и при загрузке.
#include "../fs/journal.hpp"
#include "applist.hpp"
#include "../apps/shell.hpp"
#include "../sched/sched.hpp"
#include "../drivers/nvidia.hpp"
#include "../drivers/nvidia_dp.hpp"
#include "../fs/ramfs.hpp"
#include "../cpu/pit.hpp"
#include "../framebuffer.hpp"
#include "../ui/splash.hpp"
#include "fileutil.hpp"
#include "../lib/klog.hpp"
#include "../ui/wm.hpp"

namespace yvak::desk {
namespace {
constexpr u64 BOOT_WAIT_MS = 30000;
constexpr u32 BOOT_POLL_MS = 20;
const char* TRY_MARK = ".запуск";
const char* CE_MARK = ".копировщик";   // своя отметка: зависший копировщик не должен гасить второй монитор

volatile int g_state = SECOND_IDLE;
const char* volatile g_problem = nullptr;
bool g_autoChecked = false;
bool g_silentFailure = false;
volatile bool g_autoStart = false, g_skipped = false;

// Запрос приходит из потока рисования, а разговор с GSP занимает время, поэтому его ведёт
// поток запуска. Он и так живёт вечно.
volatile bool g_wantCursor = false, g_cursorReady = false;
const char* volatile g_cursorProblem = nullptr;
// Копировщик проверяется один раз за загрузку, дальше переключатель только включает вывод.
volatile bool g_wantCe = false, g_ceTried = false;
const char* volatile g_ceProblem = nullptr;

// Журнал курсора ложится рядом с прошивкой: утром курсор отказал, а прочитать
// почему было негде, klog живёт только до выключения.
constexpr u32 CURSOR_LOG_BYTES = 4096;
char g_cursorLog[CURSOR_LOG_BYTES];
u32 g_cursorLogLen = 0;

void logCursor(const char* text) {
    klog::f("nvidia: %s\n", text);
    while (*text && g_cursorLogLen + 2 < CURSOR_LOG_BYTES) g_cursorLog[g_cursorLogLen++] = *text++;
    if (g_cursorLogLen + 1 < CURSOR_LOG_BYTES) g_cursorLog[g_cursorLogLen++] = '\n';
}

void logPower(const char* text) { klog::f("nvidia: %s\n", text); }

// Сон мониторов и яркость по DDC/CI тоже идут через GSP, а значит через этот поток.
// 1 - усыпить, 2 - разбудить; яркость -1 значит "не просили".
volatile int g_wantPower = 0, g_wantBright = -1;

bool firstCard(nvidia::Info& card) {
    nvidia::Info cards[nvidia::MAX_CARDS];
    if (nvidia::probe(cards, nvidia::MAX_CARDS) <= 0) return false;
    card = cards[0];
    return nvidia::gspAlreadyRunning(card);
}

int dpOutputs(const nvidia::Info& card, u32* ids, int cap) {
    nvidia::GspDisplay d = nvidia::gspDisplay(card, logPower);
    int n = 0;
    for (int i = 0; i < d.count && n < cap; ++i)
        if (d.outputs[i].connected && d.outputs[i].displayPort) ids[n++] = d.outputs[i].displayId;
    return n;
}

void handlePower() {
    int want = __atomic_exchange_n(&g_wantPower, 0, __ATOMIC_SEQ_CST);
    nvidia::Info card;
    if (!firstCard(card)) return;
    if (want == 2) { nvidia::dpWakeSlept(card, logPower); return; }
    if (!cfgInt("display.dpSleep", 1)) return;
    u32 ids[nvidia::GSP_MAX_OUTPUTS];
    int n = dpOutputs(card, ids, nvidia::GSP_MAX_OUTPUTS);
    nvidia::dpSleep(card, ids, n, logPower);
}

void handleBrightness() {
    int pct = __atomic_exchange_n(&g_wantBright, -1, __ATOMIC_SEQ_CST);
    if (pct < 0) return;
    nvidia::Info card;
    if (!firstCard(card)) return;
    u32 ids[nvidia::GSP_MAX_OUTPUTS];
    int n = dpOutputs(card, ids, nvidia::GSP_MAX_OUTPUTS), ok = 0;
    for (int i = 0; i < n; ++i) ok += nvidia::dpDdcBrightness(card, ids[i], pct, logPower) ? 1 : 0;
    klog::f("nvidia: яркость %d%%, мониторов DP %d, ответили %d\n", pct, n, ok);
}

void saveCursorLog(const char* problem) {
    if (problem) logCursor(problem);
    else logCursor("курсор включён");
    if (fs::Node* dir = userDir("nvidia")) writeAll(dir, "курсор.log", g_cursorLog, g_cursorLogLen);
}

// Отметка лежит рядом с прошивкой, то есть на разделе данных, и попадает на флешку сразу.
// Раньше это был ключ настроек, а значит снимок всей системы перед каждым запуском карты.
// Теперь и выключение на экране входа не выглядит как зависание: отметку снимает сам поток.
bool triedBefore(const char* name = TRY_MARK) {
    fs::Node* dir = userDir("nvidia");
    return dir && fs::find(dir, name);
}

void markTry(bool on, const char* name = TRY_MARK) {
    fs::Node* dir = userDir("nvidia");
    if (!dir) return;
    fs::Node* mark = fs::find(dir, name);
    if (on && !mark) writeAll(dir, name, "1", 1);
    if (!on && mark) fs::remove(mark);
}

// Проверка копировщика. Если прошлая загрузка застряла посреди неё, в этот раз пропускаем.
void startCopyEngine(bool automatic) {
    g_ceTried = true;
    if (automatic && triedBefore(CE_MARK)) {
        markTry(false, CE_MARK);
        g_ceProblem = "прошлая проверка не закончилась, сейчас пропускаю";
    } else {
        markTry(true, CE_MARK);
        g_ceProblem = shell::enableCopyEngine();
        markTry(false, CE_MARK);
    }
    if (g_ceProblem) klog::f("nvidia: копировщик: %s\n", g_ceProblem);
}

// Запуск GSP занимает секунды и не должен морозить экран. Зависни он, следующая загрузка
// найдёт отметку и не полезет снова.
void bringUpThread() {
    // Всё, что пишет на флешку, живёт здесь: поток интерфейса не имеет права застрять
    // на диске, иначе вместо таймаута вечная заставка.
    bool automatic = g_autoStart;
    g_autoStart = false;
    if (automatic && triedBefore()) {
        markTry(false);
        g_skipped = true;
        g_problem = "Прошлый запуск не закончился, сейчас пропускаю. Включите в настройках.";
        g_state = SECOND_FAILED;
    } else {
        markTry(true);
        // Отметка и журнал на диске до первого касания карты: если машина встанет намертво,
        // следующая загрузка карту пропустит, а в журнале будет видно, докуда дошли.
        journal::flush();
        g_problem = shell::enableSecondMonitor();
        g_state = g_problem ? SECOND_FAILED : SECOND_DONE;
        markTry(false);
    }
    if (!g_problem && cfgInt("display.hwCursor", 0)) g_wantCursor = true;
    if (!g_problem && cfgInt("display.copyEngine", 0)) startCopyEngine(automatic);
    for (;;) {
        if (g_wantCe) {
            g_wantCe = false;
            if (!g_ceTried) startCopyEngine(false);
            else nvidia::ceSetPresent(true);
        }
        if (g_wantCursor) {
            g_wantCursor = false;
            g_cursorProblem = nvidia::dispCursorEnable(logCursor);
            g_cursorReady = !g_cursorProblem;
            saveCursorLog(g_cursorProblem);
        }
        if (g_wantPower) handlePower();
        if (g_wantBright >= 0) handleBrightness();
        sched::nap(50);
    }
}

void checkAutoStart() {
    if (g_autoChecked) return;
    g_autoChecked = true;
    if (!cfgInt("display.gpuAuto", 1)) return;
    nvidia::Info cards[nvidia::MAX_CARDS];
    int n = nvidia::probe(cards, nvidia::MAX_CARDS);
    bool ours = false;
    for (int i = 0; i < n; ++i) ours = ours || (cards[i].mmioOk && nvidia::driverSupports(cards[i].chip.chipset));
    if (!ours) return;
    // Старая карта или нет файлов прошивки: каждая загрузка не должна ругаться.
    g_autoStart = true;
    secondMonitorStart();
    g_silentFailure = true;
}

bool startsWith(const char* text, const char* head) {
    while (*head) if (*text++ != *head++) return false;
    return true;
}

bool expectedFailure(const char* problem) {
    return !problem || startsWith(problem, "Прошивка не готова") || startsWith(problem, "нет подключённого");
}

// Карта уже показывает родной кадр, а заставка ещё пишет в старый: забираю экраны сразу,
// не дожидаясь конца потока, иначе монитор постоял бы чёрным.
void takeOutputs() {
    fb::endSharedScreen();
    if (fb::attachPendingOutput()) loadDisplayLayout();
    fb::beginSharedScreen();
    ui::splash::repaint();
}
}

int secondMonitorState() { return g_state; }

void secondMonitorStart() {
    if (g_state == SECOND_RUNNING || g_state == SECOND_DONE) return;
    g_silentFailure = false;
    int id = sched::create(bringUpThread, 256 * 1024);
    if (id < 0) return;
    sched::setName(id, "Второй монитор");
    g_state = SECOND_RUNNING;
}

void secondMonitorBoot() {
    // Три загрузки подряд 2 декабря встали тут без единой строки в журнале. Сбрасываем
    // его до видеокарты, чтобы следующий такой случай было чем разобрать.
    journal::flush();
    checkAutoStart();
    if (g_state != SECOND_RUNNING) return;
    u64 deadline = pit::ticks() + BOOT_WAIT_MS;
    while (g_state == SECOND_RUNNING && pit::ticks() < deadline) {
        if (fb::outputPending()) takeOutputs();
        ui::splash::step(BOOT_POLL_MS);
        sched::nap(BOOT_POLL_MS);
    }
    if (fb::outputPending()) takeOutputs();
}

void gpuFeatureSet(const char* key, bool on) {
    setCfgInt(key, on ? 1 : 0);
    gpuFeaturesApply();
}

void gpuFeaturesApply() {
    if (g_state != SECOND_DONE) return;
    bool cursor = cfgInt("display.hwCursor", 0) != 0;
    if (cursor && !g_cursorReady && !g_cursorProblem) g_wantCursor = true;
    wm::setHardwareCursor(cursor && g_cursorReady);
    bool vsync = cfgInt("display.vsync", 0) != 0;
    if (vsync != wm::vsync()) wm::setVsync(vsync);
    wm::setVideoPlanes(cfgInt("display.planes", 0) != 0);
    bool ce = cfgInt("display.copyEngine", 0) != 0;
    if (!ce) nvidia::ceSetPresent(false);
    else if (!nvidia::cePresentOn() && !g_ceProblem) g_wantCe = true;
}

void gpuMonitorsPower(bool on) { if (g_state == SECOND_DONE) g_wantPower = on ? 2 : 1; }
void gpuMonitorsBrightness(int percent) { if (g_state == SECOND_DONE) g_wantBright = percent < 0 ? 0 : percent > 100 ? 100 : percent; }

const char* gpuCursorProblem() { return g_cursorProblem; }
const char* gpuCeProblem() { return g_ceProblem; }

// Только из потока рисования: тут уведомления.
void secondMonitorPoll() {
    static int reported = SECOND_IDLE;
    checkAutoStart();
    static bool cursorSeen = false;
    if (g_cursorReady != cursorSeen) { cursorSeen = g_cursorReady; gpuFeaturesApply(); }
    if (g_state == reported || g_state == SECOND_RUNNING) return;
    reported = g_state;
    gpuFeaturesApply();
    if (g_state == SECOND_DONE && g_silentFailure) return;
    // Молчу только о том, что нормально для этой машины. Настоящий отказ автозапуска прятать
    // нельзя: из-за этого сломанный запуск выглядел как быстрая загрузка без второго экрана.
    if (g_state == SECOND_FAILED && g_silentFailure && expectedFailure(g_problem)) return;
    g_silentFailure = false;
    if (g_skipped) { notify("Второй монитор", g_problem, "monitor", N_WARN); return; }
    if (g_state == SECOND_DONE) notify("Второй монитор", "Экран подключён.", "monitor", N_OK);
    else if (!g_silentFailure) notify("Второй монитор", g_problem ? g_problem : "Не включился", "monitor", N_ERROR);
}
}
