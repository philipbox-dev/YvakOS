/* ЫвакОС - устройство ALSA "yvak": звук программ (JUCE, SDL, всё, что играет через
 * ALSA) в микшер ЫвакОС через /dev/yvak/audio (kernel/src/lx/yvakaudio.h).
 *
 * Ставится как модуль alsa-lib: /usr/lib/x86_64-linux-gnu/alsa-lib/libasound_module_pcm_yvak.so,
 * а /etc/asound.conf делает его устройством по умолчанию:
 *     pcm.!default { type yvak hint { show on description "ЫвакОС" } }
 *
 * Запись ждёт в ядре, пока в микшере есть место, поэтому указатель устройства просто
 * идёт за записанным: сколько отдали - столько и сыграно, задержку говорит delay.
 *
 * Запись звука - /dev/yvak/mic: всегда моно 16 бит 48 кГц. Форматы, каналы и частоту
 * перевожу здесь. Стандартный слой plug для этого не годится: он обещает программе
 * 10000 каналов, и Firefox после такого ответа звук не открывает.
 */
#include <alsa/asoundlib.h>
#include <alsa/pcm_external.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include "yvakaudio.h"

#define BUFFER_MS 60
#define MIC_RATE 48000
#define DRAIN_STEP_US 5000
#define DRAIN_STEPS 100       /* полсекунды, буфер короче */

struct yvak {
    snd_pcm_ioplug_t io;
    int fd;
    int started;           /* в устройство уже ушёл ya_open */
    unsigned rate, channels;
    snd_pcm_uframes_t ptr, boundary;
    /* Запись: кольцо с тем же порядком, что у самой ALSA, место отсчёта - позиция по модулю
     * буфера. Читать его надо от позиции программы: в режиме mmap ALSA просит всё, что есть,
     * а берёт часть, и следующий раз просит остаток снова. */
    short* ring;
    /* Пересчёт частоты: raw - взятое из ядра, pos - место следующего отсчёта в нём. */
    short raw[2048];
    int nraw;
    double pos;
};

/* ---- форматы ---- */
static inline short clip16(float v) { return v >= 1.f ? 32767 : v <= -1.f ? -32768 : (short)(v * 32767.f); }

static size_t sampleBytes(snd_pcm_format_t f) {
    return f == SND_PCM_FORMAT_U8 ? 1 : f == SND_PCM_FORMAT_S16_LE ? 2 : 4;
}
static short load16(const char* p, snd_pcm_format_t f) {
    int32_t i;
    float v;
    short s;
    switch (f) {
        case SND_PCM_FORMAT_U8: return (short)((*(const unsigned char*)p - 128) * 256);
        case SND_PCM_FORMAT_S32_LE: memcpy(&i, p, 4); return (short)(i >> 16);
        case SND_PCM_FORMAT_FLOAT_LE: memcpy(&v, p, 4); return clip16(v);
        default: memcpy(&s, p, 2); return s;
    }
}
static void store16(char* p, snd_pcm_format_t f, short s) {
    int32_t i = (int32_t)s * 65536;
    float v = (float)s / 32768.f;
    switch (f) {
        case SND_PCM_FORMAT_U8: *(unsigned char*)p = (unsigned char)((s >> 8) + 128); break;
        case SND_PCM_FORMAT_S32_LE: memcpy(p, &i, 4); break;
        case SND_PCM_FORMAT_FLOAT_LE: memcpy(p, &v, 4); break;
        default: memcpy(p, &s, 2); break;
    }
}

static int reopen(struct yvak* y) {
    int fd = open("/dev/yvak/audio", O_RDWR | O_CLOEXEC);
    if (fd < 0) return -errno;
    if (y->fd >= 0) { dup2(fd, y->fd); close(fd); }    /* номер тот же: на него смотрит poll */
    else y->fd = fd;
    y->started = 0;
    return 0;
}

static int yv_prepare(snd_pcm_ioplug_t* io) {
    struct yvak* y = io->private_data;
    if (y->started && (y->rate != io->rate || y->channels != io->channels)) {
        int r = reopen(y);
        if (r < 0) return r;
    }
    if (!y->started) {
        struct ya_open o = { io->rate, io->channels, BUFFER_MS };
        if (write(y->fd, &o, sizeof o) != (ssize_t)sizeof o) return -EIO;
        y->started = 1;
        y->rate = io->rate;
        y->channels = io->channels;
    }
    y->ptr = 0;
    return 0;
}

static int yv_start(snd_pcm_ioplug_t* io) { (void)io; return 0; }
static int yv_stop(snd_pcm_ioplug_t* io) { (void)io; return 0; }

/* Позицию отдаю до boundary, а не по кругу буфера: когда программа писала ровно буфер
 * целиком, круговая позиция не менялась, и ALSA считала, что ничего не сыграно. Так
 * молчал Firefox. */
static int yv_sw_params(snd_pcm_ioplug_t* io, snd_pcm_sw_params_t* params) {
    struct yvak* y = io->private_data;
    return snd_pcm_sw_params_get_boundary(params, &y->boundary);
}

