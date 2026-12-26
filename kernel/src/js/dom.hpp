// ЫвакОС - JavaScript на страницах: DOM, события, таймеры, сеть.
#pragma once
#include "../web/page.hpp"

namespace yvak::js {

using web::Page;
using web::Node;

// Поток загрузчика: скрипты страницы по порядку (Page уже разобрана, стили посчитаны).
void runScripts(Page* p, Node** scripts, int n, int viewportW, bool (*fetchText)(void* ctx, const char* url, char** out, u64* len), void* ctx);
void pageFree(Page* p);

// Поток интерфейса.
struct TickResult {
    bool changed = false;          // DOM поменялся: пересчитать стили и вёрстку
    bool titleChanged = false;
    char nav[2048] = {};           // location.href = ...
    bool navReplace = false;
    char open[2048] = {};          // window.open
    char alert[512] = {};          // alert()
    Node* submit = nullptr;        // form.submit()
    Node* focus = nullptr;         // element.focus()
    int scrollTo = -1;             // window.scrollTo
    char pushUrl[2048] = {};       // history.pushState
};
void tick(Page* p, TickResult& r);
// События от пользователя. true - скрипт отменил действие по умолчанию.
bool click(Page* p, Node* target, int x, int y, int button, int mods);
bool fire(Page* p, Node* target, const char* type);
bool key(Page* p, Node* target, const char* type, const char* key, int code, int mods);
// Ссылка javascript:код (уже без префикса, ещё в %-кодировке).
void runUrl(Page* p, const char* code);
void setViewport(Page* p, int w, int h, int scrollY);
bool active(Page* p);

// Геометрия узлов после вёрстки (для getBoundingClientRect).
void geometryBegin();
void geometryAdd(Node* n, int x, int y, int w, int h);

} // namespace yvak::js
