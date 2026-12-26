/* ЫвакОС - вывод звука GStreamer в микшер ЫвакОС через /dev/yvak/audio.
 * Ранг выше обычных приёмников: autoaudiosink (его зовёт WebKit) берёт этот. */
#include <gst/gst.h>
#include <gst/audio/audio.h>
#include <gst/audio/gstaudiosink.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include "yvakaudio.h"

#define DEVICE "/dev/yvak/audio"
#define BUFFER_MS 200

typedef struct { GstAudioSink parent; int fd; guint rate, channels, bpf; } YvakSink;
typedef struct { GstAudioSinkClass parent; } YvakSinkClass;

GType yvak_sink_get_type(void);
G_DEFINE_TYPE(YvakSink, yvak_sink, GST_TYPE_AUDIO_SINK)

static GstStaticPadTemplate sink_tmpl = GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS,
    GST_STATIC_CAPS("audio/x-raw, format=(string)S16LE, layout=(string)interleaved, "
                    "rate=(int)[ 8000, 192000 ], channels=(int)[ 1, 2 ]"));

/* Устройство открываем в prepare: там известен формат. Наш access() о /dev/yvak не знает. */
static gboolean ys_open(GstAudioSink* s) { (void)s; return TRUE; }
static gboolean ys_close(GstAudioSink* s) { (void)s; return TRUE; }

static gboolean ys_prepare(GstAudioSink* s, GstAudioRingBufferSpec* spec) {
    YvakSink* y = (YvakSink*)s;
    y->rate = GST_AUDIO_INFO_RATE(&spec->info);
    y->channels = GST_AUDIO_INFO_CHANNELS(&spec->info);
    y->bpf = GST_AUDIO_INFO_BPF(&spec->info);
    y->fd = open(DEVICE, O_RDWR | O_CLOEXEC);
    if (y->fd < 0) {
        GST_ELEMENT_ERROR(s, RESOURCE, OPEN_WRITE, (NULL), ("%s: %s", DEVICE, strerror(errno)));
        return FALSE;
    }
    struct ya_open o = { y->rate, y->channels, BUFFER_MS };
    if (write(y->fd, &o, sizeof(o)) != (ssize_t)sizeof(o)) {
        GST_ELEMENT_ERROR(s, RESOURCE, SETTINGS, (NULL), ("формат %u Гц x%u не принят", y->rate, y->channels));
        close(y->fd); y->fd = -1;
        return FALSE;
    }
    /* Сегменты кольца GStreamer покороче: задержка меньше, видео и звук ближе. */
    spec->segsize = (gint)(y->rate / 100 * y->bpf);       /* 10 мс */
    spec->segtotal = 4;
    return TRUE;
}

static gboolean ys_unprepare(GstAudioSink* s) {
    YvakSink* y = (YvakSink*)s;
    if (y->fd >= 0) close(y->fd);
    y->fd = -1;
    return TRUE;
}

static gint ys_write(GstAudioSink* s, gpointer data, guint length) {
    YvakSink* y = (YvakSink*)s;
    guint done = 0;
    while (done < length) {
        ssize_t r = write(y->fd, (const char*)data + done, length - done);
        if (r < 0) {
            if (errno == EINTR) continue;
            GST_ELEMENT_ERROR(s, RESOURCE, WRITE, (NULL), ("%s", strerror(errno)));
            return -1;
        }
        done += (guint)r;
    }
    return (gint)length;
}

static guint ys_delay(GstAudioSink* s) {
    YvakSink* y = (YvakSink*)s;
    struct ya_state st;
    if (y->fd < 0 || read(y->fd, &st, sizeof(st)) != (ssize_t)sizeof(st)) return 0;
    return st.queued;
}

static void ys_reset(GstAudioSink* s) { (void)s; }

static void yvak_sink_init(YvakSink* y) { y->fd = -1; }

static void yvak_sink_class_init(YvakSinkClass* k) {
    GstElementClass* ek = GST_ELEMENT_CLASS(k);
    GstAudioSinkClass* ak = GST_AUDIO_SINK_CLASS(k);
    gst_element_class_set_static_metadata(ek, "ЫвакОС audio sink", "Sink/Audio",
        "Звук в микшер ЫвакОС", "Philipbox");
    gst_element_class_add_static_pad_template(ek, &sink_tmpl);
    ak->open = ys_open; ak->close = ys_close;
    ak->prepare = ys_prepare; ak->unprepare = ys_unprepare;
    ak->write = ys_write; ak->delay = ys_delay; ak->reset = ys_reset;
}

/* ---- Микрофон: yvaksrc читает /dev/yvak/mic (моно 16 бит 48 кГц, ядро само выбирает
 * USB-микрофон или вход карты). Поставщик устройств ниже показывает его WebKit и прочим,
 * кто ищет "Audio/Source" через GstDeviceMonitor (getUserMedia на страницах). ---- */
#define MIC_DEVICE "/dev/yvak/mic"
#define MIC_RATE 48000

typedef struct { GstAudioSrc parent; int fd; } YvakSrc;
typedef struct { GstAudioSrcClass parent; } YvakSrcClass;
GType yvak_src_get_type(void);
G_DEFINE_TYPE(YvakSrc, yvak_src, GST_TYPE_AUDIO_SRC)

static GstStaticPadTemplate src_tmpl = GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS,
    GST_STATIC_CAPS("audio/x-raw, format=(string)S16LE, layout=(string)interleaved, "
                    "rate=(int)48000, channels=(int)1"));

static gboolean yr_open(GstAudioSrc* s) { (void)s; return TRUE; }
static gboolean yr_close(GstAudioSrc* s) { (void)s; return TRUE; }

