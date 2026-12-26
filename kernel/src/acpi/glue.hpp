// ЫвакОС - мост к uACPI: поток фоновой работы и опрос SCI (см. glue.cpp).
#pragma once

namespace yvak::acpi::glue {
void start();     // поток, который выполняет методы GPE и Notify
void pollIrq();   // позвать обработчик SCI, как будто пришло прерывание
}
