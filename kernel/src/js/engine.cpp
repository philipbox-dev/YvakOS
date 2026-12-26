// ЫвакОС - JavaScript (QuickJS).
#include "engine.hpp"
#include "quickjs.h"

namespace yvak::js {

static void copyStr(char* out, int cap, const char* s) {
    int i = 0;
    if (s) for (; s[i] && i < cap - 1; ++i) out[i] = s[i];
    out[i] = 0;
}

bool evalToString(const char* src, char* out, int cap) {
    JSRuntime* rt = JS_NewRuntime();
    if (!rt) { copyStr(out, cap, "нет памяти"); return false; }
    JS_SetMaxStackSize(rt, 192 * 1024);
    JSContext* ctx = JS_NewContext(rt);
    if (!ctx) { JS_FreeRuntime(rt); copyStr(out, cap, "нет памяти"); return false; }
    JSValue v = JS_Eval(ctx, src, strlen(src), "<терминал>", JS_EVAL_TYPE_GLOBAL);
    bool ok = !JS_IsException(v);
    JSValue shown = ok ? JS_DupValue(ctx, v) : JS_GetException(ctx);
    const char* s = JS_ToCString(ctx, shown);
    copyStr(out, cap, s ? s : "?");
    if (s) JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, shown);
    JS_FreeValue(ctx, v);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return ok;
}

} // namespace yvak::js
