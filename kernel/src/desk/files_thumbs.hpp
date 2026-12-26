// ЫвакОС - миниатюры в Файлах: картинки, кадр видео, обложка музыки. Считаются лениво, по одной-две за такт таймера,
// и держатся в кэше ограниченного объёма, чтобы прокрутка не дёргалась и память не кончалась.
#pragma once
#include "desk.hpp"

namespace yvak::desk {
// Готовая миниатюра или nullptr; во втором случае картинка встаёт в очередь.
const Surface* fileThumb(fs::Node* f, int side, int scale);
// Посчитать часть очереди. true, если что-то посчиталось и окно стоит перерисовать.
bool thumbPump(int budgetMs);
bool thumbPending();
void thumbForget(fs::Node* f);
// Есть ли у файла миниатюра в принципе (картинка, видео, музыка).
bool thumbable(fs::Node* f);
bool isVideoFile(fs::Node* f);
}
