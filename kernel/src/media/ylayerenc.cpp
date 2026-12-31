// ЫвакЛейер - упаковщик (см. ylayerenc.hpp и docs/ylayer.md).
#include "ylayerenc.hpp"
#include "../lib/new.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"

namespace yvak::media::yl {
using namespace yvak;
namespace {
// Уровни считаются в логарифмах: 256 на удвоение мощности, то есть 85 на децибел.
constexpr int DB = 85;
constexpr int NOWHERE = -(1 << 20);

int log2q(u64 v) {
    if (!v) return 0;
    const int top = 63 - __builtin_clzll(v);
    const u32 m = (u32)(top >= 16 ? v >> (top - 16) : v << (16 - top)) - 65536;       // дробь, 16 битов
    return top * 256 + (int)((m + (u32)((u64)m * (65536 - m) >> 16) * 88 / 256) >> 8);
}
i64 absOf(i64 v) { return v < 0 ? -v : v; }

struct Level { int mean, noise; };                  // мощность на коэффициент и допустимый шум

struct Hearing {
    int bark[MAX_BANDS] = {}, quiet[MAX_BANDS] = {};
    void build(const Bands& B, int size) {
        // Порог тишины в децибелах громкости; полная шкала принята за 96.
        static constexpr struct { u16 hz; i8 db; } QUIET[] = { { 0, 45 }, { 5, 40 }, { 10, 23 }, { 20, 13 }, { 40, 6 }, { 100, 3 }, { 200, -1 },
            { 350, -5 }, { 500, -2 }, { 700, 5 }, { 1000, 12 }, { 1200, 16 }, { 1400, 26 }, { 1600, 48 }, { 1800, 70 }, { 2000, 90 }, { 9600, 100 } };
        static constexpr u16 BARK[] = { 0, 10, 20, 30, 40, 51, 63, 77, 92, 108, 127, 148, 172, 200, 232, 270, 315, 370, 440, 530, 640, 770, 950, 1200, 1550, 2050, 2700, 9600 };
        auto along = [](int x, int x0, int x1, int y0, int y1) { return y0 + (y1 - y0) * (x - x0) / (x1 > x0 ? x1 - x0 : 1); };
        for (int b = 0; b < B.n; ++b) {
            const int f = B.hz[b];
            int k = 0; while (k < 25 && f >= BARK[k + 1]) ++k;
            bark[b] = along(f, BARK[k], BARK[k + 1], k * 256, (k + 1) * 256);
            k = 0; while (k < 14 && f >= QUIET[k + 1].hz) ++k;
            const int db = along(f, QUIET[k].hz, QUIET[k + 1].hz, QUIET[k].db * DB, QUIET[k + 1].db * DB);
            // Мощность полной шкалы 2^29 с учётом дробных битов 2^45, на полосу её приходится size/ширина.
            quiet[b] = 45 * 256 - 96 * DB + db + log2q((u64)size) - log2q((u64)(B.at[b + 1] - B.at[b]));
        }
    }
};
}

struct Encoder::Work {
    i16 pcm[AHEAD * FRAME * MAX_CH] = {};           // окно: прошлый кадр, нынешний, следующий, набираемый
    int split[AHEAD] = {};
    Bands bands[SPLITS];
    Hearing hearing[SPLITS];
    Dct dct;
    i64 tmp[3 * FRAME];
    i64 spec[MAX_CH][FRAME];
    Level level[MAX_CH][MAX_BANDS], midside[2][MAX_BANDS];
    int tone[MAX_BANDS];
    Memory mem[MAX_CH];
    Model model;
    Writer out;
    Block block;
    u8 side[MAX_BANDS];
    int lastSplit = 0;
    u8 last[MAX_CH][MAX_BANDS];
    // Проверка и второй слой: распаковываем только что записанное.
    Core core;
    Exact residue;
    i16 decoded[FRAME * MAX_CH];
    i16 origin[(GROUP + 1) * FRAME * MAX_CH];       // оригинал от последнего кадра прошлой пачки
    u8 *data = nullptr, *fine = nullptr;
};

namespace {
// Спектр блоков кадра: окно sizes слева и справа, внутри деление split. t указывает на начало кадра.
void transform(Dct& dct, i64* t, int split, int left, int right) {
    const int size = FRAME >> split;
    if (left) overlap(t, left < size ? left : size, false);
    for (int k = 1; k < 1 << split; ++k) overlap(t + k * size, size, false);
    if (right) overlap(t + FRAME, right < size ? right : size, false);
    for (int k = 0; k < 1 << split; ++k) dct.run(t + k * size, size);
}

// Мощность по полосам и шум, который в ней не слышен.
void listen(const i64* x, const Bands& B, const Hearing& H, int quality, Level* out, int* tone) {
    int flat[MAX_BANDS];
    for (int b = 0; b < B.n; ++b) {
        u64 sum = 0; i64 logs = 0;
        const int n = B.at[b + 1] - B.at[b];
        for (int i = B.at[b]; i < B.at[b + 1]; ++i) { const u64 v = (u64)absOf(x[i] >> 4), p = v * v; sum += p; logs += log2q(p + 1); }
        out[b].mean = sum ? log2q(sum) + 8 * 256 - log2q((u64)n) : NOWHERE;
        flat[b] = sum ? out[b].mean - 8 * 256 - (int)(logs / n) : 0;
    }
    // Тон или шум: у ровного шума среднее от логарифма отстаёт на 1,83 удвоения, у тона больше.
    for (int b = 0; b < B.n; ++b) {
        const int l = b ? flat[b - 1] : flat[b], r = b + 1 < B.n ? flat[b + 1] : flat[b];
        const int f = (l + 2 * flat[b] + r) / 4 - 520;
        tone[b] = f < 0 ? 0 : f > 768 ? 256 : f / 3;
    }
    const int margin = (quality - 6) * 5 * DB / 2 + 3 * DB;
    for (int b = 0; b < B.n; ++b) {
        int best = NOWHERE;
        for (int from = 0; from < B.n; ++from) {
            if (out[from].mean == NOWHERE) continue;
            const int apart = H.bark[b] - H.bark[from];
            // Громкое прячет соседей: вверх по частоте далеко, вниз почти нет.
            const int fall = apart >= 0 ? apart * 12 * DB / 256 : -apart * 27 * DB / 256;
            const int need = (6 * DB) + tone[from] * (12 * DB) / 256;
            const int t = out[from].mean - fall - need;
            if (t > best) best = t;
        }
        best -= margin;
        const int floor = H.quiet[b] - (quality > 6 ? (quality - 6) * 3 * DB : 0);
        out[b].noise = best > floor ? best : floor;
    }
}
int bitsFor(const Level* l, const Bands& B) {
    int sum = 0;
    for (int b = 0; b < B.n; ++b) { const int d = l[b].mean - l[b].noise; if (d > -256) sum += (d + 256) * (B.at[b + 1] - B.at[b]) / 2; }
    return sum;
}
}

Encoder::~Encoder() {
    if (w_) { heap::kfree(w_->data); heap::kfree(w_->fine); delete w_; }
    heap::kfree(index_);
}

bool Encoder::put(const void* data, u64 n) {
    if (n && !sink_->write(data, n)) return fail("Не хватило места");
    written_ += n;
    return true;
}

bool Encoder::begin(Sink* sink, u32 rate, int channels, int quality, bool exact, const Tags* tags) {
    if (w_) return fail("Упаковщик уже занят");
    if (rate < MIN_RATE || rate > MAX_RATE || channels < 1 || channels > MAX_CH) return fail("Такая частота или число каналов не поддерживается");
    w_ = new Work();
    if (!w_) return fail("Не хватило памяти");
    w_->data = static_cast<u8*>(heap::kmalloc(GROUP_BYTES_MAX));
    w_->fine = static_cast<u8*>(heap::kmalloc(GROUP_BYTES_MAX));
    if (!w_->data || !w_->fine) return fail("Не хватило памяти");
    sink_ = sink; rate_ = rate; ch_ = channels; exact_ = exact;
    quality_ = quality < QUALITY_MIN ? QUALITY_MIN : quality > QUALITY_MAX ? QUALITY_MAX : quality;
    for (int s = 0; s < SPLITS; ++s) { w_->bands[s].build(rate, FRAME >> s); w_->hearing[s].build(w_->bands[s], FRAME >> s); }
    w_->core.open(rate, channels);

    const u8 blank[HEADER] = {};
    if (!put(blank, HEADER)) return false;          // настоящий заголовок ложится сюда в конце
    if (tags) {
        auto item = [&](u8 kind, const void* p, u64 n) {
            u8 h[8] = { kind };
            set32(h + 4, (u32)n);
            return !n || (put(h, 8) && put(p, n));
        };
        u8 num[8]; set32(num, (u32)tags->track); set32(num + 4, (u32)tags->year);
        if (!item(1, tags->title, strlen(tags->title)) || !item(2, tags->artist, strlen(tags->artist)) || !item(3, tags->album, strlen(tags->album)) ||
            !item(4, tags->genre, strlen(tags->genre)) || !item(5, num, 8) || !item(6, tags->cover, tags->cover ? tags->coverLen : 0)) return false;
    }
    w_->out.begin(w_->data, GROUP_BYTES_MAX);
    return true;
}

bool Encoder::feed(const i16* in, int frames) {
    if (!w_ || *error_) return false;
    i16* to = w_->pcm + (AHEAD - 1) * FRAME * MAX_CH;
    while (frames > 0) {
        const int n = frames < FRAME - fill_ ? frames : FRAME - fill_;
        memcpy(to + fill_ * 2, in, (usize)n * 4);
        fill_ += n; total_ += (u64)n; in += n * 2; frames -= n;
        if (fill_ == FRAME && !push()) return false;
    }
    return true;
}

// Окно сдвигается на кадр. Нынешний кадр (слот 1) пишется, когда известно деление следующего.
bool Encoder::push() {
    Work& w = *w_;
    ++pushed_;
    decide(2);                                      // слот 3 набран - решаем слот 2
    if (pushed_ >= 3) {
        encodeFrame();
        // Последний кадр виден только в finish: пока звук подают, впереди всегда есть ещё два.
        if (inGroup_ == GROUP && !closeGroup(coded_ * FRAME >= total_)) return false;
    }
    memmove(w.pcm, w.pcm + FRAME * MAX_CH, sizeof(i16) * (AHEAD - 1) * FRAME * MAX_CH);
    memset(w.pcm + (AHEAD - 1) * FRAME * MAX_CH, 0, sizeof(i16) * FRAME * MAX_CH);
    for (int i = 0; i + 1 < AHEAD; ++i) w.split[i] = w.split[i + 1];
    fill_ = 0;
    return true;
}

// На сколько блоков делить кадр: где дешевле, а удар среди тишины всегда мелко, иначе
// его шум размажется назад и станет слышен.
void Encoder::decide(int slot) {
    Work& w = *w_;
    const i16* at = w.pcm + slot * FRAME * MAX_CH;
    int from = 0;
    for (int c = 0; c < ch_; ++c) {
        u64 before = 0;
        for (int k = -8; k < 16; ++k) {
            u64 e = 0;
            for (int i = 0; i < 128; ++i) { const i16* p = at + (k * 128 + i) * 2 + c; const i64 d = (i64)p[0] - p[-2]; e += (u64)(d * d); }
            if (k >= 0 && e > 20 * before + 128 * 400) from = 3;
            before = k == -8 ? e : (before * 3 + e) / 4;
        }
    }
    int best = from; i64 cost = i64(1) << 60;
    for (int s = from; s < (from ? SPLITS : 3); ++s) {
        i64 sum = 0;
        for (int c = 0; c < ch_; ++c) {
            for (int i = 0; i < 3 * FRAME; ++i) w.tmp[i] = (i64)at[(i - FRAME) * 2 + c] << FRAC;
            const int size = FRAME >> s;
            transform(w.dct, w.tmp + FRAME, s, size, size);
            for (int k = 0; k < 1 << s; ++k) {
                listen(w.tmp + FRAME + k * size, w.bands[s], w.hearing[s], quality_, w.level[0], w.tone);
                sum += bitsFor(w.level[0], w.bands[s]) + w.bands[s].n * 256 * 3;
            }
        }
        if (sum < cost) { cost = sum; best = s; }
    }
    w.split[slot] = best;
}

void Encoder::encodeFrame() {
    Work& w = *w_;
    const int s = w.split[1], size = FRAME >> s;
    const Bands& B = w.bands[s];
    const bool first = coded_ == 0, final = total_ <= (coded_ + 1) * FRAME;
    for (int c = 0; c < ch_; ++c) {
        for (int i = 0; i < 3 * FRAME; ++i) w.tmp[i] = (i64)w.pcm[i * 2 + c] << FRAC;
        transform(w.dct, w.tmp + FRAME, s, first ? 0 : FRAME >> w.split[0], final ? 0 : FRAME >> w.split[2]);
        memcpy(w.spec[c], w.tmp + FRAME, sizeof(i64) * FRAME);
    }
    // Оригинал ждёт, пока распакуется то, что запишем: из него считается второй слой.
    i16* keep = w.origin + (inGroup_ + 1) * FRAME * ch_;
    for (int i = 0; i < FRAME; ++i) for (int c = 0; c < ch_; ++c) keep[i * ch_ + c] = w.pcm[(FRAME + i) * 2 + c];

    Core::readSplit(w.out, w.model, w.lastSplit, s);
    if (w.lastSplit != s) memset(w.last, 0, sizeof(w.last));
    w.lastSplit = s;
    for (int k = 0; k < 1 << s; ++k) {
        for (int c = 0; c < ch_; ++c) listen(w.spec[c] + k * size, B, w.hearing[s], quality_, w.level[c], w.tone);
        if (ch_ == 2) {
            // Общее и разность вместо левого и правого, где так короче.
            i64 *l = w.spec[0] + k * size, *r = w.spec[1] + k * size;
            for (int b = 0; b < B.n; ++b) {
                u64 em = 0, es = 0;
                for (int i = B.at[b]; i < B.at[b + 1]; ++i) { const u64 m = (u64)absOf((l[i] + r[i]) >> 5), d = (u64)absOf((l[i] - r[i]) >> 5); em += m * m; es += d * d; }
                const int n = log2q((u64)(B.at[b + 1] - B.at[b]));
                const Level a = w.level[0][b], z = w.level[1][b];
                const int noise = a.noise < z.noise ? a.noise : z.noise;
                const Level m = { em ? log2q(em) + 9 * 256 - n : NOWHERE, noise }, d = { es ? log2q(es) + 9 * 256 - n : NOWHERE, noise };
                auto cost = [](const Level& v) { const int x = v.mean - v.noise + 256; return x > 0 ? x : 0; };
                w.side[b] = cost(m) + cost(d) < cost(a) + cost(z);
                if (!w.side[b]) continue;
                unMidSide(l, r, B.at[b], B.at[b + 1]);          // поворот сам себе обратный
                w.level[0][b] = m; w.level[1][b] = d;
            }
        }
        Core::readSides(w.out, w.model, w.side, B.n, ch_);
        for (int c = 0; c < ch_; ++c) {
            const i64* x = w.spec[c] + k * size;
            for (int b = 0; b < B.n; ++b) {
                const Level& lv = w.level[c][b];
                w.block.step[b] = w.block.noise[b] = 0;
                if (lv.mean == NOWHERE) { for (int i = B.at[b]; i < B.at[b + 1]; ++i) w.block.q[i] = 0; continue; }
                // Шум равномерного квантования равен шагу в квадрате на 12.
                int v = ((lv.noise + 918) / 2 - 5 * 256 + 32) / 64 + 1;
                v = v < 1 ? 1 : v > STEP_MAX ? STEP_MAX : v;
                const int was = w.last[c][b];
                if (was && (v == was + 1 || v == was - 1)) v = was;         // мелкое шевеление шага дороже пользы
                w.last[c][b] = (u8)v;
                const i64 step = stepOf(v);
                bool any = false;
                for (int i = B.at[b]; i < B.at[b + 1]; ++i) {
                    const i64 a = absOf(x[i]);
                    i64 q = (a + step * 27 / 64) / step;
                    if (q > 1 << 23) q = 1 << 23;
                    if (q) any = true;
                    w.block.q[i] = (i32)(x[i] < 0 ? -q : q);
                }
                if (any) { w.block.step[b] = (u8)v; continue; }
                // Полоса не дотянула до шага: вместо дыры ровный шум той же мощности.
                const int n = (lv.mean / 2 - 4 * 256 - 64) / 128 + 1;
                if (!exact_ && n >= 1 && lv.mean > w.hearing[s].quiet[b]) w.block.noise[b] = (u8)(n > NOISE_MAX ? NOISE_MAX : n);
            }
            codeBlock(w.out, w.model, w.mem[c], w.block, B, size, c, c ? w.mem[0].mag : nullptr);
        }
    }
    ++coded_; ++inGroup_;
}

bool Encoder::closeGroup(bool last) {
    Work& w = *w_;
    if (!inGroup_) return true;
    const u64 n = w.out.finish();
    if (!n) return fail("Пачка вышла слишком большой");
    // Распаковываем своё же: кадры выходят со сдвигом на один, хвост файла - сразу.
    u64 m = 0; u32 crc = 0;
    if (exact_) {
        Writer fine; fine.begin(w.fine, GROUP_BYTES_MAX);
        w.residue.reset();
        w.core.group(w.data, n);
        const u64 base = coded_ - (u64)inGroup_;            // номер первого кадра пачки
        auto refine = [&](int slot) {
            const i16* real = w.origin + slot * FRAME * ch_;
            const u64 begin = (base + (u64)slot - 1) * FRAME;
            const int len = begin >= total_ ? 0 : total_ - begin < FRAME ? (int)(total_ - begin) : FRAME;
            for (int i = 0; i < len; ++i) for (int c = 0; c < ch_; ++c) w.residue.code(fine, c, (i32)real[i * ch_ + c] - w.decoded[i * ch_ + c]);
            crc = crc32(real, (u64)len * (u64)ch_ * 2, crc);
        };
        for (int f = 0; f < inGroup_; ++f) if (w.core.frame(w.decoded)) refine(f);
        if (last) { w.core.tail(w.decoded); refine(inGroup_); }
        m = fine.finish();
        if (!m) return fail("Второй слой вышел слишком большим");
    }
    memcpy(w.origin, w.origin + inGroup_ * FRAME * ch_, sizeof(i16) * FRAME * (usize)ch_);

    if (groups_ == groupCap_) {
        const int cap = groupCap_ ? groupCap_ * 2 : 256;
        u32* p = static_cast<u32*>(heap::kmalloc((u64)cap * 4));
        if (!p) return fail("Не хватило памяти");
        if (index_) { memcpy(p, index_, (usize)groups_ * 4); heap::kfree(index_); }
        index_ = p; groupCap_ = cap;
    }
    index_[groups_++] = (u32)(GROUP_HEADER + n + m);
    u8 h[GROUP_HEADER];
    set32(h, (u32)n); set32(h + 4, (u32)m); set32(h + 8, crc32(w.data, n)); set32(h + 12, crc);
    if (!put(h, sizeof h) || !put(w.data, n) || !put(w.fine, m)) return false;
    exactBytes_ += m;
    inGroup_ = 0;
    w.out.begin(w.data, GROUP_BYTES_MAX);
    w.model = Model{};
    for (Memory& k : w.mem) k.size = 0;
    memset(w.last, 0, sizeof(w.last));
    w.lastSplit = 0;
    return true;
}

bool Encoder::finish() {
    if (!w_ || *error_) return false;
    if (!total_) return fail("Звука нет");
    // Тишина после конца проталкивает оставшиеся кадры.
    const u64 frames = (total_ + FRAME - 1) / FRAME;
    while (coded_ < frames) if (!push()) return false;
    if (!closeGroup(true)) return false;
    const u64 indexAt = written_;
    for (int i = 0; i < groups_; ++i) { u8 b[4]; set32(b, index_[i]); if (!put(b, 4)) return false; }
    u64 body = 0;
    for (int i = 0; i < groups_; ++i) body += index_[i];
    u8 h[HEADER] = {};
    memcpy(h, MAGIC, 4);
    h[4] = (u8)VERSION; h[5] = (u8)ch_; h[6] = exact_ ? F_EXACT : 0; h[7] = (u8)quality_;
    set32(h + 8, rate_); set32(h + 12, (u32)groups_);
    set64(h + 16, total_); set64(h + 24, indexAt - body); set64(h + 32, indexAt);
    set32(h + 40, crc32(h, 40));
    return sink_->patch(0, h, HEADER) || fail("Файл не дописался");
}

bool dropExact(Source* from, Sink* to) {
    u8 h[HEADER];
    if (from->readAt(0, h, HEADER) != HEADER || memcmp(h, MAGIC, 4) || get32(h + 40) != crc32(h, 40)) return false;
    const u32 groups = get32(h + 12);
    const u64 body = get64(h + 24), indexAt = get64(h + 32), size = from->size();
    if (body < HEADER || indexAt > size || body > indexAt || groups > (size - indexAt) / 4) return false;
    u8* buf = static_cast<u8*>(heap::kmalloc(GROUP_BYTES_MAX));
    u8* index = static_cast<u8*>(heap::kmalloc((u64)groups * 4 + 1));
    bool ok = buf && index;
    for (u64 at = 0; ok && at < body;) {
        const u64 n = body - at < GROUP_BYTES_MAX ? body - at : GROUP_BYTES_MAX;
        ok = from->readAt(at, buf, n) == (i64)n && to->write(buf, n);
        at += n;
    }
    ok = ok && from->readAt(indexAt, index, (u64)groups * 4) == (i64)groups * 4;
    u64 at = body, out = body;
    for (u32 g = 0; ok && g < groups; ++g) {
        u8 gh[GROUP_HEADER];
        const u32 whole = get32(index + g * 4);
        ok = whole >= GROUP_HEADER && whole <= indexAt - at && from->readAt(at, gh, GROUP_HEADER) == GROUP_HEADER;
        const u32 n = ok ? get32(gh) : 0;
        ok = ok && n <= GROUP_BYTES_MAX && n <= whole - GROUP_HEADER && from->readAt(at + GROUP_HEADER, buf, n) == (i64)n;
        if (!ok) break;
        set32(gh + 4, 0); set32(gh + 12, 0);
        ok = to->write(gh, GROUP_HEADER) && to->write(buf, n);
        set32(index + g * 4, GROUP_HEADER + n);
        at += whole; out += GROUP_HEADER + n;
    }
    ok = ok && to->write(index, (u64)groups * 4);
    h[6] &= (u8)~F_EXACT;
    set64(h + 32, out); set32(h + 40, crc32(h, 40));
    ok = ok && to->patch(0, h, HEADER);
    heap::kfree(buf); heap::kfree(index);
    return ok;
}
}
