// ЫвакОС - картинки: разбор форматов (QOI, YKT2) в поверхности и масштабирование.
#pragma once
#include "core.hpp"

namespace yvak::ui {
bool decodeImage(const u8* data, u64 size, Surface& out);

bool imageSize(const u8* data, u64 size, int& w, int& h);
bool isImageData(const u8* data, u64 size);

bool inflateRaw(const u8* src, u64 n, u8* out, u64 cap, u64& written);
bool inflateZlib(const u8* src, u64 n, u8* out, u64 cap, u64& written);

void scaleInto(const Surface& src, Surface& dst, bool cover);

void blurInto(const Surface& src, Surface& dst, int downscale, int radius);

u8* encodeQoi(const Surface& s, u64& outSize);

u8* encodePng(const Surface& s, u64& outSize);

// Базовый JPEG 4:2:0, quality от 1 до 100. Память отдаётся через allocBytes.
u8* encodeJpeg(const Surface& s, int quality, u64& outSize);
}
