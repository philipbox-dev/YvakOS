// ЫвакОС - разбор сенсорных экранов и абсолютных указателей USB HID.
#include <cassert>
#include <cstdio>
#include <vector>
#include "drivers/hidtouch.hpp"
#include "hid_mostech.h"

using namespace yvak;
using namespace yvak::hidtouch;

// Сенсорный экран на два пальца, как в образце Microsoft: отчёт 1 с касаниями,
// отчёт 2 Feature с наибольшим числом касаний, отчёт 3 Feature с режимом устройства.
#define FINGER \
    0x05, 0x0D, 0x09, 0x22, 0xA1, 0x02, \
    0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02, \
    0x95, 0x07, 0x81, 0x03, \
    0x09, 0x51, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02, \
    0x05, 0x01, 0x26, 0xFF, 0x0F, 0x75, 0x10, 0x95, 0x01, 0x09, 0x30, 0x81, 0x02, 0x09, 0x31, 0x81, 0x02, \
    0xC0
static const u8 MT[] = {
    0x05, 0x0D, 0x09, 0x04, 0xA1, 0x01, 0x85, 0x01,
    FINGER, FINGER,
    0x05, 0x0D, 0x09, 0x54, 0x25, 0x7F, 0x95, 0x01, 0x75, 0x08, 0x81, 0x02,
    0x85, 0x02, 0x09, 0x55, 0x25, 0x02, 0xB1, 0x02,
    0xC0,
    0x05, 0x0D, 0x09, 0x0E, 0xA1, 0x01, 0x85, 0x03, 0x09, 0x23, 0xA1, 0x02,
    0x09, 0x52, 0x09, 0x53, 0x25, 0x0A, 0x75, 0x08, 0x95, 0x02, 0xB1, 0x02,
    0xC0, 0xC0,
};

// usb-tablet из QEMU (hw/usb/dev-hid.c): три кнопки, X и Y 0..0x7FFF, колесо.
static const u8 TABLET[] = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x01, 0xA1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x03,
    0x15, 0x00, 0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x05, 0x81, 0x01,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x00, 0x26, 0xFF, 0x7F, 0x35, 0x00, 0x46, 0xFF, 0x7F,
    0x75, 0x10, 0x95, 0x02, 0x81, 0x02, 0x05, 0x01, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x35, 0x00,
    0x45, 0x00, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06, 0xC0, 0xC0,
};

// Обычная мышь со сдвигами: не наш случай.
static const u8 MOUSE[] = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x01, 0xA1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x03,
    0x15, 0x00, 0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x05, 0x81, 0x01,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x02, 0x81, 0x06,
    0xC0, 0xC0,
};

