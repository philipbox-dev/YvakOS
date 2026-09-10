// ЫвакОС - разбор встроенного набора иконок YKI1 и их отрисовка.
#include "icon.hpp"
#include "framebuffer.hpp"

extern "C" const yvak::u8 yvak_icons_start[];
extern "C" const yvak::u8 yvak_icons_end[];

namespace yvak::icon {

namespace {

// packed: без этого компилятор вставил бы 2 байта паддинга перед numIcons
// (u32 после u16 не 4-байт-выровнен), что рассинхронило бы структуру с байтовым
// layout файла, который пишет tools/geniconset.py плотно, без выравнивания.
struct __attribute__((packed)) Yki1Header {
    u8  magic[4];   // 'Y' 'K' 'I' '1'
    u16 size;
    u32 numIcons;
    u16 reserved;
};

const Yki1Header* g_hdr = nullptr;
const u8* g_table = nullptr;   // numIcons * size * size байт покрытия
bool g_ready = false;

} // namespace

bool init() {
    // В облегчённой сборке блоб пуст: проверяем длину прежде, чем читать
    // заголовок, иначе разбор уедет в чужую память.
    if ((yvak::u64)(yvak_icons_end - yvak_icons_start) < sizeof(Yki1Header)) {
        g_ready = false;
        return false;
    }
    g_hdr = reinterpret_cast<const Yki1Header*>(yvak_icons_start);
    if (g_hdr->magic[0] != 'Y' || g_hdr->magic[1] != 'K' ||
        g_hdr->magic[2] != 'I' || g_hdr->magic[3] != '1') {
        return false;
    }
    g_table = yvak_icons_start + sizeof(Yki1Header);
    g_ready = (g_hdr->numIcons == (u32)COUNT);
    return g_ready;
}

u32 baseSize() { return g_ready ? g_hdr->size : 0; }

// Запасная отрисовка примитивами: нужна облегчённой сборке, где набора иконок
// в образе нет вовсе. Рисуем не "похоже на иконку", а понятный знак - крестик,
// квадрат, черту: в управлении окном важно, чтобы кнопка читалась, а не была
// красивой. Всё остальное получает точку-заглушку.
void blitFallback(Id id, u64 x, u64 y, u32 size, u32 c) {
    if (size < 4) return;
    u32 t = size / 8 + 1;                 // толщина линии
    auto hline = [&](u32 yy, u32 x0, u32 x1) {
        for (u32 i = 0; i < t; ++i)
            for (u32 xx = x0; xx < x1; ++xx) fb::blendPixel(x + xx, y + yy + i, c, 255);
    };
    auto vline = [&](u32 xx, u32 y0, u32 y1) {
        for (u32 i = 0; i < t; ++i)
            for (u32 yy = y0; yy < y1; ++yy) fb::blendPixel(x + xx + i, y + yy, c, 255);
    };
    u32 m = size - 1, pad = size / 5;

    switch (id) {
        case CLOSE:                        // косой крест
            for (u32 i = pad; i < size - pad; ++i) {
                for (u32 k = 0; k < t; ++k) {
                    fb::blendPixel(x + i + k, y + i, c, 255);
                    fb::blendPixel(x + (m - i) + k, y + i, c, 255);
                }
            }
            return;
        case MINIMIZE: hline(size - size / 3, pad, size - pad); return;
        case MAXIMIZE:                     // рамка
            hline(pad, pad, size - pad); hline(size - pad - t, pad, size - pad);
            vline(pad, pad, size - pad);   vline(size - pad - t, pad, size - pad);
            return;
        case RESTORE:                      // две смещённые рамки
            hline(pad, pad, size - pad * 2); vline(pad, pad, size - pad * 2);
            hline(size - pad * 2, pad * 2, size - pad); vline(size - pad - t, pad * 2, size - pad);
            return;
        case POWER:                        // черта вверх в дуге
            vline(size / 2, pad, size / 2);
            hline(size - pad - t, pad, size - pad);
            return;
        case REBOOT: case CLOCK:           // круг из четырёх штрихов
            hline(pad, pad + t, size - pad - t); hline(size - pad - t, pad + t, size - pad - t);
            vline(pad, pad + t, size - pad - t); vline(size - pad - t, pad + t, size - pad - t);
            return;
        case FOLDER:                       // прямоугольник с "язычком"
            hline(pad, pad, pad + size / 3);
            hline(pad + t, pad, size - pad); hline(size - pad - t, pad, size - pad);
            vline(pad, pad, size - pad);    vline(size - pad - t, pad + t, size - pad);
            return;
        default:                           // всё прочее - аккуратная точка
            for (u32 yy = size / 2 - t; yy <= size / 2 + t; ++yy)
                for (u32 xx = size / 2 - t; xx <= size / 2 + t; ++xx)
                    fb::blendPixel(x + xx, y + yy, c, 255);
            return;
    }
}

void blit(Id id, u64 x, u64 y, u32 size, u32 colorPacked) {
    if (!g_ready) { blitFallback(id, x, y, size, colorPacked); return; }
    if (size == 0 || (u32)id >= g_hdr->numIcons) return;
    u32 src = g_hdr->size;
    const u8* icon = g_table + (u64)id * src * src;
    for (u32 dy = 0; dy < size; ++dy) {
        u32 sy = dy * src / size;
        for (u32 dx = 0; dx < size; ++dx) {
            u32 sx = dx * src / size;
            u8 cov = icon[sy * src + sx];
            if (cov) fb::blendPixel(x + dx, y + dy, colorPacked, cov);
        }
    }
}

} // namespace yvak::icon
