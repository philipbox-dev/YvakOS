// ЫвакОС - Web Audio для страниц браузера: граф узлов (усиление, панорама, фильтр,
// генератор, звук из буфера, поток), параметры с расписанием изменений. Считает блоками
// по 128 кадров во float. От ядра не зависит: проверяет test_webaudio на хосте, а звук
// в микшер и связь со страницей - в js/audio_js.cpp.
#pragma once
#include "../types.h"

namespace yvak::webaudio {
constexpr int BLOCK = 128;
constexpr int MAX_NODES = 512;
constexpr int MAX_INPUTS = 24;
constexpr int MAX_EVENTS = 32;

enum Kind { N_NONE, N_DEST, N_GAIN, N_PAN, N_BIQUAD, N_OSC, N_SOURCE, N_STREAM, N_CONVOLVER };
enum ParamOp { P_SET_BASE, P_SET_AT, P_LINEAR, P_EXP, P_TARGET, P_CANCEL };
enum Setting { S_TYPE, S_LOOP, S_LOOP_START, S_LOOP_END, S_BUFFER, S_STREAM };
// Номера параметров у узлов: GAIN - 0 gain; PAN - 0 pan; BIQUAD - 0 frequency, 1 Q,
// 2 gain, 3 detune; OSC - 0 frequency, 1 detune; SOURCE и STREAM - 0 playbackRate, 1 detune.
enum Biquad { BQ_LOWPASS, BQ_HIGHPASS, BQ_BANDPASS, BQ_LOWSHELF, BQ_HIGHSHELF, BQ_PEAKING, BQ_NOTCH, BQ_ALLPASS };
enum Wave { W_SINE, W_SQUARE, W_SAWTOOTH, W_TRIANGLE };

// Готовый звук: отсчёты i16 вперемешку по каналам, своя частота.
struct Pcm {
    u32 rate = 0;
    int channels = 0;
    u32 frames = 0;
    i16* data = nullptr;
};

// Длинный звук, который разжимается по ходу игры (<audio>): декодер за этим окном.
class Feed {
public:
    virtual ~Feed() {}
    virtual u32 rate() const = 0;
    virtual int channels() const = 0;     // 1 или 2; read всегда отдаёт стерео
    virtual int read(i16* stereo, int frames) = 0;   // 0 - конец
    virtual bool rewind(u64 frame) = 0;
};

struct Graph;
Graph* create(u32 rate);
void destroy(Graph* g);
u32 rate(const Graph* g);
double now(const Graph* g);                 // время следующего блока, секунды

int  node(Graph* g, int kind);              // id или -1
void connect(Graph* g, int from, int to);
void disconnect(Graph* g, int from, int to);   // to < 0 - от всех
void release(Graph* g, int id);             // узел больше не нужен странице
void param(Graph* g, int id, int idx, int op, double v, double t, double tc);
double paramValue(Graph* g, int id, int idx);
void set(Graph* g, int id, int key, double v);
void setPcm(Graph* g, int id, const Pcm* pcm);
void setFeed(Graph* g, int id, Feed* feed);
// Буфер или поток освобождается: узлы, которые на них смотрят, замолкают и кончаются.
void forgetPcm(Graph* g, const Pcm* pcm);
void forgetFeed(Graph* g, const Feed* feed);
void start(Graph* g, int id, double when, double offset, double duration);
void stop(Graph* g, int id, double when);
double position(Graph* g, int id);          // где играет SOURCE/STREAM, секунды звука

// Следующие frames кадров (кратно BLOCK) стерео в out (L, R вперемешку).
void render(Graph* g, float* out, int frames);
// Закончившиеся источники с прошлого раза (для onended).
int takeEnded(Graph* g, int* ids, int max);
}