int main() {
    {
        struct Hid { int repLen; };
        const Hid panel[] = {{112}, {sizeof(MOSTECH_TOUCH)}};
        assert(!preferHidOverMic(panel, 0));
        assert(!preferHidOverMic(panel, 1));
        assert(preferHidOverMic(panel, 2));
        assert(preferHidOverMic(panel + 1, 1));
    }
    Layout l;
    assert(parse(MT, sizeof(MT), l));
    assert(l.touch && !l.absPointer && l.contacts == 2 && l.reportId == 1);
    assert(l.c[0].tip.bit == 0 && l.c[0].id.bit == 8 && l.c[0].x.bit == 16 && l.c[0].y.bit == 32);
    assert(l.c[0].x.max == 4095 && l.c[1].tip.bit == 48 && l.c[1].x.bit == 64);
    assert(l.count.bit == 96 && l.count.size == 8);
    assert(l.modeReportId == 3 && l.mode.bit == 0 && l.modeBytes == 2);

    // Палец 5 в середине, второй слот пуст, касаний в отчёте одно.
    u8 r[14] = { 1, 1, 5, 0xFF, 0x07, 0xFF, 0x07, 0, 0, 0, 0, 0, 0, 1 };
    Point p[4];
    int n = decode(l, r, sizeof(r), p, 4);
    assert(n == 1 && p[0].down && p[0].id == 5);
    assert(p[0].x > 32700 && p[0].x < 32800 && p[0].y == p[0].x);
    r[1] = 0;
    n = decode(l, r, sizeof(r), p, 4);
    assert(n == 1 && !p[0].down);
    // Чужой номер отчёта пропускается.
    r[0] = 2;
    assert(decode(l, r, sizeof(r), p, 4) < 0);

    u8 mode[8];
    int ml = modeReport(l, mode, sizeof(mode));
    assert(ml == 3 && mode[0] == 3 && mode[1] == 2 && mode[2] == 0);

    assert(parse(TABLET, sizeof(TABLET), l));
    assert(l.absPointer && !l.touch && l.reportId == 0);
    assert(l.btnBit == 0 && l.c[0].x.bit == 8 && l.c[0].y.bit == 24 && l.c[0].x.max == 0x7FFF);
    assert(l.wheel.bit == 40 && l.wheel.size == 8);
    u8 t[6] = { 1, 0xFF, 0x7F, 0x00, 0x00, 0xFF };
    int btn = 0, wh = 0;
    n = decode(l, t, sizeof(t), p, 4, &btn, &wh);
    assert(n == 1 && p[0].down && p[0].x == 65535 && p[0].y == 0 && btn == 1 && wh == -1);

    assert(!parse(MOUSE, sizeof(MOUSE), l));
    // Настоящая панель Мостех (CVT 1ff7:0f27): в одном интерфейсе сенсор на 4 пальца в отчёте
    // (отчёт 2), два пера (0x10, 0x11), ещё сенсор на палец (5), мышь (1), клавиатура (7).
    {
        Layout m;
        assert(parse(MOSTECH_TOUCH, (int)sizeof(MOSTECH_TOUCH), m));
        assert(m.touch && m.contacts == 4 && m.reportId == 2);   // 4 пальца на отчёт по 14 байт
        assert(m.npens == 2 && m.pens[0].reportId == 0x10 && m.pens[1].reportId == 0x11);
        assert(m.modeReportId == 4 && m.modeBytes == 2);
        assert(m.maxReportId == 3 && m.maxBytes == 1);
        u8 fb[8] = {};
        assert(modeReport(m, fb, 8) == 3 && fb[0] == 4 && fb[1] == 2 && fb[2] == 0);
        assert(m.inBytes == 58);
        // Палец: отчёт 2, касание, номер 3, X = 0x4000 из 0x7FFF, в конце число касаний.
        u8 r[58] = {};
        r[0] = 2; r[1] = 1; r[2] = 3; r[3] = 0x00; r[4] = 0x40; r[5] = 0x00; r[6] = 0x20;
        r[57] = 1;
        Point pt[10];
        int n2 = decode(m, r, sizeof(r), pt, 10);
        assert(n2 == 1 && pt[0].down && pt[0].id == 3);
        assert(pt[0].x > 32000 && pt[0].x < 33000 && pt[0].y > 16000 && pt[0].y < 16700);
        // Второе перо: отчёт 0x11, касание и в зоне, X = 0x7FFF.
        u8 pr[16] = {};
        pr[0] = 0x11; pr[1] = 0x01 | 0x10; pr[2] = 0xFF; pr[3] = 0x7F; pr[4] = 0x00; pr[5] = 0x00;
        n2 = decode(m, pr, sizeof(pr), pt, 10);
        assert(n2 == 1 && pt[0].down && pt[0].id == PEN_ID + 1 && pt[0].x == 65535 && pt[0].y == 0);
        int fc = 0, src = 0;
        n2 = decode(m, r, sizeof(r), pt, 10, nullptr, nullptr, &fc, &src);
        assert(n2 == 1 && fc == 1 && src == SRC_MAIN);
        // Запасной сенсор на один палец (отчёт 5) и абсолютная мышь (отчёт 1) тоже слушаются:
        // какой из них шлёт Android-плата, заранее неизвестно.
        assert(m.nextra == 1 && m.extra[0].reportId == 5 && m.extra[0].n == 1);
        assert(m.extra[0].c[0].x.bit == 8 && m.extra[0].c[0].y.bit == 24);
        assert(m.ptrReport == 1 && m.ptrBtn == 0 && m.ptrX.bit == 8 && m.ptrY.bit == 24);
        u8 r5[10] = { 5, 1, 0xFF, 0x7F, 0xFF, 0x3F, 0, 0, 0, 0 };
        n2 = decode(m, r5, sizeof(r5), pt, 10, nullptr, nullptr, &fc, &src);
        assert(n2 == 1 && src == SRC_EXTRA && pt[0].down && pt[0].id == EXTRA_ID);
        assert(pt[0].x == 65535 && pt[0].y > 32700 && pt[0].y < 32800 && fc == -1);
        r5[1] = 0;
        n2 = decode(m, r5, sizeof(r5), pt, 10);
        assert(n2 == 1 && !pt[0].down);
        // Мышь: левая кнопка = касание, X = 0x2000 из 0x7FFF.
        u8 mr[6] = { 1, 1, 0x00, 0x20, 0xFF, 0x7F };
        int btn2 = 0;
        n2 = decode(m, mr, 6, pt, 10, &btn2, nullptr, nullptr, &src);
        assert(n2 == 1 && src == SRC_PTR && pt[0].down && pt[0].id == PTR_ID && btn2 == 1);
        assert(pt[0].x > 16300 && pt[0].x < 16500 && pt[0].y == 65535);
        mr[1] = 0;
        n2 = decode(m, mr, 6, pt, 10);
        assert(n2 == 1 && !pt[0].down);
        // Служебные отчёты (0xFB) и клавиатура (7) - мимо.
        u8 kr[9] = { 7, 0, 0, 4, 0, 0, 0, 0, 0 };
        assert(decode(m, kr, 9, pt, 10) == -1);
        kr[0] = 0xFB;
        assert(decode(m, kr, 9, pt, 10) == -1);
        // Кадр на 6 пальцев идёт двумя отчётами: в первом 4 пальца и число 6, во втором
        // 2 пальца, число 0 и два пустых места с номером 0. Пустые места не точки.
        {
            u8 a[58] = {}, b[58] = {};
            a[0] = b[0] = 2;
            for (int k = 0; k < 4; ++k) { a[1 + 14 * k] = 1; a[2 + 14 * k] = (u8)k; }
            a[57] = 6;
            for (int k = 0; k < 2; ++k) { b[1 + 14 * k] = 1; b[2 + 14 * k] = (u8)(4 + k); }
            b[57] = 0;
            int pend = 0;
            n2 = decode(m, a, 58, pt, 10, nullptr, nullptr, &fc, &src, &pend);
            assert(n2 == 4 && fc == 6 && pend == 2);
            n2 = decode(m, b, 58, pt, 10, nullptr, nullptr, &fc, &src, &pend);
            assert(n2 == 2 && fc == 0 && pend == 0 && pt[0].id == 4 && pt[1].id == 5 && pt[1].down);
            // Отдельный отчёт с числом 0 вне кадра разбирается по-старому (все места).
            n2 = decode(m, b, 58, pt, 10, nullptr, nullptr, &fc, &src, &pend);
            assert(n2 == 4 && pend == 0);
            // Один палец отпустили: число 1, касания нет.
            u8 up[58] = {}; up[0] = 2; up[2] = 0; up[57] = 1;
            n2 = decode(m, up, 58, pt, 10, nullptr, nullptr, &fc, &src, &pend);
            assert(n2 == 1 && !pt[0].down && pt[0].id == 0 && pend == 0);
        }
        // Самый длинный отчёт по-прежнему 58 байт: под него и буфер.
        assert(m.inBytes == 58);
        assert(kindScore(classify(MOSTECH_TOUCH, (int)sizeof(MOSTECH_TOUCH))) == 3);
    }
    // Служебный интерфейс 0 той же рамки: вендорская страница, телефония, Consumer.
    // Это не клавиатура и не мышь, слушать его незачем.
    {
        static const u8 SERVICE[] = {
            0x06, 0x00, 0xFF, 0x09, 0x00, 0xA1, 0x01, 0x85, 0x01, 0x15, 0x00, 0x26, 0xFF, 0x00,
            0x75, 0x08, 0x95, 0x3F, 0x09, 0x01, 0x81, 0x02, 0xC0,
            0x05, 0x0B, 0x09, 0x05, 0xA1, 0x01, 0x85, 0x02, 0x09, 0x20, 0x15, 0x00, 0x25, 0x01,
            0x75, 0x01, 0x95, 0x01, 0x81, 0x02, 0x95, 0x07, 0x81, 0x03, 0xC0,
            0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x03, 0x09, 0xE9, 0x09, 0xEA, 0x15, 0x00,
            0x25, 0x01, 0x75, 0x01, 0x95, 0x02, 0x81, 0x02, 0x95, 0x06, 0x81, 0x03, 0xC0,
        };
        assert(classify(SERVICE, (int)sizeof(SERVICE)) == 0);
        assert(classify(MOUSE, (int)sizeof(MOUSE)) == KIND_MOUSE);
        assert(classify(TABLET, (int)sizeof(TABLET)) == (KIND_MOUSE | KIND_TOUCH));
        static const u8 KBD[] = {
            0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00,
            0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0xC0,
        };
        assert(classify(KBD, (int)sizeof(KBD)) == KIND_KEYBOARD && kindScore(KIND_KEYBOARD) == 1);
    }
    printf("hidtouch: ok\n");
    return 0;
}