/* Дождаться, пока микшер доиграет: иначе у коротких звуков обрезается конец. */
static int yv_drain(snd_pcm_ioplug_t* io) {
    struct yvak* y = io->private_data;
    struct ya_state s;
    for (int i = 0; i < DRAIN_STEPS; ++i) {
        if (read(y->fd, &s, sizeof s) != (ssize_t)sizeof s || !s.queued) break;
        usleep(DRAIN_STEP_US);
    }
    return 0;
}

static snd_pcm_sframes_t yv_pointer(snd_pcm_ioplug_t* io) {
    struct yvak* y = io->private_data;
    (void)io;
    return (snd_pcm_sframes_t)y->ptr;
}

static snd_pcm_sframes_t yv_transfer(snd_pcm_ioplug_t* io, const snd_pcm_channel_area_t* areas,
                                     snd_pcm_uframes_t offset, snd_pcm_uframes_t size) {
    struct yvak* y = io->private_data;
    const char* in = (const char*)areas->addr + (areas->first + areas->step * offset) / 8;
    size_t sb = sampleBytes(io->format), frame = io->channels * 2;
    short buf[2048];
    snd_pcm_uframes_t whole = sizeof buf / frame, frames = 0;
    /* Взять надо всё, что дали: PortAudio не смотрит, что ушло меньше, и остаток пропадал. */
    while (frames < size) {
        snd_pcm_uframes_t part = size - frames < whole ? size - frames : whole;
        for (size_t i = 0; i < part * io->channels; ++i) buf[i] = load16(in + i * sb, io->format);
        size_t bytes = part * frame, done = 0;
        ssize_t r = 0;
        while (done < bytes) {
            r = write(y->fd, (const char*)buf + done, bytes - done);
            if (r < 0 && errno == EINTR) continue;
            if (r < 0) break;
            done += (size_t)r;
        }
        frames += done / frame;
        if (r < 0) {
            if (!frames) return -errno;
            break;
        }
        in += part * io->channels * sb;
    }
    y->ptr = (y->ptr + frames) % y->boundary;
    return (snd_pcm_sframes_t)frames;
}

static int yv_delay(snd_pcm_ioplug_t* io, snd_pcm_sframes_t* delay) {
    struct yvak* y = io->private_data;
    struct ya_state s = { 0, 0 };
    *delay = read(y->fd, &s, sizeof s) == (ssize_t)sizeof s ? (snd_pcm_sframes_t)s.queued : 0;
    return 0;
}

/* ---- микрофон ---- */
static int mic_prepare(snd_pcm_ioplug_t* io) {
    struct yvak* y = io->private_data;
    short drop[2048];
    short* r = realloc(y->ring, io->buffer_size * sizeof(short));
    if (!r) return -ENOMEM;
    y->ring = r;
    y->ptr = 0;
    y->nraw = 0;
    y->pos = 0;
    /* Накопленное до начала записи не нужно: иначе она начнётся с прошлого. */
    while (read(y->fd, drop, sizeof drop) > 0) {}
    return 0;
}

/* Следующий отсчёт на частоте программы. 0 - в raw его пока не из чего сделать. */
static int mic_next(struct yvak* y, double step, short* out) {
    int i = (int)y->pos, n = step > 1.0 ? (int)step : 1;
    if (i + n >= y->nraw) return 0;
    if (n > 1) {                         /* частота намного ниже: среднее по отрезку, без свиста */
        int sum = 0;
        for (int k = 0; k < n; ++k) sum += y->raw[i + k];
        *out = (short)(sum / n);
    } else {
        double t = y->pos - i;
        *out = (short)(y->raw[i] * (1.0 - t) + y->raw[i + 1] * t);
    }
    y->pos += step;
    return 1;
}

/* Забрать из ядра, что пришло, но не больше свободного места: тогда переполняется
 * очередь в ядре, а не буфер программы, и она не видит ошибку xrun. */
static snd_pcm_uframes_t mic_have(const struct yvak* y, const snd_pcm_ioplug_t* io) {
    return (y->ptr + y->boundary - io->appl_ptr) % y->boundary;
}

static snd_pcm_sframes_t mic_pointer(snd_pcm_ioplug_t* io) {
    struct yvak* y = io->private_data;
    double step = (double)MIC_RATE / io->rate;
    while (mic_have(y, io) < io->buffer_size) {
        short v;
        if (mic_next(y, step, &v)) {
            y->ring[y->ptr % io->buffer_size] = v;
            y->ptr = (y->ptr + 1) % y->boundary;
            continue;
        }
        int used = (int)y->pos < y->nraw ? (int)y->pos : y->nraw;
        memmove(y->raw, y->raw + used, (size_t)(y->nraw - used) * sizeof(short));
        y->nraw -= used;
        y->pos -= used;
        ssize_t r = read(y->fd, y->raw + y->nraw, sizeof y->raw - (size_t)y->nraw * sizeof(short));
        if (r < 0 && errno == EINTR) continue;
        if (r < 0 && errno != EAGAIN) return -ENODEV;
        if (r <= 0) break;
        y->nraw += (int)(r / (ssize_t)sizeof(short));
    }
    return (snd_pcm_sframes_t)y->ptr;
}

