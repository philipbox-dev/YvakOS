// ЫвакОС - реализация службы языковой модели.

#include "service.hpp"
#include "llama.hpp"
#include "../sched/sched.hpp"
#include "../cpu/pit.hpp"
#include "../cpu/fpu.hpp"
#include "../fs/ramfs.hpp"
#include "../mem/pmm.hpp"
#include "../apps/shell.hpp"
#include "../mem/heap.hpp"
#include "../lib/klog.hpp"

namespace yvak::desk { bool isPrimaryUser(); }

namespace yvak::ai::service {
namespace {
constexpr u32 PROMPT_CAP = 1024;
constexpr u32 TOKENS_CAP = 512;
constexpr u32 DEFAULT_CTX = 512;
constexpr u32 TEXT_CAP = 6144;
constexpr int TITLE_CAP = 40;

const char* const CHATS_DIR = "Чаты";
const char* const CHATS_FILE = "чаты.txt";

const u8* g_blob = nullptr;
u64 g_blobSize = 0;

Llama g_llama;
State g_state = ST_ABSENT;
const char* g_error = "";
int g_percent = 0;
const char* g_phase = "";

struct Special { u32 bos, startHeader, endHeader, eot; bool ok; };
Special g_sp = {};

float g_temp = 0.7f;
u32   g_maxTokens = 160;
char  g_system[256] = "Ты помощник операционной системы ЫвакОС. Отвечай кратко, "
                      "по делу и на русском языке.";

struct Chat {
    bool used = false;
    char title[TITLE_CAP] = "";
    char text[TEXT_CAP] = "";
    u32  textLen = 0;
    u32  pos = 0;
    u64  snapPhys = 0;
    u64  snapPages = 0;
    bool remembered = false;
};

Chat g_chats[MAX_CHATS];
int  g_cur = 0;
u64  g_snapBytes = 0;

enum Req { REQ_NONE, REQ_LOAD, REQ_ASK };
volatile int  g_req = REQ_NONE;
volatile bool g_stop = false;
int g_thread = -1;

char g_prompt[PROMPT_CAP];
u32  g_tokens[TOKENS_CAP];
u64  g_tokensDone = 0;
u64  g_msPerToken = 0;
u32  g_seed = 20260903u;

u64 slen(const char* s) { u64 n = 0; while (s[n]) ++n; return n; }

void sCopy(char* dst, const char* src, u64 cap) {
    u64 i = 0;
    for (; src[i] && i + 1 < cap; ++i) dst[i] = src[i];
    dst[i] = 0;
}

u64 nowMs() {
    const u64 hz = pit::hz() ? pit::hz() : 100;
    return pit::ticks() * 1000 / hz;
}

Chat& cur() { return g_chats[g_cur]; }

void emit(const char* s, u32 n) {
    Chat& c = cur();
    if (n >= TEXT_CAP) { s += n - TEXT_CAP / 2; n = TEXT_CAP / 2; }
    if (c.textLen + n + 1 > TEXT_CAP) {
        u32 drop = c.textLen + n + 1 - TEXT_CAP;
        if (drop > c.textLen) drop = c.textLen;
        for (u32 i = drop; i < c.textLen; ++i) c.text[i - drop] = c.text[i];
        c.textLen -= drop;
    }
    for (u32 i = 0; i < n; ++i) c.text[c.textLen++] = s[i];
    c.text[c.textLen] = 0;
}

void emitStr(const char* s) { emit(s, static_cast<u32>(slen(s))); }

void setProgress(int p, const char* phase) { g_percent = p; g_phase = phase; }

void dropSnapshot(Chat& c) {
    if (!c.snapPhys) return;
    for (u64 i = 0; i < c.snapPages; ++i) pmm::free(c.snapPhys + i * pmm::PAGE);
    g_snapBytes -= c.snapPages * pmm::PAGE;
    c.snapPhys = 0;
    c.snapPages = 0;
    c.remembered = false;
}

void takeSnapshot(Chat& c) {
    dropSnapshot(c);
    if (c.pos == 0) return;
    const u64 bytes = g_llama.kvSnapshotBytes(c.pos);
    if (!bytes) return;
    const u64 pages = (bytes + pmm::PAGE - 1) / pmm::PAGE;
    const u64 phys = pmm::allocContiguous(pages);
    if (!phys) return;
    if (!g_llama.kvSave(pmm::phys2virt(phys), c.pos)) {
        for (u64 i = 0; i < pages; ++i) pmm::free(phys + i * pmm::PAGE);
        return;
    }
    c.snapPhys = phys;
    c.snapPages = pages;
    c.remembered = true;
    g_snapBytes += pages * pmm::PAGE;
}

bool push(u32& n, u32 tok) {
    if (n >= TOKENS_CAP) return false;
    g_tokens[n++] = tok;
    return true;
}

bool pushText(u32& n, const char* text) {
    if (n >= TOKENS_CAP) return false;
    n += g_llama.tok().encode(text, g_tokens + n, TOKENS_CAP - n);
    return true;
}

bool pushHeader(u32& n, const char* role) {
    if (!push(n, g_sp.startHeader)) return false;
    if (!pushText(n, role)) return false;
    if (!push(n, g_sp.endHeader)) return false;
    return pushText(n, "\n\n");
}

u32 buildTurn(const char* user, bool fresh) {
    u32 n = 0;
    if (fresh) {
        push(n, g_sp.bos);
        pushHeader(n, "system");
        pushText(n, g_system);
        push(n, g_sp.eot);
    }
    pushHeader(n, "user");
    pushText(n, user);
    push(n, g_sp.eot);
    pushHeader(n, "assistant");
    return n;
}

// Модель файлом: на флешке полной сборки она в раздел EFI не влезает (там корень
// Linux), а модулем её читала бы прошивка при каждом старте. Поэтому лежит на
// разделе данных или на другой флешке и читается при первой загрузке Разума.
char g_filePath[200] = "";
u64 g_probeMs = 0;
u8* g_fileBlob = nullptr;

bool tryPath(const char* path) {
    fs::Node* f = fs::resolve(path, nullptr);
    if (!f || f->isDir || fs::sizeOf(f) < (1u << 20)) return false;
    sCopy(g_filePath, path, sizeof(g_filePath));
    return true;
}

// Где искать: общая папка /home/.models (видят все пользователи), свой дом,
// корень любой подключённой флешки и её папка models.
bool findModelFile() {
    if (tryPath("/home/.models/model.ykm")) return true;
    char p[200];
    const char* home = shell::userHome();
    sCopy(p, home, sizeof(p)); u64 n = slen(p);
    sCopy(p + n, "/model.ykm", sizeof(p) - n);
    if (tryPath(p)) return true;
    fs::Node* media = fs::resolve("/media", nullptr);
    if (!media) return false;
    fs::list(media);
    for (fs::Node* d = media->firstChild; d; d = d->nextSibling) {
        if (!d->isDir) continue;
        sCopy(p, "/media/", sizeof(p)); n = slen(p);
        sCopy(p + n, d->name, sizeof(p) - n); n = slen(p);
        sCopy(p + n, "/model.ykm", sizeof(p) - n);
        if (tryPath(p)) return true;
        sCopy(p + n, "/models/model.ykm", sizeof(p) - n);
        if (tryPath(p)) return true;
    }
    return false;
}

// Без модуля смотрим файл не чаще раза в 3 секунды: state() зовут из отрисовки.
void probeFile() {
    if (g_blob || g_state != ST_ABSENT) return;
    u64 now = nowMs();
    if (g_probeMs && now - g_probeMs < 3000) return;
    g_probeMs = now;
    if (findModelFile()) { g_state = ST_UNLOADED; klog::f("разум: модель файлом %s\n", g_filePath); }
}

// Читаем файл в память кусками по 4 МБ, с процентами в окне Разума.
bool readModelFile() {
    fs::Node* f = fs::resolve(g_filePath, nullptr);
    if (!f) { g_error = "файл модели пропал"; return false; }
    u64 size = fs::sizeOf(f);
    u8* buf = static_cast<u8*>(heap::kmalloc(size));
    if (!buf) { g_error = "не хватило памяти под модель"; return false; }
    constexpr u64 CHUNK = 4ull << 20;
    for (u64 off = 0; off < size; off += CHUNK) {
        u64 n = size - off < CHUNK ? size - off : CHUNK;
        if (fs::readAt(f, off, buf + off, n) != (i64)n) { heap::kfree(buf); g_error = "модель не прочиталась с диска"; return false; }
        setProgress((int)(off * 30 / size), "читаю модель с диска");
    }
    g_fileBlob = buf;
    g_blob = buf;
    g_blobSize = size;
    klog::f("разум: модель прочитана, %llu МБ\n", (unsigned long long)(size >> 20));
    return true;
}

void doLoad() {
    setProgress(0, "начинаем");
    if (!g_blob && g_filePath[0] && !readModelFile()) { g_state = ST_UNLOADED; return; }
    if (!g_llama.load(g_blob, g_blobSize, DEFAULT_CTX, setProgress)) {
        g_error = g_llama.error();
        g_state = ST_UNLOADED;
        return;
    }

    const Tokenizer& t = g_llama.tok();
    g_sp.bos = t.findToken("<|begin_of_text|>");
    g_sp.startHeader = t.findToken("<|start_header_id|>");
    g_sp.endHeader = t.findToken("<|end_header_id|>");
    g_sp.eot = t.findToken("<|eot_id|>");
    g_sp.ok = g_sp.bos != Tokenizer::NOT_FOUND && g_sp.startHeader != Tokenizer::NOT_FOUND &&
              g_sp.endHeader != Tokenizer::NOT_FOUND && g_sp.eot != Tokenizer::NOT_FOUND;
    if (!g_sp.ok) {
        g_sp.bos = g_llama.hdr().bos;
        g_sp.startHeader = g_sp.endHeader = g_sp.eot = g_llama.hdr().eos;
    }

    g_error = "";
    g_state = ST_READY;
    setProgress(100, "готово");
}

void doAsk() {
    Chat& c = cur();

    const bool fresh = !c.remembered || c.pos == 0;
    if (fresh) c.pos = 0;
    else if (!g_llama.kvRestore(pmm::phys2virt(c.snapPhys), c.pos)) c.pos = 0;

    if (c.textLen) emitStr("\n\n");
    emitStr("> ");
    emitStr(g_prompt);
    emitStr("\n");

    if (!c.title[0]) {
        u32 k = 0;
        while (g_prompt[k] && k < TITLE_CAP - 4 && g_prompt[k] != '\n') { c.title[k] = g_prompt[k]; ++k; }

        while (k > 0 && (static_cast<u8>(c.title[k - 1]) & 0xC0) == 0x80) --k;
        c.title[k] = 0;
    }

    const u32 n = buildTurn(g_prompt, fresh);
    if (n == 0) { emitStr("[пустой запрос]\n"); return; }
    if (c.pos + n >= g_llama.ctxSize()) {
        emitStr("[контекст заполнен - начните новый чат]\n");
        return;
    }

    const float* logits = nullptr;
    for (u32 i = 0; i < n; ++i) {
        logits = g_llama.forward(g_tokens[i], c.pos + i);
        if (!logits || g_stop) { emitStr("\n[прервано]\n"); c.pos += i; return; }
    }
    c.pos += n;

    u32 produced = 0;
    for (u32 k = 0; k < g_maxTokens && c.pos < g_llama.ctxSize(); ++k) {
        if (g_stop) { emitStr("\n[прервано]"); break; }

        const u32 next = g_llama.sample(logits, g_temp, g_seed);
        if (next == g_sp.eot || next == g_llama.hdr().eos) break;

        char piece[32];
        const u32 len = g_llama.tok().decode(next, piece, sizeof(piece) - 1);
        piece[len] = 0;
        emit(piece, len);
        ++produced;

        const u64 t0 = nowMs();
        logits = g_llama.forward(next, c.pos);
        g_msPerToken = nowMs() - t0;
        ++g_tokensDone;
        ++c.pos;
        if (!logits) break;
    }
    if (produced == 0) emitStr("[модель промолчала]");
    emitStr("\n");

    takeSnapshot(c);
    saveChats();
}

void worker() {
    for (;;) {
        const int req = g_req;
        if (req != REQ_NONE) {
            g_req = REQ_NONE;
            g_stop = false;

            sched::setWeight(g_thread, 4);
            if (req == REQ_LOAD) { g_state = ST_LOADING; doLoad(); }
            else { g_state = ST_BUSY; doAsk(); g_state = ST_READY; }
            sched::setWeight(g_thread, 1);
        }
        sched::nap();
    }
}

bool ensureThread() {
    if (g_thread >= 0) return true;
    g_thread = sched::create(worker);
    if (g_thread < 0) { g_error = "не удалось создать поток"; return false; }
    sched::setName(g_thread, "разум (модель)");
    return true;
}
}

void setBlob(const u8* data, u64 size) {
    g_blob = data;
    g_blobSize = size;
    if (data) g_state = ST_UNLOADED;
    g_chats[0].used = true;
}

State state() { probeFile(); return g_state; }
const char* error() { return g_error; }
int progressPercent() { return g_percent; }
const char* progressPhase() { return g_phase; }

bool requestLoad() {
    probeFile();
    if (g_state == ST_ABSENT) { g_error = "модель не приехала с загрузчиком"; return false; }
    if (g_state != ST_UNLOADED) return false;
    if (!fpu::available()) { g_error = "процессор без SSE2 - считать нечем"; return false; }
    if (!ensureThread()) return false;
    g_error = "";
    setProgress(0, "ожидание");
    g_state = ST_LOADING;
    g_req = REQ_LOAD;
    return true;
}

void requestUnload() {
    if (g_state != ST_READY) return;
    for (int i = 0; i < MAX_CHATS; ++i) dropSnapshot(g_chats[i]);
    for (int i = 0; i < MAX_CHATS; ++i) g_chats[i].pos = 0;
    g_llama.unload();
    g_state = ST_UNLOADED;
    setProgress(0, "выгружена");
}

bool ask(const char* text) {
    if (!text || !text[0]) return false;
    if (g_state == ST_ABSENT) { g_error = "модели нет в образе"; return false; }
    if (g_state == ST_UNLOADED) { g_error = "модель выгружена - сначала загрузите"; return false; }
    if (g_state != ST_READY) { g_error = "модель занята"; return false; }
    if (!ensureThread()) return false;
    sCopy(g_prompt, text, PROMPT_CAP);
    g_error = "";
    g_state = ST_BUSY;
    g_req = REQ_ASK;
    return true;
}

void stop() { g_stop = true; }

int chatCount() {
    int n = 0;
    for (int i = 0; i < MAX_CHATS; ++i) if (g_chats[i].used) ++n;
    return n;
}

int currentChat() { return g_cur; }

const char* chatTitle(int i) {
    if (i < 0 || i >= MAX_CHATS || !g_chats[i].used) return "";
    return g_chats[i].title[0] ? g_chats[i].title : "новый чат";
}

bool chatRemembered(int i) {
    return i >= 0 && i < MAX_CHATS && g_chats[i].used && g_chats[i].remembered;
}

bool selectChat(int i) {
    if (i < 0 || i >= MAX_CHATS || !g_chats[i].used) return false;
    if (g_state == ST_BUSY || g_state == ST_LOADING) return false;
    g_cur = i;
    return true;
}

bool newChat() {
    if (g_state == ST_BUSY || g_state == ST_LOADING) return false;
    for (int i = 0; i < MAX_CHATS; ++i) {
        if (g_chats[i].used) continue;
        g_chats[i] = Chat{};
        g_chats[i].used = true;
        g_cur = i;
        saveChats();
        return true;
    }
    g_error = "больше чатов не помещается";
    return false;
}

bool deleteChat(int i) {
    if (i < 0 || i >= MAX_CHATS || !g_chats[i].used) return false;
    if (g_state == ST_BUSY || g_state == ST_LOADING) return false;
    dropSnapshot(g_chats[i]);
    g_chats[i] = Chat{};
    if (chatCount() == 0) { g_chats[0].used = true; g_cur = 0; }
    else if (g_cur == i) {
        for (int k = 0; k < MAX_CHATS; ++k) if (g_chats[k].used) { g_cur = k; break; }
    }
    saveChats();
    return true;
}

const char* transcript() { return cur().text; }
u32 transcriptLen() { return cur().textLen; }

// Чаты лежали в корне, общие на всех. Теперь у каждого в ~/.ывак/Чаты; старые
// из корня забирает первый пользователь, они его и были.
fs::Node* chatsDir(bool create) {
    fs::Node* home = fs::resolve(shell::userHome(), nullptr);
    if (!home || !home->isDir) return nullptr;
    fs::Node* yv = fs::find(home, ".ывак");
    if (!yv && create) yv = fs::mkdir(home, ".ывак");
    fs::Node* dir = yv ? fs::find(yv, CHATS_DIR) : nullptr;
    if (dir) return dir;
    fs::Node* old = fs::find(fs::root(), CHATS_DIR);
    if (old && desk::isPrimaryUser()) {
        if (!yv) yv = fs::mkdir(home, ".ывак");
        // Корень и дом на разных разделах: move не всегда может, тогда копия.
        if (yv && fs::move(old, yv)) return old;
        if (yv) if (fs::Node* c = fs::copy(old, yv)) { fs::remove(old); return c; }
    }
    return create && yv ? fs::mkdir(yv, CHATS_DIR) : nullptr;
}

bool saveChats() {
    fs::Node* dir = chatsDir(true);
    if (!dir) return false;
    fs::Node* f = fs::find(dir, CHATS_FILE);
    if (!f) f = fs::createFile(dir, CHATS_FILE);
    if (!f) return false;

    fs::write(f, "", 0, false);
    for (int i = 0; i < MAX_CHATS; ++i) {
        if (!g_chats[i].used) continue;
        fs::write(f, "=== ", 4, true);
        fs::write(f, chatTitle(i), slen(chatTitle(i)), true);
        fs::write(f, " ===\n", 5, true);
        if (g_chats[i].textLen) fs::write(f, g_chats[i].text, g_chats[i].textLen, true);
        fs::write(f, "\n", 1, true);
    }
    return fs::mounted() ? fs::sync() : true;
}

void loadChats() {
    // Сначала чистим: при смене пользователя чужие чаты не должны остаться в памяти.
    for (int i = 0; i < MAX_CHATS; ++i) g_chats[i] = Chat{};
    fs::Node* dir = chatsDir(false);
    if (!dir) return;
    fs::Node* f = fs::find(dir, CHATS_FILE);
    if (f && !f->data && f->ext) fs::load(f);
    if (!f || !f->data || !f->size) return;

    int idx = -1;
    const char* p = f->data;
    const char* end = f->data + f->size;
    while (p < end) {
        const char* nl = p;
        while (nl < end && *nl != '\n') ++nl;
        const u64 lineLen = static_cast<u64>(nl - p);

        const bool isHead = lineLen >= 8 && p[0] == '=' && p[1] == '=' && p[2] == '=' && p[3] == ' ';
        if (isHead) {
            if (idx + 1 >= MAX_CHATS) break;
            ++idx;
            g_chats[idx].used = true;
            u64 t = 0;
            for (u64 k = 4; k + 4 <= lineLen && t < TITLE_CAP - 1; ++k, ++t) g_chats[idx].title[t] = p[k];
            while (t > 0 && g_chats[idx].title[t - 1] == ' ') --t;
            g_chats[idx].title[t] = 0;
        } else if (idx >= 0) {
            Chat& c = g_chats[idx];
            for (u64 k = 0; k < lineLen && c.textLen + 2 < TEXT_CAP; ++k) c.text[c.textLen++] = p[k];
            if (c.textLen + 2 < TEXT_CAP) c.text[c.textLen++] = '\n';
            c.text[c.textLen] = 0;
        }
        p = nl + 1;
    }
    if (idx < 0) { g_chats[0].used = true; }
    g_cur = 0;
}

float temperature() { return g_temp; }
void setTemperature(float t) {
    if (t < 0.0f) t = 0.0f;
    if (t > 1.5f) t = 1.5f;
    g_temp = t;
}
u32 temperatureTenths() { return static_cast<u32>(g_temp * 10.0f + 0.5f); }
void setTemperatureTenths(u32 t10) { setTemperature(static_cast<float>(t10) * 0.1f); }
u32 maxTokens() { return g_maxTokens; }
void setMaxTokens(u32 n) {
    if (n < 16) n = 16;
    if (n > 400) n = 400;
    g_maxTokens = n;
}
const char* systemPrompt() { return g_system; }
void setSystemPrompt(const char* s) { if (s) sCopy(g_system, s, sizeof(g_system)); }

u32 ctxUsed() { return cur().pos; }
u32 ctxSize() { return g_state == ST_READY || g_state == ST_BUSY ? g_llama.ctxSize() : 0; }
u64 weightBytes() { return g_blobSize; }
u64 runtimeBytes() { return g_llama.memoryBytes() + g_snapBytes; }
u64 msPerToken() { return g_msPerToken; }
u64 tokensDone() { return g_tokensDone; }

bool describe(u32& layers, u32& dModel, u32& heads, u32& vocab) {
    if (g_state != ST_READY && g_state != ST_BUSY) return false;
    const Header& h = g_llama.hdr();
    layers = h.nLayers; dModel = h.dModel; heads = h.nHeads; vocab = h.nVocab;
    return true;
}
}
