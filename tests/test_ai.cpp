// Тест ядерного кода языковой модели, собранный под хост.
//
// Смысл в том, чтобы ловить ошибки до загрузки системы. Здесь собираются
// НАСТОЯЩИЕ kernel/src/ai/ykm.cpp и tokenizer.cpp, читают настоящий
// models/model.ykm и сверяются с числами, посчитанными эталоном на Python
// (tools/ykm_ref.py). Расхождение здесь означает, что и в ядре будет мусор,
// только там его нечем разглядывать.
//
// Если models/model.ykm нет, тест молча пропускается: файл в репозиторий не
// кладётся, он весит около гигабайта.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <initializer_list>

#include "../kernel/src/ai/ykm.hpp"
#include "../kernel/src/ai/tokenizer.hpp"
#include "../kernel/src/ai/mathf.hpp"
#include "../kernel/src/ai/llama.hpp"

using namespace yvak;
using namespace yvak::ai;

static int g_fail = 0;
#define CHECK(cond, ...) do { if (!(cond)) { printf("  ПРОВАЛ: "); printf(__VA_ARGS__); printf("\n"); ++g_fail; } } while (0)

static void checkNear(const char* what, double got, double want, double tol) {
    if (std::fabs(got - want) > tol) {
        printf("  ПРОВАЛ: %s = %.8f, ожидалось %.8f (допуск %.1e)\n", what, got, want, tol);
        ++g_fail;
    }
}

// Тот же детерминированный вектор, что и в эталоне.
static void makeX(float* x, u32 n) {
    for (u32 i = 0; i < n; ++i)
        x[i] = static_cast<float>((i * 2654435761u) % 1000u) / 1000.0f - 0.5f;
}

static void testMath() {
    printf("математика:\n");
    checkNear("expf_(0)", expf_(0.0f), 1.0, 1e-6);
    checkNear("expf_(1)", expf_(1.0f), 2.718281828, 1e-5);
    checkNear("expf_(-7.5)", expf_(-7.5f), 5.53084370e-4, 1e-9);
    checkNear("expf_(11.25)", expf_(11.25f), 76879.9199, 1.0);
    checkNear("sqrtf_(2)", sqrtf_(2.0f), 1.41421356, 1e-6);

    // RoPE доходит до сотен радиан - тут и вылезает плохое приведение аргумента.
    for (double a : {0.0, 0.5, 3.14159, 12.75, 137.25, 511.5}) {
        float s, c;
        sincosf_(static_cast<float>(a), s, c);
        char name[64];
        snprintf(name, sizeof(name), "sin(%.2f)", a);
        checkNear(name, s, std::sin(static_cast<double>(static_cast<float>(a))), 2e-5);
        snprintf(name, sizeof(name), "cos(%.2f)", a);
        checkNear(name, c, std::cos(static_cast<double>(static_cast<float>(a))), 2e-5);
    }
    checkNear("powd(500000, 0.25)", powd(500000.0, 0.25), std::pow(500000.0, 0.25), 1e-6);
}

struct RowCase {
    const char* name;
    u32 type;
    float first[4];
    float dot0;
    float dot7;
};

