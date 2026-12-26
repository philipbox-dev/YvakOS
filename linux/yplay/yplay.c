/* ЫвакОС - yplay: видео любых форматов через FFmpeg из корня Debian.
 *
 * Встроенный проигрыватель ЫвакОС знает H.264 и MPEG-1, а всё остальное (VP9, AV1, HEVC,
 * WebM, MKV, AVI) умеет FFmpeg, который и так лежит в корне вместе с gstreamer1.0-libav.
 * Кадры идут в окно через /dev/yvak/window, звук - в микшер через /dev/yvak/audio.
 *
 *     yplay файл
 *
 * Часы - по звуку: сколько отсчётов записали минус сколько ещё не сыграно. Без звуковой
 * дорожки - по монотонным часам. Пробел или щелчок - пауза, стрелки - 10 с назад и вперёд,
 * Home - в начало, Esc - выход.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

#include "yvakaudio.h"
#include "yvakwin.h"

#define RATE 48000
#define AUDIO_BUFFER_MS 300
#define AUDIO_LOW_MS 150          /* меньше - читаем пакеты дальше, даже если кадр ждёт */
#define MAX_VQ 96                 /* пакетов видео в очереди */
#define SEEK_SEC 10
#define MAX_W 1280                /* окно при открытии, в точках */
#define MAX_H 720
#define K_SPACE 0x20
#define K_LEFT 0xff51
#define K_RIGHT 0xff53
#define K_HOME 0xff50
#define K_ESC 0xff1b

struct player {
    AVFormatContext* fmt;
    AVCodecContext* vdec;
    AVCodecContext* adec;
    int vs, as;                   /* номера дорожек, -1 - нет */
    struct SwsContext* sws;
    int swsKey[5];                /* под какой кадр и вывод настроен sws */
    int clearedKey[4];            /* поля вокруг картинки уже чёрные для этой раскладки */
    SwrContext* swr;
    AVPacket* vq[MAX_VQ];
    int vqn;
    AVFrame* frame;               /* кадр видео, ждущий своего времени */
    int pending;
    double pendingPts;
    int win, aud;
    int scale;
    int ww, wh;                   /* окно в пикселях */
    uint8_t* out;                 /* кадр окна, BGRA */
    int outW, outH;
    int64_t written;              /* кадров звука записано с последнего начала отсчёта */
    double audioBase;             /* время первого из них */
    double wallBase;              /* без звука: когда было время 0 */
    int paused, eof, quit;
    double pausedAt;
    double skipBefore;            /* после перемотки: что раньше этого, не показываем */
    double duration;
    int lastSec;
    const char* name;
};

static double now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static int queued_audio(struct player* p) {
    struct ya_state st;
    if (p->aud < 0 || read(p->aud, &st, sizeof(st)) != (ssize_t)sizeof(st)) return 0;
    return (int)st.queued;
}

static double clock_now(struct player* p) {
    if (p->paused) return p->pausedAt;
    if (p->aud >= 0 && p->as >= 0) return p->audioBase + (double)(p->written - queued_audio(p)) / RATE;
    return now() - p->wallBase;
}

static void send_title(struct player* p, double t) {
    int sec = (int)t;
    if (sec == p->lastSec) return;
    p->lastSec = sec;
    char title[200];
    int d = (int)p->duration;
    snprintf(title, sizeof(title), "%s  %02d:%02d / %02d:%02d%s", p->name, sec / 60, sec % 60, d / 60, d % 60,
             p->paused ? "  (пауза)" : "");
    struct yw_title hdr = { YW_TITLE, (uint32_t)strlen(title) };
    struct iovec io[2] = { { &hdr, sizeof(hdr) }, { title, hdr.len } };
    writev(p->win, io, 2);
}

/* Кадр вписывается в окно с полями, окно держит свой размер. */
static void av_buffer_default_free_noop(void* opaque, uint8_t* data) { (void)opaque; (void)data; }

