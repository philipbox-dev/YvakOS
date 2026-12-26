// ЫвакОС - свои виджеты (.ywidget из ~/Виджеты) на рабочем столе и в Конструкторе.
// Номер вида закреплён за файлом в настройке cwidget.N, поэтому виджет на столе не
// перепутается с другим, когда в папке появится новый файл.
#pragma once
#include "widgets_ext.hpp"
#include "ywidget.hpp"

namespace yvak::desk {
constexpr int WK_CUSTOM_FIRST = 200, MAX_CUSTOM = 32;

// Картинки, которые виджет уже раскрыл: чтобы не читать файл на каждой перерисовке.
struct YwImages {
    static constexpr int N = 6;
    char path[N][yw::ARG_CAP] = {};
    Surface img[N];
    bool failed[N] = {};
    void release();
    const Surface* get(const char* path);
};

void customWidgetsScan();
int customWidgetCount();
const ExtWidget* customWidgetAt(int i);
const ExtWidget* customWidgetByKind(int kind);
// Сохранили файл в Конструкторе: перечитать список и перерисовать столы.
void customWidgetsChanged();
// Вид для файла (заводит слот, если его ещё нет). -1, если слотов не осталось.
int customKindForPath(const char* path);

// Состояние экземпляра на столе: какой слот и какой разобранный файл.
void customStateInit(void* st, int kind);
void customStateRelease(void* st);

void ywValues(yw::Values& v);
// Нарисовать виджет в r. Элементы растягиваются вместе с r, если его изменили на столе.
// editor - пустые картинки и значки рисуются заглушкой, чтобы их было видно и можно взять.
void ywPaint(Painter& p, Rect r, const yw::Doc& d, YwImages& imgs, bool editor);
// Прямоугольник элемента i внутри r с тем же растяжением, что и при рисовании.
Rect ywElemRect(Rect r, const yw::Doc& d, int i);
bool ywClick(Rect r, int x, int y, const yw::Doc& d);
}