int main() {
    testMath();

    FILE* f = fopen("models/model.ykm", "rb");
    if (!f) {
        printf("models/model.ykm не найден - тест модели пропущен\n");
        return g_fail ? 1 : 0;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    auto* blob = static_cast<u8*>(malloc(static_cast<size_t>(size)));
    if (!blob || fread(blob, 1, static_cast<size_t>(size), f) != static_cast<size_t>(size)) {
        printf("не смог прочитать модель\n");
        return 1;
    }
    fclose(f);

    printf("модель: %.2f ГБ\n", static_cast<double>(size) / 1e9);

    Model m;
    if (!m.open(blob, static_cast<u64>(size))) {
        printf("  ПРОВАЛ: open: %s\n", m.error());
        return 1;
    }
    const Header& h = m.hdr();
    printf("заголовок: слоёв %u, d_model %u, голов %u/%u, словарь %u\n",
           h.nLayers, h.dModel, h.nHeads, h.nKvHeads, h.nVocab);
    CHECK(h.nLayers == 16, "слоёв %u, ожидалось 16", h.nLayers);
    CHECK(h.dModel == 2048, "d_model %u", h.dModel);
    CHECK(h.nHeads == 32 && h.nKvHeads == 8, "головы %u/%u", h.nHeads, h.nKvHeads);
    CHECK(h.dHead == 64, "d_head %u", h.dHead);

    // ---- деквантование и скалярное произведение ----
    printf("тензоры (числа из tools/ykm_ref.py):\n");
    const RowCase cases[] = {
        {"blk.0.attn_q.weight",    T_Q8_0,
         {-0.01847839f, 0.00750685f, 0.02540779f, -0.00461960f},  0.18853164f, -0.18986134f},
        {"blk.0.ffn_gate.weight",  T_Q4_0,
         { 0.02559662f, -0.01023865f, -0.01535797f, -0.00000000f}, -0.25197396f, -0.45252541f},
        {"token_embd.weight",      T_Q4_0,
         { 0.00762177f, 0.01524353f, 0.02286530f, -0.00762177f},  0.54540318f,  0.36076111f},
    };

    auto* x = static_cast<float*>(malloc(8192 * sizeof(float)));
    auto* row = static_cast<float*>(malloc(8192 * sizeof(float)));

    for (const RowCase& c : cases) {
        Tensor t = m.find(c.name);
        if (!t) { printf("  ПРОВАЛ: нет тензора %s\n", c.name); ++g_fail; continue; }
        CHECK(t.type == c.type, "%s: тип %u, ожидался %u", c.name, t.type, c.type);

        dequantRow(t, 0, row);
        for (int i = 0; i < 4; ++i) {
            char nm[96];
            snprintf(nm, sizeof(nm), "%s row0[%d]", c.name, i);
            checkNear(nm, row[i], c.first[i], 1e-6);
        }

        makeX(x, t.rowLen);
        char nm[96];
        snprintf(nm, sizeof(nm), "%s dot(row0)", c.name);
        checkNear(nm, dotRow(t, 0, x), c.dot0, 2e-4);
        snprintf(nm, sizeof(nm), "%s dot(row7)", c.name);
        checkNear(nm, dotRow(t, 7, x), c.dot7, 2e-4);

        printf("  %-24s тип %u  строк %u по %u - сходится\n",
               c.name, t.type, t.nRows, t.rowLen);
    }

    // Норма читается как f32 напрямую - проверим, что не съехало смещение.
    Tensor on = m.find("output_norm.weight");
    if (on) {
        const auto* g = reinterpret_cast<const float*>(on.data);
        checkNear("output_norm[0]", g[0], 2.453125, 1e-6);
        checkNear("output_norm[3]", g[3], 1.9453125, 1e-6);
    } else { printf("  ПРОВАЛ: нет output_norm.weight\n"); ++g_fail; }

    // findLayer собирает имя без snprintf - проверим двузначный слой.
    CHECK(static_cast<bool>(m.findLayer(15, "ffn_down")), "findLayer(15, ffn_down) не нашёл");
    CHECK(static_cast<bool>(m.findLayer(0, "attn_q")), "findLayer(0, attn_q) не нашёл");

    // ---- токенизатор ----
    printf("токенизатор:\n");
    Tokenizer tok;
    if (!tok.init(m.tokBlob(), m.tokSize())) {
        printf("  ПРОВАЛ: init: %s\n", tok.error());
        return 1;
    }

    struct TokCase { const char* text; u32 n; u32 ids[16]; };
    const TokCase tcases[] = {
        {"Hello world", 2, {9906, 1917}},
        {"Привет, как дела?", 7, {54745, 28089, 8341, 11, 52770, 123936, 30}},
        {"The capital of France is", 5, {791, 6864, 315, 9822, 374}},
        {"Столица России - город", 6, {74598, 101745, 87994, 108190, 482, 107317}},
    };
    for (const TokCase& c : tcases) {
        u32 out[64];
        u32 n = tok.encode(c.text, out, 64);
        bool ok = (n == c.n);
        for (u32 i = 0; ok && i < n; ++i) ok = (out[i] == c.ids[i]);
        if (!ok) {
            printf("  ПРОВАЛ: \"%s\" -> ", c.text);
            for (u32 i = 0; i < n; ++i) printf("%u ", out[i]);
            printf("| ожидалось ");
            for (u32 i = 0; i < c.n; ++i) printf("%u ", c.ids[i]);
            printf("\n");
            ++g_fail;
        } else {
            printf("  \"%s\" -> %u токенов, сходится\n", c.text, n);
        }

        // И обратно: склейка должна дать исходный текст.
        char back[256];
        u32 o = 0;
        for (u32 i = 0; i < n; ++i) o += tok.decode(out[i], back + o, sizeof(back) - 1 - o);
        back[o] = 0;
        CHECK(strcmp(back, c.text) == 0, "обратно получилось \"%s\"", back);
    }

    // ---- полный прямой проход ----
    // Это главная проверка: считаем тот же промпт, что и эталон на Python, и
    // сверяем логиты. Совпало - значит внимание, RoPE, GQA, RMSNorm и SwiGLU
    // в ядре собраны правильно, и в QEMU можно идти уже без сюрпризов.
    printf("прямой проход:\n");
    static Llama llama;
    if (!llama.load(blob, static_cast<u64>(size), 64)) {
        printf("  ПРОВАЛ: load: %s\n", llama.error());
        ++g_fail;
    } else {
        const char* prompt = "The capital of France is";
        // Llama ждёт в начале служебный токен BOS. Без него модель отвечает
        // правильно, но логиты заметно другие - это и разошлось с эталоном.
        u32 ids[32];
        ids[0] = h.bos;
        u32 n = 1 + tok.encode(prompt, ids + 1, 31);
        const float* logits = nullptr;
        for (u32 i = 0; i < n; ++i) logits = llama.forward(ids[i], i);
        if (!logits) { printf("  ПРОВАЛ: forward вернул nullptr\n"); ++g_fail; }
        else {
            u32 best = 0;
            for (u32 i = 1; i < h.nVocab; ++i) if (logits[i] > logits[best]) best = i;
            char piece[32];
            u32 pl = tok.decode(best, piece, sizeof(piece) - 1);
            piece[pl] = 0;
            printf("  \"%s\" -> токен %u (\"%s\"), логит %.4f\n", prompt, best, piece, logits[best]);
            CHECK(best == 12366, "argmax %u, ожидался 12366 (ĠParis)", best);
            // Эталон на Python даёт 18.512634. Расхождение в пределах пары
            // сотых - это разный порядок суммирования, а не ошибка.
            checkNear("логит ĠParis", logits[12366], 18.512634, 0.05);
            checkNear("логит Ġnot",   logits[539],   14.682599, 0.05);
            checkNear("логит ĠBerlin", logits[20437], 14.538782, 0.05);
        }
    }

    printf(g_fail ? "\nПРОВАЛЕНО: %d\n" : "\nВсё сошлось\n", g_fail);
    return g_fail ? 1 : 0;
}