static gboolean yr_prepare(GstAudioSrc* s, GstAudioRingBufferSpec* spec) {
    YvakSrc* y = (YvakSrc*)s;
    y->fd = open(MIC_DEVICE, O_RDONLY | O_CLOEXEC);
    if (y->fd < 0) {
        GST_ELEMENT_ERROR(s, RESOURCE, OPEN_READ, (NULL), ("%s: %s", MIC_DEVICE, strerror(errno)));
        return FALSE;
    }
    spec->segsize = MIC_RATE / 100 * 2;      /* 10 мс */
    spec->segtotal = 4;
    return TRUE;
}

static gboolean yr_unprepare(GstAudioSrc* s) {
    YvakSrc* y = (YvakSrc*)s;
    if (y->fd >= 0) close(y->fd);
    y->fd = -1;
    return TRUE;
}

/* GstAudioSrc ждёт ровно length байт: дочитываем, ядро отдаёт сколько накопилось. */
static guint yr_read(GstAudioSrc* s, gpointer data, guint length, GstClockTime* ts) {
    YvakSrc* y = (YvakSrc*)s;
    (void)ts;
    guint done = 0;
    while (done < length) {
        ssize_t r = read(y->fd, (char*)data + done, length - done);
        if (r < 0) {
            if (errno == EINTR) continue;
            GST_ELEMENT_ERROR(s, RESOURCE, READ, (NULL), ("%s", strerror(errno)));
            return (guint)-1;
        }
        done += (guint)r;
    }
    return length;
}

static guint yr_delay(GstAudioSrc* s) { (void)s; return 0; }
static void yr_reset(GstAudioSrc* s) { (void)s; }

static void yvak_src_init(YvakSrc* y) { y->fd = -1; }

static void yvak_src_class_init(YvakSrcClass* k) {
    GstElementClass* ek = GST_ELEMENT_CLASS(k);
    GstAudioSrcClass* ak = GST_AUDIO_SRC_CLASS(k);
    gst_element_class_set_static_metadata(ek, "ЫвакОС microphone", "Source/Audio",
        "Микрофон ЫвакОС", "Philipbox");
    gst_element_class_add_static_pad_template(ek, &src_tmpl);
    ak->open = yr_open; ak->close = yr_close;
    ak->prepare = yr_prepare; ak->unprepare = yr_unprepare;
    ak->read = yr_read; ak->delay = yr_delay; ak->reset = yr_reset;
}

/* Устройство для GstDeviceMonitor: одно. Имя латиницей: WebKit читает его как Latin-1,
 * и кириллица в списке микрофонов на сайтах выходила кракозябрами. */
typedef struct { GstDevice parent; } YvakMicDevice;
typedef struct { GstDeviceClass parent; } YvakMicDeviceClass;
GType yvak_mic_device_get_type(void);
G_DEFINE_TYPE(YvakMicDevice, yvak_mic_device, GST_TYPE_DEVICE)

static GstElement* ymd_create(GstDevice* d, const gchar* name) {
    (void)d;
    return gst_element_factory_make("yvaksrc", name);
}
static void yvak_mic_device_init(YvakMicDevice* d) { (void)d; }
static void yvak_mic_device_class_init(YvakMicDeviceClass* k) { GST_DEVICE_CLASS(k)->create_element = ymd_create; }

typedef struct { GstDeviceProvider parent; } YvakMicProvider;
typedef struct { GstDeviceProviderClass parent; } YvakMicProviderClass;
GType yvak_mic_provider_get_type(void);
G_DEFINE_TYPE(YvakMicProvider, yvak_mic_provider, GST_TYPE_DEVICE_PROVIDER)

static GList* ymp_probe(GstDeviceProvider* p) {
    (void)p;
    GstCaps* caps = gst_caps_from_string("audio/x-raw, format=(string)S16LE, layout=(string)interleaved, rate=(int)48000, channels=(int)1");
    GstStructure* props = gst_structure_new("yvak-proplist", "device.api", G_TYPE_STRING, "yvak",
                                            "device.class", G_TYPE_STRING, "sound", NULL);
    GstDevice* d = g_object_new(yvak_mic_device_get_type(), "display-name", "YvakOS Microphone",
                                "caps", caps, "device-class", "Audio/Source", "properties", props, NULL);
    gst_caps_unref(caps);
    gst_structure_free(props);
    return g_list_append(NULL, d);
}
static void yvak_mic_provider_init(YvakMicProvider* p) { (void)p; }
static void yvak_mic_provider_class_init(YvakMicProviderClass* k) {
    GstDeviceProviderClass* dk = GST_DEVICE_PROVIDER_CLASS(k);
    dk->probe = ymp_probe;
    gst_device_provider_class_set_static_metadata(dk, "ЫвакОС microphones", "Source/Audio",
        "Микрофон ЫвакОС для GstDeviceMonitor", "Philipbox");
}

static gboolean plugin_init(GstPlugin* p) {
    return gst_element_register(p, "yvaksink", GST_RANK_PRIMARY + 10, yvak_sink_get_type())
        && gst_element_register(p, "yvaksrc", GST_RANK_PRIMARY + 10, yvak_src_get_type())
        && gst_device_provider_register(p, "yvakmicprovider", GST_RANK_PRIMARY + 10, yvak_mic_provider_get_type());
}

GST_PLUGIN_DEFINE(GST_VERSION_MAJOR, GST_VERSION_MINOR, yvaksink, "ЫвакОС audio output and microphone",
                  plugin_init, "1.0", "LGPL", "yvakos", "https://yvak.ru/")
