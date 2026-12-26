// ЫвакОС - простой SVG в картинку.
#pragma once
#include "../types.h"
#include "../ui/core.hpp"

namespace yvak::web {
bool svgSize(const char* src, u64 len, int& w, int& h);
bool svgRender(const char* src, u64 len, u32 color, int w, int h, ui::Surface& out);
bool looksLikeSvg(const u8* d, u64 len);
}
