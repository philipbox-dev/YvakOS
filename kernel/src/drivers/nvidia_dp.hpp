// ЫвакОС - DisplayPort на картах с GSP. HDMI зажигается сразу, а DP надо сначала обучить:
// договориться с монитором о числе линий и скорости. Само обучение (шаблоны, уровни,
// проверка по AUX) делает GSP по одной команде DP_CTRL, как у nouveau для r535/r570;
// наше - прочитать возможности монитора, выбрать линии и скорость под режим, настроить
// поток (водяной знак, символы гашения) и выставить SOR с протоколом DP.
#pragma once
#include "nvidia.hpp"
#include "nvidia_disp_hw.hpp"

namespace yvak::nvidia {
struct DpLink {
    yvak::u32 lanes = 0, bw = 0;          // bw - код скорости: 0x06 1,62, 0x0a 2,7, 0x14 5,4, 0x1e 8,1 Гбит/с
    bool enhancedFraming = false;
};

// EDID монитора на DP: через I2C поверх AUX (команда GSP GET_EDID по DP ничего не даёт).
void dpReadEdid(const Info& card, GspOutput& o, FwsecLog log);
// Будит монитор (спящий DP отвечает на AUX не с первого раза, потом D0 в DPCD 0x600) и
// возвращает предел точек в секунду по его линиям и скорости. 0 - DPCD так и не ответил.
yvak::u32 dpWake(const Info& card, yvak::u32 displayId, FwsecLog log);
// Обучить линию под режим timing. До назначения головки, после назначения SOR.
const char* dpTrain(const Info& card, yvak::u32 displayId, const DisplayTiming& timing, DpLink& link, FwsecLog log);
// Поток SST: какой головке и SOR, водяной знак и символы гашения под обученную линию.
const char* dpConfigStream(const Info& card, yvak::u32 head, yvak::u32 sor, yvak::u32 protocol,
                           const DisplayTiming& timing, const DpLink& link, FwsecLog log);
// Усыпить мониторы DP (D3) и разбудить их, при надобности переобучив линию. Число мониторов.
int dpSleep(const Info& card, const yvak::u32* ids, int n, FwsecLog log);
int dpWakeSlept(const Info& card, FwsecLog log);
// Яркость монитора DP по DDC/CI, 0..100. false - монитор не ответил.
bool dpDdcBrightness(const Info& card, yvak::u32 displayId, int percent, FwsecLog log);
}
