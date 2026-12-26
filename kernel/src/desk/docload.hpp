// ЫвакОС - файл документа в редактор текста: свой .ykd, чужие форматы (doc/office) и
// простой текст. Общее для "Документов" и "Текста".
#pragma once
#include "desk.hpp"
#include "../ui/richtext.hpp"

namespace yvak::desk {
struct DocInfo {
    bool foreign = false;        // пришёл из чужого формата: сохранять только под новым именем
    const char* kind = "";       // "Word 97-2003"
    bool cutShort = false;       // показан не целиком
};
// nullptr - открылся, иначе причина.
const char* loadDocument(ui::RichEdit& e, fs::Node* f, DocInfo& info);
}
