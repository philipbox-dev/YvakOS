// ЫвакОС - виджеты рабочего стола из таблицы. Старые живут внутри desktop.cpp,
// а всё новое описывается записью ExtWidget, чтобы не раздувать Desktop.
#pragma once
#include "desk.hpp"

namespace yvak::desk {
struct WidgetInfo { int kind; const char* name; const char* icon; int w, h; };

constexpr int WK_EXT_FIRST = 100;

struct ExtWidget {
    WidgetInfo info;
    const char* desc;
    int  tickMs;        // как часто звать tick и перерисовывать, 0 - никогда
    bool bare;          // без карточки, прямо на обоях
    int  stateSize;
    void (*init)(void* st);
    void (*tick)(void* st);
    void (*paint)(Painter& p, Rect r, void* st);
    // Клик внутри r. false - виджет его не взял, значит это перетаскивание.
    bool (*click)(Rect r, int x, int y, void* st);
};

void birthdayPaint(Painter& p, Rect r, void* st);
bool birthdayClick(Rect r, int x, int y, void* st);
void numToText(int value, char* out);
int extWidgetCount();
const ExtWidget* extWidgetAt(int i);
const ExtWidget* extWidgetByKind(int kind);
void* extWidgetState(const ExtWidget* w);

// Все виджеты подряд, и старые, и новые.
int widgetKindCount();
const WidgetInfo* widgetKindAt(int i);
const char* widgetKindDesc(int kind);
// В точке экрана, а без неё на том мониторе, где сейчас галерея.
void desktopAddWidget(int kind, Point screen);
void desktopEditMode(bool on);
bool desktopEditing();
void desktopPreviewWidget(Painter& p, int kind, Rect r);
void widgetGalleryOpen();
void widgetGalleryClose();
}
