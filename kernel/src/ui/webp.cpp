// ЫвакОС - WebP. Сам разбор в third_party/simplewebp, тут только переход к поверхности.
// Наклейки Телеграма приходят в этом формате, а анимированные дают такую же миниатюру.
#include "image.hpp"

// Сам заголовок тянет stdlib.h, а ядро собирается без системных файлов. Поэтому здесь
// только то, что нужно обёртке, в точности как в simplewebp.h.
extern "C" {
struct simplewebp;
struct simplewebp_allocator {
    void* (*alloc)(void* userdata, size_t size);
    void (*free)(void* userdata, void* mem);
    void* userdata;
};
int simplewebp_load_from_memory(void* data, size_t size, const simplewebp_allocator* allocator, simplewebp** out);
void simplewebp_unload(simplewebp* web);
void simplewebp_get_dimensions(simplewebp* web, size_t* width, size_t* height);
int simplewebp_decode(simplewebp* web, void* buffer, void* settings);
}

namespace yvak::ui {
namespace {
constexpr int NO_ERROR = 0, MAX_SIDE = 8192;

void* webpAlloc(void*, size_t n) { return allocBytes(n); }
void webpFree(void*, void* p) { freeBytes(p); }
const simplewebp_allocator ALLOCATOR = { webpAlloc, webpFree, nullptr };

bool looksLikeWebp(const u8* d, u64 n) {
    return n >= 16 && d[0] == 'R' && d[1] == 'I' && d[2] == 'F' && d[3] == 'F' && d[8] == 'W' && d[9] == 'E' && d[10] == 'B' && d[11] == 'P';
}
}

bool isWebp(const u8* d, u64 n) { return looksLikeWebp(d, n); }

bool webpSize(const u8* d, u64 n, int& w, int& h) {
    if (!looksLikeWebp(d, n)) return false;
    simplewebp* web = nullptr;
    if (simplewebp_load_from_memory((void*)d, n, &ALLOCATOR, &web) != NO_ERROR) return false;
    size_t sw = 0, sh = 0;
    simplewebp_get_dimensions(web, &sw, &sh);
    simplewebp_unload(web);
    w = (int)sw;
    h = (int)sh;
    return w > 0 && h > 0;
}

bool decodeWebp(const u8* d, u64 n, Surface& out) {
    if (!looksLikeWebp(d, n)) return false;
    simplewebp* web = nullptr;
    if (simplewebp_load_from_memory((void*)d, n, &ALLOCATOR, &web) != NO_ERROR) return false;
    size_t sw = 0, sh = 0;
    simplewebp_get_dimensions(web, &sw, &sh);
    bool ok = sw && sh && sw <= MAX_SIDE && sh <= MAX_SIDE;
    u8* rgba = ok ? (u8*)allocBytes((u64)sw * sh * 4) : nullptr;
    ok = rgba && simplewebp_decode(web, rgba, nullptr) == NO_ERROR && out.alloc((int)sw, (int)sh);
    simplewebp_unload(web);
    if (ok) {
        const u8* p = rgba;
        for (int y = 0; y < out.h; ++y) {
            u32* row = out.row(y);
            for (int x = 0; x < out.w; ++x, p += 4)
                row[x] = premul((Color)((u32)p[3] << 24 | (u32)p[0] << 16 | (u32)p[1] << 8 | p[2]));
        }
    }
    if (rgba) freeBytes(rgba);
    return ok;
}
}