static void present(struct player* p, AVFrame* f) {
    if (p->ww < 2 || p->wh < 2) return;
    if (!p->out || p->outW != p->ww || p->outH != p->wh) {
        free(p->out);
        p->out = malloc((size_t)p->ww * p->wh * 4);
        if (!p->out) return;
        p->outW = p->ww; p->outH = p->wh;
    }
    int dw = p->ww, dh = (int)((int64_t)f->height * p->ww / f->width);
    if (dh > p->wh) { dh = p->wh; dw = (int)((int64_t)f->width * p->wh / f->height); }
    dw &= ~1; dh &= ~1;
    if (dw < 2 || dh < 2) return;
    int x = (p->ww - dw) / 2, y = (p->wh - dh) / 2;
    /* Поля чистим, только когда поменялась раскладка: картинку и так перерисовываем
     * целиком, а очистка всех 33 МБ кадра 4K каждый раз стоила заметного времени. */
    int ck[4] = { p->ww, p->wh, dw, dh };
    if (memcmp(ck, p->clearedKey, sizeof(ck))) {
        memset(p->out, 0, (size_t)p->ww * p->wh * 4);
        memcpy(p->clearedKey, ck, sizeof(ck));
    }
    /* Перевод YUV -> BGRA в 4K в один поток занимал 15-20 мс, и ролик 4K 60 кадр/с шёл
     * с 42. sws с потоками режет кадр на полосы по всем ядрам. */
    int key[5] = { f->width, f->height, f->format, dw, dh };
    if (!p->sws || memcmp(key, p->swsKey, sizeof(key))) {
        sws_freeContext(p->sws);
        p->sws = sws_alloc_context();
        if (!p->sws) return;
        av_opt_set_int(p->sws, "srcw", f->width, 0);
        av_opt_set_int(p->sws, "srch", f->height, 0);
        av_opt_set_int(p->sws, "src_format", f->format, 0);
        av_opt_set_int(p->sws, "dstw", dw, 0);
        av_opt_set_int(p->sws, "dsth", dh, 0);
        av_opt_set_int(p->sws, "dst_format", AV_PIX_FMT_BGRA, 0);
        av_opt_set_int(p->sws, "sws_flags", SWS_BILINEAR, 0);
        av_opt_set_int(p->sws, "threads", 0, 0);
        if (sws_init_context(p->sws, NULL, NULL) < 0) { sws_freeContext(p->sws); p->sws = NULL; return; }
        memcpy(p->swsKey, key, sizeof(key));
    }
    AVFrame* dst = av_frame_alloc();
    if (!dst) return;
    dst->format = AV_PIX_FMT_BGRA;
    dst->width = dw; dst->height = dh;
    dst->data[0] = p->out + ((size_t)y * p->ww + x) * 4;
    dst->linesize[0] = p->ww * 4;
    /* Буфер чужой (наш кадр окна): без buf[0] sws завёл бы свой и писал туда. */
    dst->buf[0] = av_buffer_create(dst->data[0], (size_t)p->ww * 4 * dh, av_buffer_default_free_noop, NULL, 0);
    if (dst->buf[0]) sws_scale_frame(p->sws, dst, f);
    av_frame_free(&dst);
    struct yw_frame hdr = { YW_FRAME, (uint32_t)p->ww, (uint32_t)p->wh, (uint32_t)p->ww * 4 };
    struct iovec io[2] = { { &hdr, sizeof(hdr) }, { p->out, (size_t)p->ww * p->wh * 4 } };
    writev(p->win, io, 2);
}

static double frame_time(AVStream* s, AVFrame* f) {
    int64_t ts = f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp : f->pts;
    if (ts == AV_NOPTS_VALUE) return 0;
    double start = s->start_time != AV_NOPTS_VALUE ? s->start_time * av_q2d(s->time_base) : 0;
    return ts * av_q2d(s->time_base) - start;
}

static void play_audio(struct player* p, AVFrame* f) {
    double t = frame_time(p->fmt->streams[p->as], f);
    if (t + (double)f->nb_samples / f->sample_rate < p->skipBefore) return;
    if (p->written == 0 && queued_audio(p) == 0) p->audioBase = t;
    int max = (int)av_rescale_rnd(f->nb_samples, RATE, f->sample_rate, AV_ROUND_UP) + 256;
    int16_t* buf = malloc((size_t)max * 4);
    if (!buf) return;
    uint8_t* o[1] = { (uint8_t*)buf };
    int n = swr_convert(p->swr, o, max, (const uint8_t**)f->extended_data, f->nb_samples);
    for (size_t done = 0, len = n > 0 ? (size_t)n * 4 : 0; done < len;) {
        ssize_t r = write(p->aud, (char*)buf + done, len - done);
        if (r < 0) { if (errno == EINTR) continue; break; }
        done += (size_t)r;
    }
    if (n > 0) p->written += n;
    free(buf);
}

static void decode_audio(struct player* p, AVPacket* pkt) {
    if (avcodec_send_packet(p->adec, pkt) < 0) return;
    AVFrame* f = av_frame_alloc();
    while (avcodec_receive_frame(p->adec, f) == 0) { play_audio(p, f); av_frame_unref(f); }
    av_frame_free(&f);
}

