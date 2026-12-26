// ЫвакОС - звук страниц: Web Audio и <audio> (prelude.js) поверх web/webaudio и микшера.
#pragma once
#include "quickjs.h"

namespace yvak::js::audio {
// Функции Y.wa* в объект api страницы.
void addApi(JSContext* ctx, JSValue api);
// Страница закрыта: её графы, буферы и потоки освобождаются, звук замолкает.
void freeOwner(void* owner);
}
