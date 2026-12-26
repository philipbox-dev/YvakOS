// ЫвакОС - объект desk для доверенных скриптов.
#pragma once
#include "quickjs.h"

namespace yvak::js {
void installDeskApi(JSContext* ctx, JSValue api, void* app);
// Клавиши умирают вместе с приложением, иначе вызов пойдёт в свободную память.
void deskApiForget(void* app);
bool deskApiHolds(void* app);
void appHotkey(void* app, int id);
}