static snd_pcm_sframes_t mic_transfer(snd_pcm_ioplug_t* io, const snd_pcm_channel_area_t* areas,
                                      snd_pcm_uframes_t offset, snd_pcm_uframes_t size) {
    struct yvak* y = io->private_data;
    char* out = (char*)areas->addr + (areas->first + areas->step * offset) / 8;
    size_t sb = sampleBytes(io->format);
    snd_pcm_uframes_t have = mic_have(y, io);
    if (size > have) size = have;
    for (snd_pcm_uframes_t i = 0; i < size; ++i)
        for (unsigned c = 0; c < io->channels; ++c, out += sb)
            store16(out, io->format, y->ring[(io->appl_ptr + i) % io->buffer_size]);
    return (snd_pcm_sframes_t)size;
}

static int yv_close(snd_pcm_ioplug_t* io) {
    struct yvak* y = io->private_data;
    if (y->fd >= 0) close(y->fd);
    free(y->ring);
    free(y);
    return 0;
}

static const snd_pcm_ioplug_callback_t CALLBACKS = {
    .start = yv_start,
    .stop = yv_stop,
    .pointer = yv_pointer,
    .transfer = yv_transfer,
    .prepare = yv_prepare,
    .delay = yv_delay,
    .sw_params = yv_sw_params,
    .drain = yv_drain,
    .close = yv_close,
};

static const snd_pcm_ioplug_callback_t MIC_CALLBACKS = {
    .start = yv_start,
    .stop = yv_stop,
    .pointer = mic_pointer,
    .transfer = mic_transfer,
    .prepare = mic_prepare,
    .sw_params = yv_sw_params,
    .close = yv_close,
};

static int setConstraints(snd_pcm_ioplug_t* io) {
    static const unsigned ACCESS[] = { SND_PCM_ACCESS_RW_INTERLEAVED, SND_PCM_ACCESS_MMAP_INTERLEAVED };
    static const unsigned FORMATS[] = { SND_PCM_FORMAT_S16_LE, SND_PCM_FORMAT_FLOAT_LE, SND_PCM_FORMAT_S32_LE, SND_PCM_FORMAT_U8 };
    int r;
    if ((r = snd_pcm_ioplug_set_param_list(io, SND_PCM_IOPLUG_HW_ACCESS, 2, ACCESS)) < 0 ||
        (r = snd_pcm_ioplug_set_param_list(io, SND_PCM_IOPLUG_HW_FORMAT, 4, FORMATS)) < 0 ||
        (r = snd_pcm_ioplug_set_param_minmax(io, SND_PCM_IOPLUG_HW_CHANNELS, 1, 2)) < 0 ||
        (r = snd_pcm_ioplug_set_param_minmax(io, SND_PCM_IOPLUG_HW_RATE, 8000, 192000)) < 0 ||
        (r = snd_pcm_ioplug_set_param_minmax(io, SND_PCM_IOPLUG_HW_PERIOD_BYTES, 256, 64 * 1024)) < 0 ||
        (r = snd_pcm_ioplug_set_param_minmax(io, SND_PCM_IOPLUG_HW_PERIODS, 2, 64)) < 0)
        return r;
    return 0;
}

SND_PCM_PLUGIN_DEFINE_FUNC(yvak) {
    (void)root;
    snd_config_iterator_t i, next;
    snd_config_for_each(i, next, conf) {
        snd_config_t* n = snd_config_iterator_entry(i);
        const char* id;
        if (snd_config_get_id(n, &id) < 0) continue;
        if (!strcmp(id, "comment") || !strcmp(id, "type") || !strcmp(id, "hint")) continue;
        SNDERR("yvak: неизвестный параметр %s", id);
        return -EINVAL;
    }
    int mic = stream == SND_PCM_STREAM_CAPTURE;
    struct yvak* y = calloc(1, sizeof *y);
    if (!y) return -ENOMEM;
    y->fd = -1;
    int r = 0;
    if (mic) {
        y->fd = open("/dev/yvak/mic", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (y->fd < 0) r = -errno;
    } else r = reopen(y);
    if (r < 0) { free(y); return r; }
    y->io.version = SND_PCM_IOPLUG_VERSION;
    y->io.name = "ЫвакОС";
    y->io.mmap_rw = 0;
    y->io.flags = SND_PCM_IOPLUG_FLAG_BOUNDARY_WA;
    y->boundary = 1ul << 30;      /* до sw_params */
    y->io.callback = mic ? &MIC_CALLBACKS : &CALLBACKS;
    y->io.private_data = y;
    y->io.poll_fd = y->fd;
    y->io.poll_events = mic ? POLLIN : POLLOUT;
    if ((r = snd_pcm_ioplug_create(&y->io, name, stream, mode)) < 0) { close(y->fd); free(y); return r; }
    if ((r = setConstraints(&y->io)) < 0) { snd_pcm_ioplug_delete(&y->io); return r; }
    *pcmp = y->io.pcm;
    return 0;
}

SND_PCM_PLUGIN_SYMBOL(yvak);
