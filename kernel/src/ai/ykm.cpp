// ЫвакОС - чтение .ykm и горячие циклы скалярного произведения.
//
// Здесь живёт почти всё время работы модели: на каждый токен приходится около
// полутора миллиардов умножений, и все они проходят через dotRow(). Поэтому
// векторизация написана руками, через расширения компилятора (не intrinsics -
// в freestanding-сборке заголовков SSE может просто не оказаться).
#include "ykm.hpp"

namespace yvak::ai {

namespace {

typedef float v4f __attribute__((vector_size(16)));
typedef signed char v16i8 __attribute__((vector_size(16)));
typedef unsigned char v16u8 __attribute__((vector_size(16)));
typedef int v4i32 __attribute__((vector_size(16)));

inline v4f loadu(const float* p) { v4f r; __builtin_memcpy(&r, p, sizeof(r)); return r; }

// Четыре байта из вектора -> четыре float. Ключевая мелочь всего инференса:
// если писать это поэлементно, компилятор ставит по одной cvtsi2ss на значение,
// и скалярное произведение упирается в преобразования, а не в память. Через
// расширение векторов получается распаковка целиком в регистрах.
template <int A, int B, int C, int D>
inline v4f cvt4(v16i8 q) {
    return __builtin_convertvector(
        __builtin_convertvector(__builtin_shufflevector(q, q, A, B, C, D), v4i32), v4f);
}

inline v16i8 load16(const void* p) { v16i8 r; __builtin_memcpy(&r, p, sizeof(r)); return r; }
inline float hsum(v4f v) { return v[0] + v[1] + v[2] + v[3]; }
inline v4f zero4() { return v4f{0.0f, 0.0f, 0.0f, 0.0f}; }
inline v4f splat(float x) { return v4f{x, x, x, x}; }

// half -> float. Аппаратный F16C есть не везде, поэтому битами.
inline float f16(u16 h) {
    union { u32 u; float f; } v;
    u32 sign = static_cast<u32>(h >> 15) << 31;
    u32 exp = (h >> 10) & 0x1F;
    u32 man = h & 0x3FF;
    if (exp == 0) {
        if (man == 0) { v.u = sign; return v.f; }
        int e = -1;                       // денормализованное: нормализуем вручную
        u32 m = man;
        do { m <<= 1; ++e; } while (!(m & 0x400));
        v.u = sign | (static_cast<u32>(127 - 15 - e) << 23) | ((m & 0x3FF) << 13);
        return v.f;
    }
    if (exp == 31) { v.u = sign | 0x7F800000u | (man << 13); return v.f; }
    v.u = sign | ((exp + 112) << 23) | (man << 13);
    return v.f;
}

inline u16 rd16(const u8* p) {
    return static_cast<u16>(p[0] | (static_cast<u16>(p[1]) << 8));
}

bool nameEq(const char* a, const char* b) {
    for (int i = 0; i < YKM_NAME_CAP; ++i) {
        if (a[i] != b[i]) return false;
        if (!a[i]) return true;
    }
    return true;
}

u64 rowBytes(u32 type, u32 rowLen) {
    switch (type) {
        case T_Q8_0: return static_cast<u64>(rowLen) / 32 * 34;
        case T_Q4_0: return static_cast<u64>(rowLen) / 32 * 18;
        default:     return static_cast<u64>(rowLen) * 4;
    }
}

} // namespace

bool Model::open(const u8* blob, u64 size) {
    m_base = blob; m_size = size; m_hdr = nullptr; m_error = "";
    if (!blob || size < sizeof(Header)) { m_error = "файл слишком мал"; return false; }

    auto* h = reinterpret_cast<const Header*>(blob);
    if (h->magic != YKM_MAGIC) { m_error = "не .ykm (сигнатура не совпала)"; return false; }
    if (h->version != 1) { m_error = "неизвестная версия .ykm"; return false; }

    u64 tableEnd = static_cast<u64>(h->headerSize) +
                   static_cast<u64>(h->nTensors) * sizeof(Entry);
    if (tableEnd > size) { m_error = "таблица тензоров за концом файла"; return false; }
    if (h->tokOffset + h->tokSize > size) { m_error = "токенизатор за концом файла"; return false; }

    m_hdr = h;
    m_table = reinterpret_cast<const Entry*>(blob + h->headerSize);
    return true;
}

Tensor Model::find(const char* name) const {
    Tensor t;
    if (!m_hdr) return t;
    for (u32 i = 0; i < m_hdr->nTensors; ++i) {
        const Entry& e = m_table[i];
        if (!nameEq(e.name, name)) continue;
        if (e.offset + e.size > m_size) return t;         // битая запись - как будто нет
        t.data = m_base + e.offset;
        t.type = e.type;
        t.rowLen = static_cast<u32>(e.dims[0]);
        t.nRows = e.nDims > 1 ? static_cast<u32>(e.dims[1]) : 1;
        return t;
    }
    return t;
}

Tensor Model::findLayer(u32 layer, const char* suffix) const {
    char buf[YKM_NAME_CAP];
    int k = 0;
    const char* pre = "blk.";
    while (*pre) buf[k++] = *pre++;
    if (layer >= 10) buf[k++] = static_cast<char>('0' + layer / 10);
    buf[k++] = static_cast<char>('0' + layer % 10);
    buf[k++] = '.';
    for (const char* p = suffix; *p && k < YKM_NAME_CAP - 9; ++p) buf[k++] = *p;
    const char* tail = ".weight";
    while (*tail) buf[k++] = *tail++;
    buf[k] = 0;
    return find(buf);
}

void dequantRow(const Tensor& t, u32 row, float* out) {
    const u8* p = t.data + rowBytes(t.type, t.rowLen) * row;
    const u32 n = t.rowLen;

    if (t.type == T_F32) {
        __builtin_memcpy(out, p, static_cast<u64>(n) * 4);
        return;
    }
    if (t.type == T_Q8_0) {
        for (u32 b = 0; b < n / 32; ++b, p += 34) {
            const float d = f16(rd16(p));
            const auto* q = reinterpret_cast<const signed char*>(p + 2);
            for (int j = 0; j < 32; ++j) out[b * 32 + j] = static_cast<float>(q[j]) * d;
        }
        return;
    }
    for (u32 b = 0; b < n / 32; ++b, p += 18) {            // T_Q4_0
        const float d = f16(rd16(p));
        const u8* q = p + 2;
        for (int j = 0; j < 16; ++j) {
            out[b * 32 + j]      = (static_cast<float>(q[j] & 0x0F) - 8.0f) * d;
            out[b * 32 + j + 16] = (static_cast<float>(q[j] >> 4) - 8.0f) * d;
        }
    }
}

// Скалярное произведение одной строки тензора на плотный вектор.
//
// Строка разбита на блоки по 32 значения, у каждого своя шкала. Внутри блока
// сначала копится целочисленно-вещественная сумма, и только один раз на блок
// умножается на шкалу - так на 32 умножения приходится одно лишнее.
float dotRow(const Tensor& t, u32 row, const float* x) {
    const u8* p = t.data + rowBytes(t.type, t.rowLen) * row;
    const u32 nb = t.rowLen / 32;

    if (t.type == T_F32) {
        const auto* w = reinterpret_cast<const float*>(p);
        v4f acc0 = zero4(), acc1 = zero4();
        u32 i = 0;
        for (; i + 8 <= t.rowLen; i += 8) {
            acc0 += loadu(w + i) * loadu(x + i);
            acc1 += loadu(w + i + 4) * loadu(x + i + 4);
        }
        float s = hsum(acc0) + hsum(acc1);
        for (; i < t.rowLen; ++i) s += w[i] * x[i];
        return s;
    }

    if (t.type == T_Q8_0) {
        v4f total = zero4();
        for (u32 b = 0; b < nb; ++b, p += 34) {
            const float d = f16(rd16(p));
            const float* xb = x + b * 32;
            v4f acc = zero4();
            for (int half = 0; half < 2; ++half) {           // блок из 32 - это 2 по 16
                const v16i8 q = load16(p + 2 + half * 16);
                const float* xh = xb + half * 16;
                acc += cvt4< 0,  1,  2,  3>(q) * loadu(xh + 0);
                acc += cvt4< 4,  5,  6,  7>(q) * loadu(xh + 4);
                acc += cvt4< 8,  9, 10, 11>(q) * loadu(xh + 8);
                acc += cvt4<12, 13, 14, 15>(q) * loadu(xh + 12);
            }
            total += acc * splat(d);
        }
        return hsum(total);
    }

    // T_Q4_0: младшие тетрады это первые 16 значений блока, старшие - вторые 16.
    v4f total = zero4();
    const v16u8 mask = v16u8{} + static_cast<unsigned char>(0x0F);
    const v16i8 bias = v16i8{} + static_cast<signed char>(8);
    for (u32 b = 0; b < nb; ++b, p += 18) {
        const float d = f16(rd16(p));
        const float* xb = x + b * 32;

        v16u8 packed;
        __builtin_memcpy(&packed, p + 2, sizeof(packed));
        // Тетрады дают значения 0..15, поэтому переход к знаковым байтам
        // поэлементным преобразованием точен и в код ничего не добавляет.
        const v16i8 lo = __builtin_convertvector(packed & mask, v16i8) - bias;
        const v16i8 hi = __builtin_convertvector(packed >> 4, v16i8) - bias;

        v4f acc = zero4();
        acc += cvt4< 0,  1,  2,  3>(lo) * loadu(xb + 0);
        acc += cvt4< 4,  5,  6,  7>(lo) * loadu(xb + 4);
        acc += cvt4< 8,  9, 10, 11>(lo) * loadu(xb + 8);
        acc += cvt4<12, 13, 14, 15>(lo) * loadu(xb + 12);
        acc += cvt4< 0,  1,  2,  3>(hi) * loadu(xb + 16);
        acc += cvt4< 4,  5,  6,  7>(hi) * loadu(xb + 20);
        acc += cvt4< 8,  9, 10, 11>(hi) * loadu(xb + 24);
        acc += cvt4<12, 13, 14, 15>(hi) * loadu(xb + 28);
        total += acc * splat(d);
    }
    return hsum(total);
}

void matvec(const Tensor& t, const float* x, float* y) {
    for (u32 r = 0; r < t.nRows; ++r) y[r] = dotRow(t, r, x);
}

} // namespace yvak::ai
