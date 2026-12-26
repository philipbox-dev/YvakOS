// ЫвакОС - движки карты и их runlist'ы глазами GSP. Первый шаг к каналу GPFIFO из
// docs/grafika.md: прежде чем заводить канал копирования, надо знать, на каком
// runlist'е живёт COPY и какие у него PBDMA. Сам запрос только читает, карту не трогает.
// Разметка из ctrl2080fifo.h драйвера 570.144: запись 100 байт, в ответе до 32 записей.
#pragma once
#include "../types.h"

namespace yvak::nvidia {
constexpr yvak::u32 CTRL_FIFO_GET_DEVICE_INFO_TABLE = 0x20801112;
constexpr int FIFO_ENGINE_DATA = 16, FIFO_MAX_PBDMA = 2, FIFO_NAME_LEN = 16, FIFO_PAGE_ENTRIES = 32;
constexpr yvak::u32 FIFO_ENTRY_SIZE = FIFO_ENGINE_DATA * 4 + FIFO_MAX_PBDMA * 4 * 2 + 4 + FIFO_NAME_LEN;
constexpr yvak::u32 FIFO_HEADER = 12;                       // baseIndex, numEntries, bMore и выравнивание
constexpr yvak::u32 FIFO_PARAMS_SIZE = FIFO_HEADER + FIFO_PAGE_ENTRIES * FIFO_ENTRY_SIZE;
constexpr yvak::u32 FIFO_PBDMA_AT = FIFO_ENGINE_DATA * 4, FIFO_COUNT_AT = FIFO_PBDMA_AT + FIFO_MAX_PBDMA * 4 * 2;
constexpr yvak::u32 FIFO_NAME_AT = FIFO_COUNT_AT + 4;
static_assert(FIFO_ENTRY_SIZE == 100 && FIFO_PARAMS_SIZE == 3212, "разметка NV2080_CTRL_FIFO_GET_DEVICE_INFO_TABLE_PARAMS");

struct FifoEngine {
    char name[FIFO_NAME_LEN + 1];
    yvak::u32 data[FIFO_ENGINE_DATA];
    yvak::u32 pbdma[FIFO_MAX_PBDMA];
    yvak::u32 pbdmas;
};
// FIFO – First-In, First-Out.
// Это принцип очереди, согласно которому при равном доступе к объектам в очереди порядок поступления является критическим. Как правило, объекты, появляющиеся вперёда (самая свежая часть), выходят вперед по очереди раньше других объектов, пока не возникнет пустоту в начале очереди.
// В языковой форме ФИФО выглядит так: "Прошло наибольший событие и всё ещё пустота". Это применяется к файловой системе, машинам системы оперативного ввода/выдачи (СЭСТА), банкомингам, авиапланам, автомобилям и многими другим устройствам.
//
// Примеры применения ФИФО:
//
// Записывание файла на диске используется по порядку входящих файлов.
// Автоматы заказывают продукты из склада по порядку поступления продуктов.
// Контроллер автобусов возвращает транспортному организации место, кудаauto остановился, даже если уже пустота появилась раньше этого места.
// Необходимость очистить банкомат используется только тогда, когда возникнет пустоту в коллекционнике.
// I LOVE LLM
struct FifoPage {
    int count = 0;          // сколько записей разобрано в out
    bool more = false;      // у GSP есть ещё: спросить снова с baseIndex = next
    yvak::u32 next = 0;
};

inline yvak::u32 fifoGet32(const yvak::u8* p) { return (yvak::u32)p[0] | (yvak::u32)p[1] << 8 | (yvak::u32)p[2] << 16 | (yvak::u32)p[3] << 24; }

// Разбор одной страницы ответа. Чужим числам не верю: записей не больше 32 и не больше cap.
inline FifoPage fifoParsePage(const yvak::u8* params, yvak::u32 size, yvak::u32 base, FifoEngine* out, int cap) {
    FifoPage page;
    if (size < FIFO_HEADER) return page;
    yvak::u32 n = fifoGet32(params + 4);
    page.more = params[8] != 0;
    if (n > (yvak::u32)FIFO_PAGE_ENTRIES) n = FIFO_PAGE_ENTRIES;
    for (yvak::u32 i = 0; i < n && page.count < cap; ++i) {
        yvak::u32 at = FIFO_HEADER + i * FIFO_ENTRY_SIZE;
        if (at + FIFO_ENTRY_SIZE > size) break;
        const yvak::u8* e = params + at;
        FifoEngine& f = out[page.count++];
        for (int k = 0; k < FIFO_ENGINE_DATA; ++k) f.data[k] = fifoGet32(e + 4 * k);
        for (int k = 0; k < FIFO_MAX_PBDMA; ++k) f.pbdma[k] = fifoGet32(e + FIFO_PBDMA_AT + 4 * k);
        f.pbdmas = fifoGet32(e + FIFO_COUNT_AT);
        if (f.pbdmas > (yvak::u32)FIFO_MAX_PBDMA) f.pbdmas = FIFO_MAX_PBDMA;
        int k = 0;
        for (; k < FIFO_NAME_LEN && e[FIFO_NAME_AT + k]; ++k) f.name[k] = (char)e[FIFO_NAME_AT + k];
        f.name[k] = 0;
    }
    page.next = base + n;
    // Пустая страница с bMore зациклила бы опрос: дальше не спрашиваю.
    if (!n) page.more = false;
    return page;
}
}
