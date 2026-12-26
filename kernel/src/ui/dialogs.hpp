// ЫвакОС - стандартные диалоги: сообщение с кнопками и ввод строки.
#pragma once
#include "widgets.hpp"

namespace yvak::ui {
enum DlgIcon { DLG_INFO, DLG_WARN, DLG_ERROR, DLG_QUESTION };

void messageBox(Window* owner, const char* title, const char* text, const char* buttons,
                int icon, Fn<void(int)> onResult);

void inputBox(Window* owner, const char* title, const char* prompt, const char* initial,
              Fn<void(const char*)> onOk, const char* okText = "ОК");
}
