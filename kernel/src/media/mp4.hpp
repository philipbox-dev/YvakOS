// ЫвакОС - видео MP4 (H.264): разбор контейнера minimp4, декодер openh264.

#pragma once
#include "player.hpp"
#include "resample.hpp"

namespace yvak::media::mp4 {
bool isName(const char* name);
Player* open(Source* src);
}
