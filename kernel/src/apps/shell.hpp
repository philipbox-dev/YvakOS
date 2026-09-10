// ЫвакОС - командный интерпретатор терминала (работает поверх RAMFS и консоли).
#pragma once
#include "../types.h"

namespace yvak::shell {

void init();             // подготовить шелл, напечатать баннер и приглашение
void onChar(yvak::u32 cp); // обработать введённый символ (эхо, правка строки, Enter)
void render();           // перерисовать содержимое в консоль (при активации окна)
void feed(const char* s, yvak::u64 n); // вывод от пользовательской программы
void scriptFinished();   // YScript-программа завершилась - вернуть приглашение

// Есть ли уже заведённый пользователь (/etc/passwd). false - нужен мастер
// первого запуска.
bool hasUser();

// Завести профиль из мастера первого запуска: создать /home/<логин>, записать
// /etc/passwd, перейти в домашний каталог и сохранить ФС.
void createProfile(const char* fullname, const char* login, const char* avatar);

// Данные текущего пользователя - для меню "Пуск".
const char* userName();     // отображаемое имя
const char* userLogin();
const char* userAvatar();   // ASCII-рожица либо имя файла из папки "Аватары"
const char* userHome();

} // namespace yvak::shell