/* Следующий кадр видео: из декодера, а если пусто - скормить ему пакет из очереди. */
static void next_video(struct player* p) {
    while (!p->pending) {
        int r = avcodec_receive_frame(p->vdec, p->frame);
        if (r == 0) {
            double t = frame_time(p->fmt->streams[p->vs], p->frame);
            if (t + 0.001 < p->skipBefore) { av_frame_unref(p->frame); continue; }
            p->pending = 1;
            p->pendingPts = t;
            return;
        }
        if (r != AVERROR(EAGAIN)) return;
        if (!p->vqn) {
            if (p->eof) avcodec_send_packet(p->vdec, NULL);
            return;
        }
        AVPacket* pkt = p->vq[0];
        memmove(p->vq, p->vq + 1, sizeof(p->vq[0]) * (size_t)--p->vqn);
        avcodec_send_packet(p->vdec, pkt);
        av_packet_free(&pkt);
    }
}

static void read_packet(struct player* p) {
    AVPacket* pkt = av_packet_alloc();
    int r = av_read_frame(p->fmt, pkt);
    if (r < 0) { p->eof = 1; av_packet_free(&pkt); return; }
    if (pkt->stream_index == p->as) { decode_audio(p, pkt); av_packet_free(&pkt); }
    else if (pkt->stream_index == p->vs && p->vqn < MAX_VQ) p->vq[p->vqn++] = pkt;
    else av_packet_free(&pkt);
}

