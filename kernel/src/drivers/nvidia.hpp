// ЫвакОС - видеокарты NVIDIA. Пока только опрос: драйвер находит карту и читает, что
// она о себе говорит, ни разу ничего в неё не записав. Экран на ней держит прошивка
// материнской платы, и случайная запись погасила бы единственный рабочий монитор.
#pragma once
#include "nvidia_disp_hw.hpp"
#include "nvidia_firmware.hpp"
#include "nvidia_gsp.hpp"
#include "nvidia_id.hpp"
#include "nvidia_vbios.hpp"
#include "pci.hpp"

namespace yvak::nvidia {
struct Info {
    bool found = false;
    pci::Device pci;
    yvak::u64 bar0 = 0, bar1 = 0, bar3 = 0;
    bool memoryDecode = false;
    bool mmioOk = false;
    yvak::u32 boot0 = 0, boot42 = 0;
    ChipId chip;
    RomInfo rom;
};

constexpr int MAX_CARDS = 4;

// Заполняет out и возвращает, сколько карт нашлось. Читает только по запросу, а не
// при загрузке: если какая-то карта зависнет на чтении, система всё равно поднимется.
int probe(Info* out, int max);

// Читает ROM карты в buf, пока не встретит последний образ. Возвращает, сколько байт
// прочитано; layout описывает образы. Окно отдаёт данные медленно, поэтому читаю
// кусками и уступаю процессор, чтобы интерфейс не замирал.
// Снимок состояния карты перед запуском GSP. Только чтение; обращение к выключенному
// блоку карта не роняет, а отвечает заглушкой 0xBADxxxxx.
StateRegs readState(const Info& card);

// Предохранитель версии подписи для программы ucodeId на GSP.
yvak::u32 readGspFuse(const Info& card, yvak::u8 ucodeId);
// То же для SEC2, на нём работает booter.
yvak::u32 readSec2Fuse(const Info& card, yvak::u8 ucodeId);

struct FwsecRun {
    bool ok = false;
    const char* problem = nullptr;
    yvak::u32 mailbox0 = 0, mailbox1 = 0, cpuctl = 0, frtsError = 0, wpr2Lo = 0, wpr2Hi = 0;
    yvak::u32 frtsErrorBefore = 0;
};
using FwsecLog = void (*)(const char*);

// Первая и пока единственная запись в карту. Запускает подготовленный buildFwsecImage
// код на GSP. log вызывается перед каждым шагом, чтобы след остался даже при зависании.
FwsecRun runFwsec(const Info& card, const FwsecInfo& f, const FwsecPlan& plan, const yvak::u8* image, FwsecLog log);

struct GspFiles {
    const yvak::u8* gsp = nullptr;
    const yvak::u8* bootloader = nullptr;
    const yvak::u8* booter = nullptr;
    yvak::u64 gspSize = 0, bootloaderSize = 0, booterSize = 0;
};

struct GspRun {
    bool ok = false;
    const char* problem = nullptr;
    char name[64] = {};
    yvak::u32 sec2Mailbox0 = 0, sec2Mailbox1 = 0, gspMailbox0 = 0;
    yvak::u32 riscvCpuctl = 0, bootStage3 = 0, messages = 0;
};

struct GspLogs {
    const yvak::u8* init = nullptr;
    const yvak::u8* intr = nullptr;
    const yvak::u8* rm = nullptr;
    yvak::u64 size = 0;
};

// Собирает всё в памяти и в карту не пишет. Возвращает причину отказа или nullptr.
const char* gspPrepare(const Info& card, const GspFiles& files, const FbLayout& layout);
// GSP уже работает: запускали в этой загрузке или карту не обесточивали после прошлой.
bool gspAlreadyRunning(const Info& card);
void gspEarlySetup(const Info& card);
// Запуск. К этому моменту WPR2 уже должна стоять, log вызывается перед каждым шагом.
GspRun gspBoot(const Info& card, FwsecLog log);
// Десять секунд после запуска: забирает сообщения и пишет отметки в журнал.
void gspWatch(FwsecLog log);
// Что видно с нашей стороны: режим BAR1 и доходит ли запись в кадр до видеопамяти.
void gspDisplayProbe(const Info& card, FwsecLog log, const char* stage);
constexpr int GSP_MAX_OUTPUTS = 8;

struct GspOutput {
    yvak::u32 displayId = 0, protocol = 0, connector = 0, width = 0, height = 0, widthMm = 0, heightMm = 0;
    bool connected = false, litByVbios = false, edidRead = false, displayPort = false;
    int head = -1;
    yvak::u32 maxHz = 0;          // предел режима для выхода: TMDS или ёмкость линии DP
    char name[14] = {};
    DisplayTiming timing;
};

struct GspDisplay {
    const char* problem = nullptr;
    yvak::u32 heads = 0, headMask = 0, supported = 0, connected = 0;
    int count = 0;
    GspOutput outputs[GSP_MAX_OUTPUTS];
};

// Опрос выходов через GSP, только вопросы: каналы дисплея не создаются. Работает после
// удачного gspBoot и повторяется сколько угодно раз.
GspDisplay gspDisplay(const Info& card, FwsecLog log);

struct SecondScreen {
    bool ok = false;
    const char* problem = nullptr;
    yvak::u32 width = 0, height = 0;
};

// Создаёт каналы дисплея, зажигает тёмный монитор и отдаёт его рабочему столу.
SecondScreen gspSecondScreen(const Info& card, FwsecLog log);
// Аппаратный курсор на обеих головках. nullptr значит, что он включён.
const char* dispCursorEnable(FwsecLog log);
GspLogs gspLogs();

struct FifoEngine;
// Таблица движков FIFO от GSP: имена, runlist'ы, PBDMA. Только чтение. Вернёт число записей,
// problem не пуст при отказе.
int gspEngines(const Info& card, FifoEngine* out, int cap, const char*& problem, FwsecLog log);

// Г1: канал GPFIFO на копировщике через GSP и проверка двумя семафорами. Первый вызов
// заводит канал, следующие гоняют ту же проверку. Дисплей (gpu outputs) должен быть уже
// поднят: устройство RM заводит он.
struct ChanTest {
    bool ok = false;
    const char* problem = nullptr;
    yvak::u32 chid = 0, runlist = 0, gpGet = 0, semSys = 0, semVram = 0, ms = 0;
};
ChanTest gspChannelTest(const Info& card, FwsecLog log);

// Г2: копировщик c7b5 на том же канале. Проверка заливкой и копиями туда и обратно,
// замер против записи через BAR1. После удачи вывод кадра можно пустить через него.
struct CeTest {
    bool ok = false;
    const char* problem = nullptr;
    yvak::u32 cpuMs = 0, ceMs = 0, cpuMBs = 0, ceMBs = 0;
};
CeTest gspCopyTest(const Info& card, FwsecLog log);
// Вывод кадра через копировщик. nullptr значит получилось.
const char* ceSetPresent(bool on);
bool cePresentOn();

yvak::u32 readVbios(const Info& card, yvak::u8* buf, yvak::u32 cap, RomLayout& layout);
}
