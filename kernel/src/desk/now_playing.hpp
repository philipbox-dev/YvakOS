// ЫвакОС - что сейчас играет: название, исполнитель и обложка для виджетов. Файл читает
// отдельный поток, стол диска не ждёт. Функции зовут только с потока стола.
#pragma once
#include "../fs/ramfs.hpp"
#include "../ui/gfx.hpp"

namespace yvak::desk {
struct NowPlaying {
    char title[112] = "", artist[80] = "";       // пустое название - ничего не играет
    ui::Surface art;                             // px == nullptr - обложки нет
};
const NowPlaying& nowPlaying();
int nowPlayingGen();                             // меняется, когда подгрузились название или обложка
// Обложка трека из тегов или из папки. Читает диск (app_audias.cpp).
bool trackCover(yvak::fs::Node* track, ui::Surface& out, int size);
}