static void seek_to(struct player* p, double t) {
    if (t < 0) t = 0;
    if (p->duration > 0 && t > p->duration - 1) t = p->duration > 1 ? p->duration - 1 : 0;
    av_seek_frame(p->fmt, -1, (int64_t)(t * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD);
    if (p->vdec) avcodec_flush_buffers(p->vdec);
    if (p->adec) avcodec_flush_buffers(p->adec);
    for (int i = 0; i < p->vqn; ++i) av_packet_free(&p->vq[i]);
    p->vqn = 0;
    if (p->pending) av_frame_unref(p->frame);
    p->pending = 0;
    p->eof = 0;
    p->skipBefore = t;
    /* Сыгранное в микшере не забрать: часы ведём от того, что уже в очереди. */
    p->written = queued_audio(p);
    p->audioBase = t;
    p->wallBase = now() - t;
    if (p->paused) p->pausedAt = t;
    p->lastSec = -1;
}

static void toggle_pause(struct player* p) {
    if (p->paused) {
        p->paused = 0;
        p->written = queued_audio(p);
        p->audioBase = p->pausedAt;
        p->wallBase = now() - p->pausedAt;
        if (p->eof && !p->vqn && !p->pending) seek_to(p, 0);
    } else {
        p->pausedAt = clock_now(p);
        p->paused = 1;
    }
    p->lastSec = -1;
    send_title(p, p->pausedAt);
}

static void events(struct player* p) {
    struct pollfd pf = { p->win, POLLIN, 0 };
    while (poll(&pf, 1, 0) > 0) {
        if (pf.revents & (POLLHUP | POLLERR)) { p->quit = 1; return; }
        struct yw_event ev[16];
        ssize_t n = read(p->win, ev, sizeof(ev));
        if (n <= 0) { p->quit = 1; return; }
        for (int i = 0; i < (int)(n / sizeof(ev[0])); ++i) {
            struct yw_event* e = &ev[i];
            if (e->type == YW_EV_CLOSE) { p->quit = 1; return; }
            if (e->type == YW_EV_RESIZE) { p->ww = e->x; p->wh = e->y; }
            if (e->type == YW_EV_BUTTON && e->key == 1 && e->pressed) toggle_pause(p);
            if (e->type != YW_EV_KEY || !e->pressed) continue;
            if (e->key == K_SPACE) toggle_pause(p);
            else if (e->key == K_LEFT) seek_to(p, clock_now(p) - SEEK_SEC);
            else if (e->key == K_RIGHT) seek_to(p, clock_now(p) + SEEK_SEC);
            else if (e->key == K_HOME) seek_to(p, 0);
            else if (e->key == K_ESC) p->quit = 1;
        }
    }
}

static AVCodecContext* open_decoder(AVFormatContext* fmt, int idx) {
    AVStream* s = fmt->streams[idx];
    const AVCodec* c = avcodec_find_decoder(s->codecpar->codec_id);
    if (!c) return NULL;
    AVCodecContext* d = avcodec_alloc_context3(c);
    avcodec_parameters_to_context(d, s->codecpar);
    d->thread_count = 0;                    /* сколько ядер видит программа */
    if (avcodec_open2(d, c, NULL) < 0) { avcodec_free_context(&d); return NULL; }
    return d;
}

static int open_audio(struct player* p) {
    if (p->as < 0) return 0;
    p->adec = open_decoder(p->fmt, p->as);
    if (!p->adec) { p->as = -1; return 0; }
    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    if (swr_alloc_set_opts2(&p->swr, &stereo, AV_SAMPLE_FMT_S16, RATE,
                            &p->adec->ch_layout, p->adec->sample_fmt, p->adec->sample_rate, 0, NULL) < 0 ||
        swr_init(p->swr) < 0) { p->as = -1; return 0; }
    p->aud = open("/dev/yvak/audio", O_RDWR | O_CLOEXEC);
    struct ya_open o = { RATE, 2, AUDIO_BUFFER_MS };
    if (p->aud < 0 || write(p->aud, &o, sizeof(o)) != (ssize_t)sizeof(o)) {
        fprintf(stderr, "yplay: звук недоступен\n");
        if (p->aud >= 0) close(p->aud);
        p->aud = -1; p->as = -1;
    }
    return 0;
}

static int open_window(struct player* p) {
    p->win = open("/dev/yvak/window", O_RDWR | O_CLOEXEC);
    if (p->win < 0) { perror("yplay: /dev/yvak/window"); return -1; }
    int w = p->vdec ? p->vdec->width : 640, h = p->vdec ? p->vdec->height : 360;
    if (w > MAX_W) { h = h * MAX_W / w; w = MAX_W; }
    if (h > MAX_H) { w = w * MAX_H / h; h = MAX_H; }
    if (w < 320) w = 320;
    if (h < 180) h = 180;
    p->ww = w * p->scale; p->wh = h * p->scale;
    struct yw_open o = { YW_OPEN, (uint32_t)p->ww, (uint32_t)p->wh, 0 };
    write(p->win, &o, sizeof(o));
    return 0;
}

static void loop(struct player* p) {
    while (!p->quit) {
        events(p);
        if (p->quit) break;
        double t = clock_now(p);
        send_title(p, t);
        if (p->paused) { usleep(20000); continue; }
        int busy = 0;
        int needAudio = p->as >= 0 && queued_audio(p) < RATE * AUDIO_LOW_MS / 1000;
        if (!p->eof && (needAudio || (p->vs >= 0 && p->vqn < 8 && !p->pending))) { read_packet(p); busy = 1; }
        if (p->vs >= 0) {
            next_video(p);
            if (p->pending && t >= p->pendingPts - 0.004) {
                present(p, p->frame);
                av_frame_unref(p->frame);
                p->pending = 0;
                busy = 1;
            }
        }
        int drained = p->eof && !p->vqn && !p->pending && (p->as < 0 || queued_audio(p) == 0);
        if (drained) { p->pausedAt = t; p->paused = 1; p->lastSec = -1; send_title(p, t); continue; }
        if (!busy) usleep(2000);
    }
}

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "yplay файл\n"); return 2; }
    if (!isatty(2)) {
        int lf = open("/tmp/yplay.log", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (lf >= 0) { dup2(lf, 2); close(lf); }
    }
    struct player p = { 0 };
    p.vs = p.as = -1; p.aud = -1; p.win = -1; p.scale = 1; p.lastSec = -1;
    const char* sc = getenv("YVAK_SCALE");
    if (sc && atoi(sc) > 1 && atoi(sc) <= 4) p.scale = atoi(sc);
    const char* slash = strrchr(argv[1], '/');
    p.name = slash ? slash + 1 : argv[1];
    int err = avformat_open_input(&p.fmt, argv[1], NULL, NULL);
    if (err < 0) {
        char msg[128];
        av_strerror(err, msg, sizeof(msg));
        fprintf(stderr, "yplay: не открылся %s: %s (доступ %s)\n", argv[1], msg, access(argv[1], R_OK) ? strerror(errno) : "есть");
        return 1;
    }
    if (avformat_find_stream_info(p.fmt, NULL) < 0) { fprintf(stderr, "yplay: не разобрался в %s\n", argv[1]); return 1; }
    p.vs = av_find_best_stream(p.fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    p.as = av_find_best_stream(p.fmt, AVMEDIA_TYPE_AUDIO, -1, p.vs, NULL, 0);
    if (p.vs >= 0 && !(p.vdec = open_decoder(p.fmt, p.vs))) { fprintf(stderr, "yplay: нет декодера видео\n"); p.vs = -1; }
    if (p.vs < 0 && p.as < 0) { fprintf(stderr, "yplay: ни видео, ни звука\n"); return 1; }
    p.duration = p.fmt->duration != AV_NOPTS_VALUE ? p.fmt->duration / (double)AV_TIME_BASE : 0;
    fprintf(stderr, "yplay: %s, видео %s, звук %s, %.1f с\n", p.name,
            p.vdec ? p.vdec->codec->name : "-", p.as >= 0 ? avcodec_get_name(p.fmt->streams[p.as]->codecpar->codec_id) : "-", p.duration);
    p.frame = av_frame_alloc();
    open_audio(&p);
    if (open_window(&p) < 0) return 1;
    p.wallBase = now();
    loop(&p);
    return 0;
}
