/* ЫвакОС - устройство ALSA "yvak": звук программ (JUCE, SDL, всё, что играет через
 * ALSA) в микшер ЫвакОС через /dev/yvak/audio (kernel/src/lx/yvakaudio.h).
 *
 * Ставится как модуль alsa-lib: /usr/lib/x86_64-linux-gnu/alsa-lib/libasound_module_pcm_yvak.so,
 * а /etc/asound.conf делает его устройством по умолчанию:
 *     pcm.!default { type yvak hint { show on description "ЫвакОС" } }
 *
 * Запись ждёт в ядре, пока в микшере есть место, поэтому указатель устройства просто
 * идёт за записанным: сколько отдали - столько и сыграно, задержку говорит delay.
 */
#include <alsa/asoundlib.h>
#include <alsa/pcm_external.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include "yvakaudio.h"

#define BUFFER_MS 60

struct yvak {
    snd_pcm_ioplug_t io;
    int fd;
    int started;           /* в устройство уже ушёл ya_open */
    unsigned rate, channels;
    snd_pcm_uframes_t ptr;
};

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

static snd_pcm_sframes_t yv_pointer(snd_pcm_ioplug_t* io) {
    struct yvak* y = io->private_data;
    return (snd_pcm_sframes_t)(y->ptr % io->buffer_size);
}

static snd_pcm_sframes_t yv_transfer(snd_pcm_ioplug_t* io, const snd_pcm_channel_area_t* areas,
                                     snd_pcm_uframes_t offset, snd_pcm_uframes_t size) {
    struct yvak* y = io->private_data;
    const char* buf = (const char*)areas->addr + (areas->first + areas->step * offset) / 8;
    size_t bytes = size * io->channels * 2, done = 0;
    while (done < bytes) {
        ssize_t r = write(y->fd, buf + done, bytes - done);
        if (r < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN && done) break;
            return done ? (snd_pcm_sframes_t)(done / (io->channels * 2)) : -errno;
        }
        done += (size_t)r;
    }
    snd_pcm_uframes_t frames = done / (io->channels * 2);
    y->ptr += frames;
    return (snd_pcm_sframes_t)frames;
}

static int yv_delay(snd_pcm_ioplug_t* io, snd_pcm_sframes_t* delay) {
    struct yvak* y = io->private_data;
    struct ya_state s = { 0, 0 };
    *delay = read(y->fd, &s, sizeof s) == (ssize_t)sizeof s ? (snd_pcm_sframes_t)s.queued : 0;
    return 0;
}

static int yv_close(snd_pcm_ioplug_t* io) {
    struct yvak* y = io->private_data;
    if (y->fd >= 0) close(y->fd);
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
    .close = yv_close,
};

static int setConstraints(snd_pcm_ioplug_t* io) {
    static const unsigned ACCESS[] = { SND_PCM_ACCESS_RW_INTERLEAVED };
    static const unsigned FORMATS[] = { SND_PCM_FORMAT_S16_LE };
    int r;
    if ((r = snd_pcm_ioplug_set_param_list(io, SND_PCM_IOPLUG_HW_ACCESS, 1, ACCESS)) < 0 ||
        (r = snd_pcm_ioplug_set_param_list(io, SND_PCM_IOPLUG_HW_FORMAT, 1, FORMATS)) < 0 ||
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
    if (stream != SND_PCM_STREAM_PLAYBACK) return -ENOTSUP;   /* записи звука пока нет */
    struct yvak* y = calloc(1, sizeof *y);
    if (!y) return -ENOMEM;
    y->fd = -1;
    int r = reopen(y);
    if (r < 0) { free(y); return r; }
    y->io.version = SND_PCM_IOPLUG_VERSION;
    y->io.name = "ЫвакОС";
    y->io.mmap_rw = 0;
    y->io.callback = &CALLBACKS;
    y->io.private_data = y;
    y->io.poll_fd = y->fd;
    y->io.poll_events = POLLOUT;
    if ((r = snd_pcm_ioplug_create(&y->io, name, stream, mode)) < 0) { close(y->fd); free(y); return r; }
    if ((r = setConstraints(&y->io)) < 0) { snd_pcm_ioplug_delete(&y->io); return r; }
    *pcmp = y->io.pcm;
    return 0;
}

SND_PCM_PLUGIN_SYMBOL(yvak);
