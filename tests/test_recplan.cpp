// Запись экрана: сетка кадров, сколько звука брать, размер картинки.
#include <cstdio>
#include "media/rec_plan.hpp"
using namespace yvak::media::rec;
using yvak::u64; using yvak::u32;
static int fails = 0;
#define OK(c) do { if (!(c)) { printf("ПРОВАЛ %d: %s\n", __LINE__, #c); ++fails; } } while (0)
int main() {
    // За 10 секунд при опросе раз в миллисекунду выходит ровно 30 кадров в секунду.
    Pacer p; int n = 0;
    for (u64 ms = 0; ms < 10000; ++ms) n += p.due(ms);
    OK(n == 300);
    // Опоздание не вызывает пачку кадров вдогонку.
    Pacer q; q.due(0); OK(q.due(500)); OK(!q.due(501)); OK(q.due(534));
    // Звук ровно успевает: пишем всё, что накопилось, тишины нет.
    u64 done = 0, silence = 0;
    for (u64 ms = 0; ms < 5000; ms += 7) { AudioStep s = audioStep(ms, done, (u32)(ms * 48 - done), false); done += s.take; silence += s.silence; OK(s.take <= ms * 48); }
    OK(silence == 0); OK(done >= 4800 * 48u && done <= 5000 * 48u);
    // Карта молчит: дорожка всё равно идёт вровень с картинкой.
    done = 0;
    for (u64 ms = 0; ms < 5000; ms += 7) { AudioStep s = audioStep(ms, done, 0, false); OK(!s.take); done += s.silence; }
    OK(done > 4500 * 48u && done < 5000 * 48u);
    AudioStep e = audioStep(5000, done, 0, true); OK(done + e.silence == 5000 * 48u);
    // Мелкая нехватка тишиной не затыкается.
    OK(audioStep(1000, 40000, 100, false).silence == 0);
    FrameSize f = frameSize(1920, 1080); OK(f.step == 1 && f.w == 1920 && f.h == 1080);
    f = frameSize(3840, 2160); OK(f.step == 2 && f.w == 1920 && f.h == 1080);
    f = frameSize(1367, 769); OK(f.w == 1366 && f.h == 768);
    f = frameSize(5120, 1440); OK(f.w == 2560 && f.h == 720);
    OK(bitrate(64, 64, 30) == 800000); OK(bitrate(2560, 1440, 60) == 16000000);
    LiveRate r; const int start = r.bits();
    OK(!r.sent(1000, 0)); OK(r.sent(1100, 900) && r.bits() < start);
    for (int i = 0; i < 30; ++i) r.sent(1200 + (u64)i, 500);
    OK(r.bits() == LiveRate::MIN); OK(!r.sent(3000, 0));
    for (u64 t = 3000; t < 90000; t += 33) r.sent(t, 0);
    OK(r.bits() == LiveRate::MAX);
    if (fails) return 1;
    printf("recplan: ok\n");
}
