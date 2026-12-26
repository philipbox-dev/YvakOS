#include "docload.hpp"
#include "../doc/office.hpp"
#include "../mem/heap.hpp"
#include "../ui/text.hpp"

namespace yvak::desk {
namespace {
constexpr int SHEET = 760, MARGIN = 64;          // обычный лист и его поля
constexpr int WIDE_MARGIN = 28, TABLE_SIZE = 13; // поля широкой таблицы и её кегль (doc/rich.hpp)
constexpr u64 MAX_DOC = 256ull << 20;
}

const char* loadDocument(ui::RichEdit& e, fs::Node* f, DocInfo& info) {
    info = DocInfo{};
    e.margin = MARGIN;
    if (!f || f->isDir) return "Файл не найден.";
    u64 n = fs::sizeOf(f);
    if (n > MAX_DOC) return "Файл больше 256 МБ.";
    if (!f->data && f->ext) fs::load(f);
    const u8* d = reinterpret_cast<const u8*>(f->data);
    if (n && !d) return "Файл не прочитался.";
    if (n >= 4 && !memcmp(d, "YKTX", 4)) { e.pageW = SHEET; if (e.load(d, (int)n)) return nullptr; }
    if (!n || !doc::knownName(f->name)) { e.pageW = SHEET; e.setPlain(n ? f->data : "", (int)n); return nullptr; }

    doc::Result r; u64 len = 0;
    u8* y = doc::convert(d, n, f->name, len, r);
    if (!y) return r.error ? r.error : "Не хватает памяти.";
    // Таблица шире листа: лист раздвигается под неё.
    int table = (r.cols + 1) * ui::textWidth(ui::font(TABLE_SIZE, ui::REGULAR, ui::MONO), "0");
    if (table > SHEET - MARGIN * 2) e.margin = WIDE_MARGIN;
    e.pageW = table + e.margin * 2 > SHEET ? table + e.margin * 2 : SHEET;
    bool ok = e.load(y, (int)len);
    heap::kfree(y);
    if (!ok) return "Не хватает памяти.";
    info.foreign = true; info.kind = r.kind; info.cutShort = r.cutShort;
    return nullptr;
}
}
