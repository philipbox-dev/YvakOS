// ЫвакОС - окно программы Linux (/dev/yvak/window): общее между слоем Linux и рабочим
// столом. Программа пишет кадры и заголовок, рабочий стол раз в такт показывает их в
// своём окне и складывает ввод в очередь событий. Окна заводит только поток рабочего стола.
#pragma once
#include "../types.h"
#include "../lib/lock.hpp"
#include "yvakwin.h"

namespace yvak::lx {
struct LxWin {
    Lock lk;
    int pid = 0;
    u32 launchTag = 0;               // метка запуска процесса, открывшего окно
    // от программы
    bool wantOpen = false;
    u32 reqW = 0, reqH = 0;          // в пикселях экрана
    u32 reqSeq = 0;                  // повторный YW_OPEN: программа просит другой размер окна
    char title[96] = {};
    u32 titleSeq = 0;
    u32 openFlags = 0;               // YW_CHROME: окно со строкой адреса, YW_SELFCLOSE
    volatile u32 cursor = 0;         // YW_CUR_*: указатель над окном
    char url[1024] = {};
    u32 urlSeq = 0;
    u32 state = 0, progress = 0;     // YW_ST_*, 0..1000
    u32 stateSeq = 0;
    u32* px = nullptr;               // готовый кадр (ARGB, непрозрачный), pw x ph
    u32 pw = 0, ph = 0;
    u32 frameSeq = 0;
    // вкладки браузера (YW_TAB)
    struct Tab { char title[64]; u8 flags; };
    Tab tabs[YW_MAX_TABS] = {};
    int tabCount = 0, tabActive = 0;
    u32 tabSeq = 0;
    volatile u32 fullscreen = 0, fullSeq = 0;   // YW_FULLSCREEN от страницы
    char* opt = nullptr;             // YW_OPTIONS: пункты списка, optSeq растёт и при закрытии
    u32 optLen = 0, optPos = 0, optSize = 0, optSeq = 0;
    char* optStage = nullptr;
    // разбор потока от программы
    u8 hdr[16];
    int hdrHave = 0, hdrNeed = 4;
    u32 msgType = 0;
    u64 bodyLeft = 0, bodyPos = 0;
    u32 sw = 0, sh = 0, sstride = 0;
    u32* stage = nullptr;            // кадр, который ещё пишется
    char tbuf[1024];
    // к программе
    static constexpr int MAX_EV = 256;
    yw_event ev[MAX_EV];
    int eh = 0, en = 0;
    // жизнь
    volatile bool fdClosed = false;  // программа закрыла устройство
    volatile bool uiClosed = false;  // пользователь закрыл окно
    void* ui = nullptr;              // окно рабочего стола
};

constexpr int MAX_LXWIN = 16;
// Для рабочего стола: окна программ (без замка, указатели живут, пока desk их не освободит).
LxWin* lxWindow(int i);
void   lxWindowFree(int i);          // после закрытия окна и устройства
void   lxWindowEvent(LxWin* w, const yw_event& e);
void   lxWindowText(LxWin* w, u32 type, const char* s);   // TEXT кусками, потом событие type
}
