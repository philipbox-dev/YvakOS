// ЫвакОС - сцены заставок: у каждого режима своя (движок в cpu/bootanim.hpp).
#pragma once
#include "core.hpp"
#include "../profile.hpp"

namespace yvak::ui::bootscene {
// Нарисовать фон и спрайты под экран и отдать сцену движку. keep - продолжить с того же
// места: сменился только буфер кадра. false - не хватило памяти, заставки не будет.
bool build(profile::Id id, Surface screen, bool keep);
void stage(const char* text, int percent);
void release();
}
