// ЫвакОС - Web Audio: граф узлов и расписание параметров (см. webaudio.hpp).
// Правила взяты из спецификации W3C Web Audio API, но без того, что страницам почти не
// нужно: свёртка (ConvolverNode) пока молчит, параметры не принимают вход от узлов.
#include "webaudio.hpp"

#ifdef YVAK_HOST_TEST
#include <math.h>
#include <string.h>
#include <new>
#else
#include "../lib/string.h"
#include "../lib/new.hpp"
extern "C" {
double sin(double), cos(double), exp(double), pow(double, double), sqrt(double);
}
#endif

namespace yvak::webaudio {
namespace {
constexpr double PI = 3.14159265358979323846;
constexpr int MAX_DEPTH = 64;
constexpr int ENDED_CAP = 128;
constexpr int STREAM_CHUNK = 1024;

struct Ev { u8 type; double t, v, tc, t0; };

struct Param {
    double base = 0;
    Ev ev[MAX_EVENTS];
    int n = 0;
};

enum State : u8 { ST_IDLE, ST_SCHEDULED, ST_PLAYING, ST_ENDED };

struct Node {
    u8 kind = N_NONE;
    bool released = false;
    int in[MAX_INPUTS];
    int nin = 0;
    Param p[4];
    int type = 0;
    // фильтр
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    double x1[2] = {}, x2[2] = {}, y1[2] = {}, y2[2] = {};
    // генератор
    double phase = 0;
    // источники
    const Pcm* pcm = nullptr;
    Feed* feed = nullptr;
    bool loop = false;
    double loopStart = 0, loopEnd = 0;
    State state = ST_IDLE;
    double startT = 0, stopT = 1e300, duration = -1, played = 0, pos = 0;
    // поток: два соседних кадра для сглаживания и кусок разжатого звука
    i16* sbuf = nullptr;
    int sLen = 0, sPos = 0;
    float prevL = 0, prevR = 0, nextL = 0, nextR = 0;
    double frac = 1;
    u64 consumed = 0;
    bool feedEnd = false;
    // выход последнего посчитанного блока
    float out[2][BLOCK];
    int och = 1;
    u64 block = ~0ull;
    bool busy = false;
};
}

struct Graph {
    u32 rate = 48000;
    u64 frame = 0;
    u64 blockNo = 0;
    int dest = -1;
    Node nodes[MAX_NODES];
    int ended[ENDED_CAP];
    int nEnded = 0;
};

namespace {
double dmax(double a, double b) { return a > b ? a : b; }
double dmin(double a, double b) { return a < b ? a : b; }
double dabs(double a) { return a < 0 ? -a : a; }

Node* at(Graph* g, int id) {
    if (!g || id < 0 || id >= MAX_NODES || g->nodes[id].kind == N_NONE) return nullptr;
    return &g->nodes[id];
}

// ---- расписание параметра ----
double valueAt(const Param& p, double t) {
    double v = p.base, tPrev = -1;
    for (int i = 0; i < p.n; ++i) {
        const Ev& e = p.ev[i];
        if (e.type == P_LINEAR || e.type == P_EXP) {
            double t0 = tPrev >= 0 ? tPrev : e.t0;
            if (t < e.t) {
                if (t <= t0 || e.t <= t0) return v;
                double f = (t - t0) / (e.t - t0);
                if (e.type == P_LINEAR) return v + (e.v - v) * f;
                // У показательного спуска ноль и смена знака недопустимы: держим значение.
                if (v == 0 || e.v == 0 || (v > 0) != (e.v > 0)) return v;
                return v * pow(e.v / v, f);
            }
            v = e.v; tPrev = e.t;
            continue;
        }
        if (t < e.t) return v;
        if (e.type == P_SET_AT) { v = e.v; tPrev = e.t; continue; }
        // P_TARGET: действует до следующего события (если следом спуск - он начнётся отсюда).
        double tc = e.tc > 1e-6 ? e.tc : 1e-6;
        double tEnd = i + 1 < p.n ? (p.ev[i + 1].type == P_LINEAR || p.ev[i + 1].type == P_EXP ? e.t : p.ev[i + 1].t) : 1e300;
        if (t < tEnd) return e.v + (v - e.v) * exp(-(t - e.t) / tc);
        v = e.v + (v - e.v) * exp(-(tEnd - e.t) / tc);
        tPrev = tEnd;
    }
    return v;
}

// Прошедшие события запекаются в base, чтобы список не рос и считать было быстро.
void prune(Param& p, double now) {
    int j = -1;
    for (int i = 0; i < p.n; ++i) if (p.ev[i].t <= now) j = i;
    if (j < 0) return;
    double v = valueAt(p, now);
    const Ev last = p.ev[j];
    bool keepTarget = last.type == P_TARGET && (j + 1 >= p.n || (p.ev[j + 1].type != P_LINEAR && p.ev[j + 1].type != P_EXP));
    int k = 0;
    if (keepTarget) p.ev[k++] = Ev{ (u8)P_TARGET, now, last.v, last.tc, now };
    for (int i = j + 1; i < p.n; ++i) p.ev[k++] = p.ev[i];
    p.n = k;
    p.base = v;
    // Спуск, начатый раньше: теперь он идёт от сейчас и от текущего значения.
    if (!keepTarget && p.n && (p.ev[0].type == P_LINEAR || p.ev[0].type == P_EXP)) p.ev[0].t0 = now;
}

void insertEv(Param& p, const Ev& e, double now) {
    if (p.n >= MAX_EVENTS) prune(p, now);
    if (p.n >= MAX_EVENTS) { for (int i = 1; i < p.n; ++i) p.ev[i - 1] = p.ev[i]; --p.n; }
    int i = p.n;
    while (i > 0 && p.ev[i - 1].t > e.t) { p.ev[i] = p.ev[i - 1]; --i; }
    p.ev[i] = e;
    ++p.n;
}

// Параметр на каждый кадр блока (или одно значение, если расписания нет).
bool paramBlock(const Param& p, double t0, double dt, float* outv) {
    if (!p.n) return false;
    for (int i = 0; i < BLOCK; ++i) outv[i] = (float)valueAt(p, t0 + dt * i);
    return true;
}

void initNode(Node& n, int kind) {
    n.~Node();
    new (&n) Node();
    n.kind = (u8)kind;
    switch (kind) {
        case N_GAIN: n.p[0].base = 1; break;
        case N_BIQUAD: n.p[0].base = 350; n.p[1].base = 1; break;
        case N_OSC: n.p[0].base = 440; break;
        case N_SOURCE: case N_STREAM: n.p[0].base = 1; break;
        default: break;
    }
    n.och = kind == N_DEST || kind == N_PAN ? 2 : 1;
}

void freeNode(Graph* g, int id) {
    Node& n = g->nodes[id];
    delete[] n.sbuf;
    n.sbuf = nullptr;
    n.kind = N_NONE;
    for (Node& o : g->nodes) {
        if (o.kind == N_NONE) continue;
        int k = 0;
        for (int i = 0; i < o.nin; ++i) if (o.in[i] != id) o.in[k++] = o.in[i];
        o.nin = k;
    }
}

bool isSource(const Node& n) { return n.kind == N_OSC || n.kind == N_SOURCE || n.kind == N_STREAM; }

// Отпущенный страницей узел без входов, который сам ничего не играет, больше не нужен.
void sweep(Graph* g) {
    for (int id = 0; id < MAX_NODES; ++id) {
        Node& n = g->nodes[id];
        if (n.kind == N_NONE || n.kind == N_DEST || !n.released) continue;
        if (isSource(n) ? (n.state == ST_SCHEDULED || n.state == ST_PLAYING) : n.nin > 0) continue;
        freeNode(g, id);
    }
}

void markEnded(Graph* g, int id) {
    Node& n = g->nodes[id];
    n.state = ST_ENDED;
    if (n.released) return;
    if (g->nEnded < ENDED_CAP) g->ended[g->nEnded++] = id;
}

// ---- узлы ----
void process(Graph* g, int id, int depth);

// Сумма входов: моно, пока все входы моно (панораме это важно), иначе стерео.
int mixInputs(Graph* g, Node& n, float* L, float* R, int depth) {
    for (int i = 0; i < BLOCK; ++i) L[i] = R[i] = 0;
    int ch = 1;
    for (int k = 0; k < n.nin; ++k) {
        Node* s = at(g, n.in[k]);
        if (s && s->och == 2) ch = 2;
    }
    for (int k = 0; k < n.nin; ++k) {
        process(g, n.in[k], depth + 1);
        Node* s = at(g, n.in[k]);
        if (!s) continue;
        const float* sl = s->out[0];
        const float* sr = s->och == 2 ? s->out[1] : s->out[0];
        for (int i = 0; i < BLOCK; ++i) { L[i] += sl[i]; R[i] += sr[i]; }
    }
    return ch;
}

void designBiquad(Node& n, double fs, double f, double q, double gainDb, double detune) {
    double nyq = fs / 2;
    f = f * pow(2.0, detune / 1200.0);
    f = dmax(10.0, dmin(f, nyq * 0.999));
    double w0 = 2 * PI * f / fs, cw = cos(w0), sw = sin(w0);
    double A = pow(10.0, gainDb / 40.0);
    double b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
    switch (n.type) {
        case BQ_LOWPASS: case BQ_HIGHPASS: {
            double alpha = sw / (2 * pow(10.0, q / 20.0));   // у них Q в децибелах
            double s = n.type == BQ_LOWPASS ? 1 - cw : 1 + cw;
            b0 = s / 2; b1 = n.type == BQ_LOWPASS ? s : -s; b2 = s / 2;
            a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
            break;
        }
        case BQ_BANDPASS: case BQ_NOTCH: case BQ_ALLPASS: case BQ_PEAKING: {
            double alpha = sw / (2 * dmax(q, 1e-4));
            a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
            if (n.type == BQ_BANDPASS) { b0 = alpha; b1 = 0; b2 = -alpha; }
            else if (n.type == BQ_NOTCH) { b0 = 1; b1 = -2 * cw; b2 = 1; }
            else if (n.type == BQ_ALLPASS) { b0 = 1 - alpha; b1 = -2 * cw; b2 = 1 + alpha; }
            else { b0 = 1 + alpha * A; b1 = -2 * cw; b2 = 1 - alpha * A; a0 = 1 + alpha / A; a2 = 1 - alpha / A; }
            break;
        }
        case BQ_LOWSHELF: case BQ_HIGHSHELF: {
            double alpha = sw / 2 * sqrt(2.0), sa = 2 * sqrt(A) * alpha;
            if (n.type == BQ_LOWSHELF) {
                b0 = A * ((A + 1) - (A - 1) * cw + sa); b1 = 2 * A * ((A - 1) - (A + 1) * cw); b2 = A * ((A + 1) - (A - 1) * cw - sa);
                a0 = (A + 1) + (A - 1) * cw + sa; a1 = -2 * ((A - 1) + (A + 1) * cw); a2 = (A + 1) + (A - 1) * cw - sa;
            } else {
                b0 = A * ((A + 1) + (A - 1) * cw + sa); b1 = -2 * A * ((A - 1) + (A + 1) * cw); b2 = A * ((A + 1) + (A - 1) * cw - sa);
                a0 = (A + 1) - (A - 1) * cw + sa; a1 = 2 * ((A - 1) - (A + 1) * cw); a2 = (A + 1) - (A - 1) * cw - sa;
            }
            break;
        }
    }
    n.b0 = b0 / a0; n.b1 = b1 / a0; n.b2 = b2 / a0; n.a1 = a1 / a0; n.a2 = a2 / a0;
}

double sourceStep(Graph* g, u32 srcRate, double rateMul, double detune) {
    return (double)srcRate / g->rate * rateMul * pow(2.0, detune / 1200.0);
}

// Сэмпл из буфера с линейным сглаживанием между соседними кадрами.
void pcmAt(const Pcm* pc, double pos, float& l, float& r) {
    u32 i = (u32)pos;
    double f = pos - i;
    u32 j = i + 1 < pc->frames ? i + 1 : i;
    int ch = pc->channels;
    double a = pc->data[(u64)i * ch], b = pc->data[(u64)j * ch];
    l = (float)((a + (b - a) * f) / 32768.0);
    if (ch > 1) {
        double c = pc->data[(u64)i * ch + 1], d = pc->data[(u64)j * ch + 1];
        r = (float)((c + (d - c) * f) / 32768.0);
    } else r = l;
}

bool streamNext(Node& n) {
    if (n.sPos >= n.sLen) {
        if (n.feedEnd || !n.feed) return false;
        int got = n.feed->read(n.sbuf, STREAM_CHUNK);
        if (got <= 0 && n.loop && n.feed->rewind(0)) { n.consumed = 0; got = n.feed->read(n.sbuf, STREAM_CHUNK); }
        if (got <= 0) { n.feedEnd = true; return false; }
        n.sLen = got; n.sPos = 0;
    }
    n.prevL = n.nextL; n.prevR = n.nextR;
    n.nextL = n.sbuf[n.sPos * 2] / 32768.0f;
    n.nextR = n.sbuf[n.sPos * 2 + 1] / 32768.0f;
    ++n.sPos;
    ++n.consumed;
    return true;
}

void playSource(Graph* g, int id, Node& n, double t0, double dt) {
    float* L = n.out[0];
    float* R = n.out[1];
    for (int i = 0; i < BLOCK; ++i) L[i] = R[i] = 0;
    bool stereo = n.kind == N_SOURCE ? (n.pcm && n.pcm->channels > 1) : n.kind == N_STREAM ? (n.feed && n.feed->channels() > 1) : false;
    n.och = stereo ? 2 : 1;
    if (n.state != ST_SCHEDULED && n.state != ST_PLAYING) return;
    float rateV[BLOCK], detV[BLOCK];
    bool rv = paramBlock(n.p[0], t0, dt, rateV), dv = paramBlock(n.p[1], t0, dt, detV);
    double fs = g->rate;
    for (int i = 0; i < BLOCK; ++i) {
        double t = t0 + dt * i;
        if (n.state == ST_SCHEDULED) { if (t < n.startT) continue; n.state = ST_PLAYING; }
        if (t >= n.stopT) { markEnded(g, id); break; }
        double r = rv ? rateV[i] : n.p[0].base, d = dv ? detV[i] : n.p[1].base;
        if (n.kind == N_OSC) {
            double f = r * pow(2.0, d / 1200.0);
            double ph = n.phase, s;
            switch (n.type) {
                case W_SQUARE: s = ph < 0.5 ? 1 : -1; break;
                case W_SAWTOOTH: s = 2 * ph - 1; break;
                case W_TRIANGLE: s = ph < 0.5 ? 4 * ph - 1 : 3 - 4 * ph; break;
                default: s = sin(2 * PI * ph); break;
            }
            L[i] = (float)s;
            n.phase += f / fs;
            n.phase -= (double)(long long)n.phase;
            if (n.phase < 0) n.phase += 1;
            continue;
        }
        if (n.kind == N_SOURCE) {
            const Pcm* pc = n.pcm;
            if (!pc || !pc->frames) { markEnded(g, id); break; }
            double len = pc->frames;
            double ls = n.loopStart * pc->rate, le = n.loopEnd > 0 ? n.loopEnd * pc->rate : len;
            if (le > len) le = len;
            if (n.loop && le > ls && n.pos >= le) n.pos = ls + (n.pos - le) - (le - ls) * (double)(long long)((n.pos - le) / (le - ls));
            if (n.pos >= len || n.pos < 0) { markEnded(g, id); break; }
            if (n.duration >= 0 && n.played >= n.duration) { markEnded(g, id); break; }
            pcmAt(pc, n.pos, L[i], R[i]);
            double step = sourceStep(g, pc->rate, r, d);
            n.pos += step;
            n.played += step / pc->rate;
            continue;
        }
        // N_STREAM
        if (!n.feed) { markEnded(g, id); break; }
        double step = sourceStep(g, n.feed->rate(), r, d);
        bool alive = true;
        while (n.frac >= 1) { if (!streamNext(n)) { alive = false; break; } n.frac -= 1; }
        if (!alive) { markEnded(g, id); break; }
        L[i] = n.prevL + (n.nextL - n.prevL) * (float)n.frac;
        R[i] = n.prevR + (n.nextR - n.prevR) * (float)n.frac;
        n.frac += step;
    }
}

void process(Graph* g, int id, int depth) {
    Node* np = at(g, id);
    if (!np) return;
    Node& n = *np;
    if (n.block == g->blockNo) return;
    if (n.busy || depth > MAX_DEPTH) {
        // Петля в графе: в этом проходе узел молчит.
        for (int i = 0; i < BLOCK; ++i) n.out[0][i] = n.out[1][i] = 0;
        return;
    }
    n.busy = true;
    double dt = 1.0 / g->rate, t0 = g->frame * dt;
    float* L = n.out[0];
    float* R = n.out[1];
    switch (n.kind) {
        case N_OSC: case N_SOURCE: case N_STREAM:
            playSource(g, id, n, t0, dt);
            break;
        case N_DEST:
            mixInputs(g, n, L, R, depth);
            n.och = 2;
            break;
        case N_CONVOLVER:
            for (int i = 0; i < BLOCK; ++i) L[i] = R[i] = 0;
            for (int k = 0; k < n.nin; ++k) process(g, n.in[k], depth + 1);
            n.och = 1;
            break;
        case N_GAIN: {
            n.och = mixInputs(g, n, L, R, depth);
            float gv[BLOCK];
            if (paramBlock(n.p[0], t0, dt, gv)) for (int i = 0; i < BLOCK; ++i) { L[i] *= gv[i]; R[i] *= gv[i]; }
            else { float k = (float)n.p[0].base; for (int i = 0; i < BLOCK; ++i) { L[i] *= k; R[i] *= k; } }
            break;
        }
        case N_PAN: {
            int ch = mixInputs(g, n, L, R, depth);
            float pv[BLOCK];
            bool auto_ = paramBlock(n.p[0], t0, dt, pv);
            for (int i = 0; i < BLOCK; ++i) {
                double pan = dmax(-1.0, dmin(1.0, auto_ ? pv[i] : n.p[0].base));
                double il = L[i], ir = R[i];
                if (ch == 1) {
                    double x = (pan + 1) / 2;
                    L[i] = (float)(il * cos(x * PI / 2)); R[i] = (float)(il * sin(x * PI / 2));
                } else if (pan <= 0) {
                    double x = pan + 1;
                    L[i] = (float)(il + ir * cos(x * PI / 2)); R[i] = (float)(ir * sin(x * PI / 2));
                } else {
                    double x = pan;
                    L[i] = (float)(il * cos(x * PI / 2)); R[i] = (float)(ir + il * sin(x * PI / 2));
                }
            }
            n.och = 2;
            break;
        }
        case N_BIQUAD: {
            n.och = mixInputs(g, n, L, R, depth);
            designBiquad(n, g->rate, valueAt(n.p[0], t0), valueAt(n.p[1], t0), valueAt(n.p[2], t0), valueAt(n.p[3], t0));
            for (int c = 0; c < n.och; ++c) {
                float* x = c ? R : L;
                double x1 = n.x1[c], x2 = n.x2[c], y1 = n.y1[c], y2 = n.y2[c];
                for (int i = 0; i < BLOCK; ++i) {
                    double y = n.b0 * x[i] + n.b1 * x1 + n.b2 * x2 - n.a1 * y1 - n.a2 * y2;
                    if (dabs(y) < 1e-25) y = 0;   // денормалы на хвосте фильтра тормозят
                    x2 = x1; x1 = x[i]; y2 = y1; y1 = y;
                    x[i] = (float)y;
                }
                n.x1[c] = x1; n.x2[c] = x2; n.y1[c] = y1; n.y2[c] = y2;
            }
            if (n.och == 1) for (int i = 0; i < BLOCK; ++i) R[i] = L[i];
            break;
        }
        default:
            for (int i = 0; i < BLOCK; ++i) L[i] = R[i] = 0;
            break;
    }
    n.block = g->blockNo;
    n.busy = false;
}
}  // namespace

Graph* create(u32 rate) {
    Graph* g = new Graph();
    if (!g) return nullptr;
    g->rate = rate ? rate : 48000;
    g->dest = node(g, N_DEST);
    return g;
}

void destroy(Graph* g) {
    if (!g) return;
    for (Node& n : g->nodes) { delete[] n.sbuf; n.sbuf = nullptr; }
    delete g;
}

u32 rate(const Graph* g) { return g ? g->rate : 0; }
double now(const Graph* g) { return g ? (double)g->frame / g->rate : 0; }

int node(Graph* g, int kind) {
    if (!g || kind <= N_NONE || kind > N_CONVOLVER) return -1;
    if (kind == N_DEST && g->dest >= 0) return g->dest;
    for (int id = 0; id < MAX_NODES; ++id) {
        if (g->nodes[id].kind != N_NONE) continue;
        initNode(g->nodes[id], kind);
        return id;
    }
    return -1;
}

void connect(Graph* g, int from, int to) {
    Node* a = at(g, from);
    Node* b = at(g, to);
    if (!a || !b || from == to) return;
    for (int i = 0; i < b->nin; ++i) if (b->in[i] == from) return;
    if (b->nin < MAX_INPUTS) b->in[b->nin++] = from;
}

void disconnect(Graph* g, int from, int to) {
    if (!at(g, from)) return;
    for (int id = 0; id < MAX_NODES; ++id) {
        Node& o = g->nodes[id];
        if (o.kind == N_NONE || (to >= 0 && id != to)) continue;
        int k = 0;
        for (int i = 0; i < o.nin; ++i) if (o.in[i] != from) o.in[k++] = o.in[i];
        o.nin = k;
    }
}

void release(Graph* g, int id) {
    Node* n = at(g, id);
    if (n && n->kind != N_DEST) n->released = true;
}

void param(Graph* g, int id, int idx, int op, double v, double t, double tc) {
    Node* n = at(g, id);
    if (!n || idx < 0 || idx > 3) return;
    Param& p = n->p[idx];
    double nowT = now(g);
    switch (op) {
        case P_SET_BASE:
            if (!p.n) p.base = v;
            else insertEv(p, Ev{ (u8)P_SET_AT, nowT, v, 0, nowT }, nowT);
            break;
        case P_SET_AT: case P_LINEAR: case P_EXP: case P_TARGET:
            insertEv(p, Ev{ (u8)op, dmax(t, 0.0), v, tc, nowT }, nowT);
            break;
        case P_CANCEL: {
            int k = 0;
            for (int i = 0; i < p.n; ++i) if (p.ev[i].t < t) p.ev[k++] = p.ev[i];
            p.n = k;
            break;
        }
    }
}

double paramValue(Graph* g, int id, int idx) {
    Node* n = at(g, id);
    if (!n || idx < 0 || idx > 3) return 0;
    return valueAt(n->p[idx], now(g));
}

void set(Graph* g, int id, int key, double v) {
    Node* n = at(g, id);
    if (!n) return;
    switch (key) {
        case S_TYPE: n->type = (int)v; break;
        case S_LOOP: n->loop = v != 0; break;
        case S_LOOP_START: n->loopStart = dmax(0.0, v); break;
        case S_LOOP_END: n->loopEnd = dmax(0.0, v); break;
        default: break;
    }
}

void setPcm(Graph* g, int id, const Pcm* pcm) {
    Node* n = at(g, id);
    if (n && n->kind == N_SOURCE) n->pcm = pcm;
}

void setFeed(Graph* g, int id, Feed* feed) {
    Node* n = at(g, id);
    if (!n || n->kind != N_STREAM) return;
    n->feed = feed;
    if (!n->sbuf) n->sbuf = new i16[STREAM_CHUNK * 2];
}

void forgetPcm(Graph* g, const Pcm* pcm) {
    if (!g) return;
    for (Node& n : g->nodes) if (n.kind == N_SOURCE && n.pcm == pcm) n.pcm = nullptr;
}

void forgetFeed(Graph* g, const Feed* feed) {
    if (!g) return;
    for (Node& n : g->nodes) if (n.kind == N_STREAM && n.feed == feed) { n.feed = nullptr; n.feedEnd = true; }
}

void start(Graph* g, int id, double when, double offset, double duration) {
    Node* n = at(g, id);
    if (!n || !isSource(*n) || n->state != ST_IDLE) return;
    n->startT = dmax(when, 0.0);
    n->duration = duration;
    n->played = 0;
    if (n->kind == N_SOURCE && n->pcm) n->pos = dmax(0.0, offset) * n->pcm->rate;
    if (n->kind == N_STREAM && n->feed) {
        u64 f = (u64)(dmax(0.0, offset) * n->feed->rate());
        n->feed->rewind(f);
        n->consumed = f;
        n->sLen = n->sPos = 0;
        n->frac = 1;
        n->feedEnd = false;
        // Первые два кадра: дальше сглаживание идёт между ними.
        if (!n->sbuf) n->sbuf = new i16[STREAM_CHUNK * 2];
        streamNext(*n);
        streamNext(*n);
        n->frac = 0;
    }
    n->state = ST_SCHEDULED;
}

void stop(Graph* g, int id, double when) {
    Node* n = at(g, id);
    if (!n || !isSource(*n)) return;
    if (n->state == ST_IDLE) { n->state = ST_ENDED; return; }
    n->stopT = dmax(when, 0.0);
}

double position(Graph* g, int id) {
    Node* n = at(g, id);
    if (!n) return 0;
    if (n->kind == N_SOURCE && n->pcm && n->pcm->rate) return n->pos / n->pcm->rate;
    if (n->kind == N_STREAM && n->feed && n->feed->rate()) {
        double f = n->consumed > 2 ? (double)(n->consumed - 2) + n->frac : 0;
        return f / n->feed->rate();
    }
    return 0;
}

void render(Graph* g, float* out, int frames) {
    if (!g) return;
    for (int b = 0; b + BLOCK <= frames; b += BLOCK) {
        double t = now(g);
        for (Node& n : g->nodes) {
            if (n.kind == N_NONE) continue;
            for (Param& p : n.p) if (p.n) prune(p, t);
        }
        ++g->blockNo;
        process(g, g->dest, 0);
        Node& d = g->nodes[g->dest];
        for (int i = 0; i < BLOCK; ++i) {
            out[(b + i) * 2] = d.out[0][i];
            out[(b + i) * 2 + 1] = d.out[1][i];
        }
        // Источники, которых никто не слушает, тоже идут по времени: иначе звук, отключённый
        // от выхода, потом заиграл бы с того же места, а onended не пришёл бы никогда.
        for (int id = 0; id < MAX_NODES; ++id) {
            Node& n = g->nodes[id];
            if (isSource(n) && n.block != g->blockNo && (n.state == ST_SCHEDULED || n.state == ST_PLAYING))
                process(g, id, 0);
        }
        g->frame += BLOCK;
        sweep(g);
    }
}

int takeEnded(Graph* g, int* ids, int max) {
    if (!g) return 0;
    int n = g->nEnded < max ? g->nEnded : max;
    for (int i = 0; i < n; ++i) ids[i] = g->ended[i];
    for (int i = n; i < g->nEnded; ++i) g->ended[i - n] = g->ended[i];
    g->nEnded -= n;
    return n;
}
}
