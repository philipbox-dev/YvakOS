// ЫвакОС - части редактора, которым не нужно само окно: языки, символы файла и
// миникарта.
#pragma once
#include "desk.hpp"
#include "../ui/editor.hpp"

namespace yvak::desk {
using HighlightFn = void (*)(const char* s, int n, u8* cls);

struct NpLang {
    const char* name;
    const char* exts;       // через пробел, с точкой
    HighlightFn highlight;
    int outline;            // как искать символы, см. NpOutline
};
enum NpOutline { OUT_NONE, OUT_CODE, OUT_PY, OUT_MD, OUT_INI };

int npLangCount();
const NpLang* npLangAt(int i);
int npLangFor(const char* path);

constexpr int NP_NAME = 56;
struct NpSymbol { int offset; int line; char name[NP_NAME]; };
int npOutline(const char* text, int len, int kind, NpSymbol* out, int cap);

// Цветовые схемы редактора как в Kate. Схема 0 - "как в системе" (без своей темы).
int npSchemeCount();
const char* npSchemeName(int i);
// Заполняет out темой схемы i и палитру подсветки ed. false у схемы 0.
bool npScheme(int i, Theme& out, TextEditor* ed);

class Minimap : public Widget {
public:
    TextEditor* ed = nullptr;
    HighlightFn highlight = nullptr;
    void paint(Painter& p) override;
    void onMouse(const MouseEvent& e) override;
private:
    int firstLine(int total, int perView) const;
};
}
