// ЫвакОС - Ctrl+Z для файлов и Корзина, которая помнит, откуда что взяли (fileundo.cpp).
#pragma once
#include "desk.hpp"

namespace yvak::desk {
// Записать сделанное. Пути берутся до и после, узел к этому времени уже на новом месте.
// Имя действия - готовая подпись вида "Перенос", она же видна в меню "Отменить".
void undoMoved(const char* what, const char* from, fs::Node* now);
void undoCreated(const char* what, fs::Node* made);
// Всё между открытием и закрытием пачки отменяется одним нажатием.
struct UndoGroup {
    explicit UndoGroup(const char* what);
    ~UndoGroup();
};
bool undoMuted();                 // идёт сама отмена, записывать её не надо
void undoFiles();                 // Ctrl+Z: вернуть и сказать, что получилось
void redoFiles();
const char* undoFilesName();      // что вернёт Ctrl+Z, nullptr - нечего
const char* redoFilesName();
void undoFilesReset();            // сменился пользователь

// Откуда попал в Корзину файл с таким именем в ней. false - неизвестно.
bool trashOrigin(const char* nameInTrash, char* out, int cap);
// Перенести узел в папку dir под именем name, если место свободно.
bool relocate(fs::Node* n, fs::Node* dir, const char* name);
// Корзина лежит на том же диске: удаление обратимо и бесплатно. Иначе стирать насовсем.
bool trashReaches(fs::Node* n);
// Уведомление "В корзине" с кнопкой "Вернуть": вернёт именно это удаление.
void trashedNote(const char* text);
// Вернуть из Корзины туда, где лежало. Папки уже нет - в домашнюю. Возвращает новое место.
fs::Node* restoreTrashed(fs::Node* n);
}
