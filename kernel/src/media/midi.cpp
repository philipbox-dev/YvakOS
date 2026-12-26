// ЫвакОС - MIDI как обычный звуковой формат: Audias и плеер видят его декодером.
#include "media.hpp"
#include "midi.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"

namespace yvak::media {
namespace {
constexpr u64 MAX_FILE = 4u << 20;

class MidiDecoder : public Decoder {
public:
    Source* src;
    midi::Player* pl = nullptr;
    explicit MidiDecoder(Source* s) : src(s) {}
    ~MidiDecoder() override { delete pl; }   // источник закрывает вызывающий, как у WAV

    bool init() {
        u64 sz = src->size();
        if (sz < 14 || sz > MAX_FILE) return false;
        u8* buf = new u8[sz];
        if (!buf) return false;
        bool ok = src->readAt(0, buf, sz) == (i64)sz;
        pl = ok ? new midi::Player() : nullptr;
        ok = pl && pl->open(buf, (u32)sz);
        delete[] buf;
        if (!ok) return false;
        rate = midi::RATE;
        channels = 2;
        totalFrames = pl->total();
        kbps = 0;
        format = "MIDI";
        return true;
    }

    int decode(i16* out, int max) override { return max > 0 ? (int)pl->render(out, (u32)max) : 0; }
    bool seek(u64 frame) override { pl->seek(frame < totalFrames ? frame : totalFrames); return true; }
};
}

Decoder* openMidi(Source* s) {
    MidiDecoder* d = new MidiDecoder(s);
    if (d && d->init()) return d;
    delete d;
    return nullptr;
}
}
