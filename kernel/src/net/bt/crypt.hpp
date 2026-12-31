// ЫвакОС - Bluetooth: шифры сопряжения LE (Core 5.x, том 3, часть H, 2.2).
// Все величины как в эфире, младшим байтом вперёд.
#pragma once
#include "../../types.h"

namespace yvak::net::bt {
void aes(const u8 key[16], const u8 in[16], u8 out[16]);
// Старое сопряжение: подтверждение, временный ключ.
void c1(const u8 tk[16], const u8 r[16], const u8 preq[7], const u8 pres[7], u8 iat, const u8 ia[6], u8 rat, const u8 ra[6], u8 out[16]);
void s1(const u8 tk[16], const u8 srand[16], const u8 mrand[16], u8 out[16]);
// Сопряжение на P-256 (LE Secure Connections). Координаты по 32 байта.
bool p256Pair(u8 secret[32], u8 x[32], u8 y[32]);                                    // secret заполнен случайным
bool p256Shared(const u8 secret[32], const u8 x[32], const u8 y[32], u8 out[32]);    // false - точка не на кривой
void f4(const u8 u[32], const u8 v[32], const u8 x[16], u8 z, u8 out[16]);
void f5(const u8 w[32], const u8 n1[16], const u8 n2[16], u8 at1, const u8 a1[6], u8 at2, const u8 a2[6], u8 mac[16], u8 ltk[16]);
void f6(const u8 w[16], const u8 n1[16], const u8 n2[16], const u8 r[16], const u8 io[3], u8 at1, const u8 a1[6], u8 at2, const u8 a2[6], u8 out[16]);
u32  g2(const u8 u[32], const u8 v[32], const u8 x[16], const u8 y[16]);              // шесть цифр
// Меняющийся адрес (RPA) принадлежит хозяину этого ключа.
bool resolves(const u8 irk[16], const u8 addr[6]);
}
