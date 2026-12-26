// ЫвакОС - сообщения чата на диске: запись, чтение и битые файлы.
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "tg/msgstore.hpp"

using namespace yvak;
using namespace yvak::tg;

static constexpr int LOCAL = 2000000000;
static const PeerKey CHAT{ P_USER, 42 };

static Msg* make(int id, const char* text) {
    Msg* m = new Msg{};
    m->chat = CHAT;
    m->id = id;
    if (text) m->text = strdup(text);
    return m;
}

static std::vector<u64> encode(const std::vector<Msg*>& list) {
    u32 size = storeSize(list.data(), (int)list.size(), LOCAL);
    std::vector<u64> out(size / 8 + 1);
    storeWrite(list.data(), (int)list.size(), LOCAL, reinterpret_cast<u8*>(out.data()));
    out.resize(size / 8);
    return out;
}

struct Got { int id; std::vector<char> text; };

static std::vector<Got> decode(const void* d, u32 len, PeerKey chat = CHAT) {
    std::vector<Got> got;
    storeRead((const u8*)d, len, chat, LOCAL, [&](const Msg& m, const char* text, u32 bytes) {
        got.push_back({ m.id, std::vector<char>(text, text + bytes) });
    });
    return got;
}

static void roundTrip() {
    auto file = encode({ make(1, "привет"), make(2, nullptr), make(3, "") });
    auto got = decode(file.data(), (u32)file.size() * 8);
    assert(got.size() == 3 && got[0].id == 1 && !strcmp(got[0].text.data(), "привет"));
    assert(got[1].text.empty() && got[2].text.size() == 1);
}

static void keepsLinkAddresses() {
    char block[32] = "ссылка";
    u32 len = (u32)strlen(block);
    strcpy(block + len + 1, "http://a");
    Msg* m = new Msg{};
    m->chat = CHAT; m->id = 5; m->nspans = 1;
    m->spans[0] = { 0, (int)len, SP_BOLD, (int)len + 1 };
    m->text = (char*)malloc(sizeof block);
    memcpy(m->text, block, sizeof block);
    auto file = encode({ m });
    auto got = decode(file.data(), (u32)file.size() * 8);
    assert(got.size() == 1 && !strcmp(got[0].text.data() + len + 1, "http://a"));
}

static void skipsLocalStubs() {
    auto file = encode({ make(1, "a"), make(LOCAL + 1, "черновик") });
    assert(decode(file.data(), (u32)file.size() * 8).size() == 1);
}

static void otherChatIsIgnored() {
    auto file = encode({ make(1, "a") });
    assert(decode(file.data(), (u32)file.size() * 8, PeerKey{ P_USER, 43 }).empty());
}

static void cutFileGivesWholeRecordsOnly() {
    auto file = encode({ make(1, "a"), make(2, "b") });
    u32 full = (u32)file.size() * 8;
    for (u32 len : { full - 8, full - 100, 16u, 8u, 0u }) assert(decode(file.data(), len).size() <= 1);
    assert(decode(file.data(), full - 8).size() == 1);
}

static void rejectsOldFormat() {
    auto file = encode({ make(1, "a") });
    reinterpret_cast<StoreHeader*>(file.data())->version = 99;
    assert(decode(file.data(), (u32)file.size() * 8).empty());
    file = encode({ make(1, "a") });
    reinterpret_cast<StoreHeader*>(file.data())->msgSize = 8;
    assert(decode(file.data(), (u32)file.size() * 8).empty());
}

static Msg* record(std::vector<u64>& file) {
    return reinterpret_cast<Msg*>(reinterpret_cast<u8*>(file.data()) + sizeof(StoreHeader) + sizeof(StoreRecord));
}

static void rejectsBrokenSpans() {
    auto file = encode({ make(1, "abc") });
    record(file)->nspans = MAX_SPANS + 1;
    assert(decode(file.data(), (u32)file.size() * 8).empty());
    file = encode({ make(1, "abc") });
    record(file)->nspans = 1;
    record(file)->spans[0] = { 0, 100, SP_BOLD, 0 };
    assert(decode(file.data(), (u32)file.size() * 8).empty());
    file = encode({ make(1, "abc") });
    record(file)->nspans = 1;
    record(file)->spans[0] = { 0, 1, SP_BOLD, 5000 };
    assert(decode(file.data(), (u32)file.size() * 8).empty());
}

static void rejectsUnterminatedText() {
    auto file = encode({ make(1, "abcdefg") });
    u8* text = reinterpret_cast<u8*>(record(file)) + sizeof(Msg);
    text[7] = 'x';
    assert(decode(file.data(), (u32)file.size() * 8).empty());
}

static void hugeLengthDoesNotEscape() {
    auto file = encode({ make(1, "a"), make(2, "b") });
    auto* r = reinterpret_cast<StoreRecord*>(reinterpret_cast<u8*>(file.data()) + sizeof(StoreHeader));
    r->textBytes = 0xFFFFFFF8u;
    assert(decode(file.data(), (u32)file.size() * 8).empty());
}

static void noiseDoesNotCrash() {
    srand(7);
    for (int round = 0; round < 200; ++round) {
        auto file = encode({ make(1, "первое"), make(2, "второе"), make(3, "третье") });
        u8* bytes = reinterpret_cast<u8*>(file.data());
        for (int k = 0; k < 40; ++k) bytes[(u32)rand() % (file.size() * 8)] = (u8)rand();
        decode(file.data(), (u32)file.size() * 8);
    }
}

static void sealTerminatesStrings() {
    Msg m{};
    memset(m.fromName, 'x', sizeof m.fromName);
    memset(m.reactions[0].emoji, 'x', sizeof m.reactions[0].emoji);
    storeSeal(m);
    assert(strlen(m.fromName) == sizeof m.fromName - 1 && strlen(m.reactions[0].emoji) < sizeof m.reactions[0].emoji);
}

int main() {
    roundTrip(); keepsLinkAddresses(); skipsLocalStubs(); otherChatIsIgnored();
    cutFileGivesWholeRecordsOnly(); rejectsOldFormat(); rejectsBrokenSpans();
    rejectsUnterminatedText(); hugeLengthDoesNotEscape(); noiseDoesNotCrash(); sealTerminatesStrings();
    puts("тест хранилища сообщений Телеграма пройден");
}
