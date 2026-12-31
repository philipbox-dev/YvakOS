// ЫвакОС - Bluetooth: интернет телефона (см. pan.hpp). Сеть живёт в своём потоке, встречаются в очередях.
#include "pan.hpp"
#include "pipe.hpp"
#include "wire.hpp"
#include "../net.hpp"

namespace yvak::net::bt::pan {
namespace {
constexpr int FRAME = 1514, RESERVE = 12;    // мест в очереди радио оставляем музыке и клавишам
struct Net { Netif nif; Pipe<32 * 1024> in, out; int link = -1; volatile bool up = false; } g;

bool send(Netif*, const u8* f, int n) { return g.up && n <= FRAME && g.out.push(0, f, n); }
int poll(Netif*, u8* f, int cap) { u8 k; return g.up ? g.in.pop(k, f, cap) : 0; }

void raise(const Host& h, int link) {
    g.in.clear(); g.out.clear();
    g.nif = Netif();
    copyText(g.nif.name, "bt0", sizeof(g.nif.name));
    Text t; t.s("Интернет телефона: ").s(h.link(link).name);
    copyText(g.nif.desc, t.b, sizeof(g.nif.desc));
    for (int i = 0; i < 6; ++i) g.nif.mac[i] = h.address()[5 - i];
    g.nif.kind = NIF_BT; g.nif.link = true; g.nif.send = send; g.nif.poll = poll;
    g.link = link; g.up = true;
    if (addIf(&g.nif) < 0) { g.up = false; g.link = -1; }
}
}

void down() { if (!g.up) return; g.up = false; g.nif.link = false; g.link = -1; removeIf(&g.nif); }
bool up() { return g.up; }
void frame(const u8* f, int n) { if (g.up) g.in.push(0, f, n); }

void tick(Host& h, Profiles& p) {
    if (g.up) { Bnep* b = p.net(g.link); if (!b || b->state() != Bnep::State::UP) down(); }
    for (int i = 0; !g.up && i < MAX_LINKS; ++i) if (Bnep* b = p.net(i); b && b->state() == Bnep::State::UP) raise(h, i);
    if (!g.up) return;
    static u8 f[FRAME];
    Bnep* b = p.net(g.link);
    while (g.out.used && h.room() > RESERVE) { u8 k; const int n = g.out.pop(k, f, FRAME); if (n) b->send(f, n); }
}
}
