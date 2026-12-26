// ЫвакОС - чтение PDF: страницы, текст и рисование на поверхность.

#pragma once
#include "../ui/core.hpp"

namespace yvak::doc::pdf {

class Document {
public:
    struct Impl;

    // Данные должны жить, пока жив документ: внутрь кладётся указатель.
    static Document* open(const yvak::u8* data, yvak::u64 size);
    ~Document();

    int  pages() const;
    void pageSize(int i, float& w, float& h) const;   // в пунктах, 72 на дюйм
    bool render(int i, yvak::ui::Surface& out, float scale);
    int  text(int i, char* out, int cap);

private:
    Document() {}
    Impl* im = nullptr;
};

bool looksLikePdf(const yvak::u8* d, yvak::u64 n);
}
