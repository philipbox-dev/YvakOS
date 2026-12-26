/* ЫвакОС - запускатель WPE WebKit для слоя Linux.
 *
 * WebKit рисует страницу, WPEBackend-fdo отдаёт готовые кадры как wl_shm-буферы (без
 * видеокарты), мы копируем кадр наружу:
 *  - в ЫвакОС - в окно через устройство /dev/yvak/window (его даёт ядро);
 *  - на обычном Linux для проверки - в файл PPM (YWPE_DUMP=путь), потом выход.
 * Ввод из окна (мышь, клавиатура, колесо) приходит из того же устройства.
 *
 *     ywpe [-c] [-b|-B секунд] [-w ширина] [-h высота] [адрес]
 *  -c  окно браузера: строка адреса и кнопки рисует ЫвакОС, переходы приходят оттуда
 *  -b N  замер: без окна, N секунд считать кадры после загрузки (или YWPE_BENCH=N);
 *        адрес может быть путём к файлу HTML
 *  -B N  то же, но с окном ЫвакОС (мерить весь путь кадра до экрана)
 *
 * С -c это Ындекс: вкладки (у каждой свой WebKitWebView и свой вид WPE, кадры в окно
 * шлёт только активная) и страницы самого браузера по схеме yvak:// из /dev/yvak/page.
 */
#include <fcntl.h>
#include <pthread.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/uio.h>
#include <unistd.h>
#include <wayland-server.h>
#include <wpe/fdo.h>
#include <wpe/unstable/fdo-shm.h>
#include <wpe/webkit.h>

#include "yvakwin.h"

#define HOME_URI "yvak://home"
#define PAGE_DIR "/dev/yvak/page/"
#define VISIBLE (wpe_view_activity_state_visible | wpe_view_activity_state_focused | wpe_view_activity_state_in_window)

struct app;

struct tab {
    struct app* app;
    struct wpe_view_backend_exportable_fdo* exportable;
    struct wpe_view_backend* backend;
    WebKitWebView* view;
    int painted;        /* хоть один кадр уже был */
    int dead;           /* закрыта: WebKit мог ещё держать вид, кадры от него не нужны */
};

struct app {
    struct tab* tabs[YW_MAX_TABS];
    int ntabs, active;
    WebKitSettings* settings;
    WebKitWebsitePolicies* policies;
    GMainLoop* loop;
    int width, height;          /* в пикселях экрана */
    int lastW, lastH;           /* размер последнего кадра - для журнала */
    int scale;                  /* YVAK_SCALE: пикселей на точку; страница увеличена во столько раз */
    int win;                 /* /dev/yvak/window или -1 */
    const char* dump;        /* файл PPM для проверки на обычном Linux */
    int dumpDelay;           /* YWPE_DUMP_DELAY: секунд до выхода в режиме снимка */
    int bench;               /* YWPE_BENCH=секунд: считать кадры после загрузки и выйти */
    gint64 benchStart;
    int benchFrames;
    int loaded, frames;
    char text[4096];         /* адрес, набранный в строке адреса (приходит кусками) */
    int textLen;
    struct tab* spare;           /* готовая новая вкладка с главной: открывается сразу */
    WebKitOptionMenu* menu;      /* открытый выпадающий список страницы */
    struct tab* fullPending;     /* вход или выход ждёт нового размера окна */
    int fullPendingOn;
    struct wpe_input_touch_event_raw touch[10];   /* пальцы на экране; type null - свободно */
};

/* ---- запись в окно ----
 * Кадр в 4K - 33 МБ. Раньше он уходил в ядро прямо из обработчика кадра, и WebKit ждал,
 * пока ядро всё примет: на панели 3840x2160 видео 30 кадр/с доходило до экрана с 20-23.
 * Теперь кадр быстро копируется в свой буфер (тут же ставится непрозрачность), WebKit
 * сразу рисует следующий, а в ядро кадр несёт отдельный поток. Не успевает - уходит
 * самый свежий кадр, промежуточный выбрасывается. Буферов три: пишется, ждёт, заполняется.
 * Остальные сообщения пишет главный поток, поэтому запись в окно - под одним замком. */
#define FRAME_BUFS 3
static pthread_mutex_t g_winLock = PTHREAD_MUTEX_INITIALIZER;
static struct {
    pthread_mutex_t lk;
    pthread_cond_t cv;
    int started, sync;
    uint8_t* buf[FRAME_BUFS];
    size_t cap[FRAME_BUFS];
    int w[FRAME_BUFS], h[FRAME_BUFS];
    int pending, writing;                   /* номер буфера или -1 */
    int win;
    int gen, genOf[FRAME_BUFS];             /* смена вкладки: кадры прежней не показывать */
    /* замер: раз в STAT_FRAMES кадров строка в журнал */
    gint64 copyUs, writeUs, firstAt;
    int copied, written, dropped;
} g_fp = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, 0, {0}, {0}, {0}, {0}, -1, -1, -1, 0, {0}, 0, 0, 0, 0, 0, 0 };
#define STAT_FRAMES 300

static void win_writev(int fd, struct iovec* io, int n) {
    pthread_mutex_lock(&g_winLock);
    writev(fd, io, n);
    pthread_mutex_unlock(&g_winLock);
}
static void win_write(int fd, const void* p, size_t n) {
    struct iovec io = { (void*)p, n };
    win_writev(fd, &io, 1);
}

static void* frame_writer(void* unused) {
    (void)unused;
    for (;;) {
        pthread_mutex_lock(&g_fp.lk);
        while (g_fp.pending < 0) pthread_cond_wait(&g_fp.cv, &g_fp.lk);
        int i = g_fp.pending;
        g_fp.pending = -1;
        g_fp.writing = i;
        pthread_mutex_unlock(&g_fp.lk);
        gint64 t0 = g_get_monotonic_time();
        struct yw_frame hdr = { YW_FRAME, (uint32_t)g_fp.w[i], (uint32_t)g_fp.h[i], (uint32_t)g_fp.w[i] * 4 };
        struct iovec io[2] = { { &hdr, sizeof(hdr) }, { g_fp.buf[i], (size_t)g_fp.w[i] * 4 * g_fp.h[i] } };
        pthread_mutex_lock(&g_winLock);
        if (g_fp.genOf[i] == __atomic_load_n(&g_fp.gen, __ATOMIC_ACQUIRE)) writev(g_fp.win, io, 2);
        pthread_mutex_unlock(&g_winLock);
        pthread_mutex_lock(&g_fp.lk);
        g_fp.writing = -1;
        g_fp.writeUs += g_get_monotonic_time() - t0;
        ++g_fp.written;
        pthread_mutex_unlock(&g_fp.lk);
    }
    return NULL;
}

__attribute__((optimize("O3")))
static void copy_opaque(uint32_t* restrict dst, const uint8_t* restrict src, int w, int h, int stride) {
    for (int y = 0; y < h; ++y) {
        const uint32_t* s = (const uint32_t*)(src + (size_t)y * stride);
        uint32_t* d = dst + (size_t)y * w;
        for (int x = 0; x < w; ++x) d[x] = s[x] | 0xFF000000u;
    }
}

/* Кадр в поток записи. false - не вышло (нет памяти), тогда пишем по-старому. */
static int queue_frame(int win, const uint8_t* px, int w, int h, int stride) {
    if (!g_fp.started) {
        g_fp.win = win;
        pthread_t th;
        if (pthread_create(&th, NULL, frame_writer, NULL) != 0) return 0;
        pthread_detach(th);
        g_fp.started = 1;
        g_fp.firstAt = g_get_monotonic_time();
    }
    pthread_mutex_lock(&g_fp.lk);
    int i = 0;
    while (i == g_fp.pending || i == g_fp.writing) ++i;
    pthread_mutex_unlock(&g_fp.lk);
    size_t need = (size_t)w * h * 4;
    if (g_fp.cap[i] < need) {
        free(g_fp.buf[i]);
        g_fp.buf[i] = malloc(need);
        g_fp.cap[i] = g_fp.buf[i] ? need : 0;
        if (!g_fp.buf[i]) return 0;
    }
    gint64 t0 = g_get_monotonic_time();
    copy_opaque((uint32_t*)g_fp.buf[i], px, w, h, stride);
    pthread_mutex_lock(&g_fp.lk);
    g_fp.copyUs += g_get_monotonic_time() - t0;
    g_fp.w[i] = w; g_fp.h[i] = h;
    g_fp.genOf[i] = g_fp.gen;
    if (g_fp.pending >= 0) ++g_fp.dropped;
    g_fp.pending = i;
    int n = ++g_fp.copied;
    if (n % STAT_FRAMES == 0) {
        double sec = (double)(g_get_monotonic_time() - g_fp.firstAt) / 1e6;
        fprintf(stderr, "ywpe: кадров %d (%.1f/с), в окно %d, выброшено %d, копия %.1f мс, запись в ядро %.1f мс, %dx%d\n",
                n, n / sec, g_fp.written, g_fp.dropped, g_fp.copyUs / 1000.0 / n,
                g_fp.written ? g_fp.writeUs / 1000.0 / g_fp.written : 0.0, w, h);
    }
    pthread_cond_signal(&g_fp.cv);
    pthread_mutex_unlock(&g_fp.lk);
    return 1;
}

static struct tab* cur(struct app* a) { return a->tabs[a->active]; }
static int is_active(struct tab* t) { return !t->dead && t->app->tabs[t->app->active] == t; }

/* Касание: WebKit получает все пальцы сразу и сам делает из них прокрутку и масштаб. */
static void on_touch(struct app* a, const struct yw_event* e) {
    int slot = -1, free_slot = -1;
    for (int i = 0; i < 10; ++i) {
        if (a->touch[i].type != wpe_input_touch_event_type_null && a->touch[i].id == (int)e->key) slot = i;
        if (a->touch[i].type == wpe_input_touch_event_type_null && free_slot < 0) free_slot = i;
    }
    enum wpe_input_touch_event_type type = e->pressed == YW_TOUCH_DOWN ? wpe_input_touch_event_type_down :
        e->pressed == YW_TOUCH_MOVE ? wpe_input_touch_event_type_motion : wpe_input_touch_event_type_up;
    if (slot < 0) {
        if (type != wpe_input_touch_event_type_down || free_slot < 0) return;
        slot = free_slot;
    }
    a->touch[slot] = (struct wpe_input_touch_event_raw){ type, e->time, (int)e->key, e->x, e->y };
    struct wpe_input_touch_event_raw pts[10];
    uint64_t n = 0;
    for (int i = 0; i < 10; ++i) if (a->touch[i].type != wpe_input_touch_event_type_null) pts[n++] = a->touch[i];
    struct wpe_input_touch_event t = { pts, n, type, (int)e->key, e->time, e->mods };
    wpe_view_backend_dispatch_touch_event(cur(a)->backend, &t);
    if (type == wpe_input_touch_event_type_up) a->touch[slot].type = wpe_input_touch_event_type_null;
    else a->touch[slot].type = wpe_input_touch_event_type_motion;   /* дальше палец просто на месте */
}

static void send_str(struct app* a, uint32_t type, const char* s) {
    if (a->win < 0 || !s) return;
    struct yw_title hdr = { type, (uint32_t)strlen(s) };
    struct iovec io[2] = { { &hdr, sizeof(hdr) }, { (void*)s, hdr.len } };
    win_writev(a->win, io, 2);
}

static void send_state(struct app* a) {
    if (a->win < 0 || !a->ntabs) return;
    WebKitWebView* v = cur(a)->view;
    struct yw_state st = { YW_STATE, 0, 0 };
    if (webkit_web_view_can_go_back(v)) st.flags |= YW_ST_BACK;
    if (webkit_web_view_can_go_forward(v)) st.flags |= YW_ST_FORWARD;
    if (webkit_web_view_is_loading(v)) st.flags |= YW_ST_LOADING;
    st.progress = (uint32_t)(webkit_web_view_get_estimated_load_progress(v) * 1000);
    win_write(a->win, &st, sizeof(st));
}

/* Все вкладки разом: их немного, а ядру так не надо собирать список по кускам. */
static void send_tabs(struct app* a) {
    if (a->win < 0) return;
    for (int i = 0; i < a->ntabs; ++i) {
        WebKitWebView* v = a->tabs[i]->view;
        const char* t = webkit_web_view_get_title(v);
        if (!t || !*t) t = webkit_web_view_get_uri(v);
        if (!t) t = "";
        uint32_t flags = webkit_web_view_is_loading(v) ? YW_TAB_LOADING : 0;
        uint32_t len = (uint32_t)strlen(t);
        if (len > 200) len = 200;
        struct yw_tab hdr = { YW_TAB, (uint32_t)i | (uint32_t)a->ntabs << 8 | (uint32_t)a->active << 16 | flags << 24, len };
        struct iovec io[2] = { { &hdr, sizeof(hdr) }, { (void*)t, len } };
        win_writev(a->win, io, 2);
    }
}

/* Окно показывает активную вкладку: её адрес, заголовок, кнопки. */
static void send_active(struct app* a) {
    WebKitWebView* v = cur(a)->view;
    const char* u = webkit_web_view_get_uri(v);
    send_str(a, YW_URL, u ? u : "");
    const char* t = webkit_web_view_get_title(v);
    send_str(a, YW_TITLE, t && *t ? t : "Ындекс");
    send_state(a);
    send_tabs(a);
}

/* Что набрали в строке адреса: адрес как есть, имя сайта - через https, иначе поиск. */
static char* make_uri(const char* t) {
    while (*t == ' ') ++t;
    /* Путь к файлу: ЫвакОС подставляет /home и /media в корень, адрес тот же, что в Файлах.
     * g_filename_to_uri экранирует пробелы и кириллицу. */
    if (t[0] == '/') {
        char* f = g_filename_to_uri(t, NULL, NULL);
        if (f) return f;
    }
    if (strstr(t, "://") || !strncmp(t, "about:", 6) || !strncmp(t, "data:", 5) || !strncmp(t, "file:", 5))
        return g_strdup(t);
    int dot = strchr(t, '.') != NULL, space = strchr(t, ' ') != NULL;
    if (dot && !space) return g_strconcat("https://", t, NULL);
    char* q = g_uri_escape_string(t, NULL, TRUE);
    char* u = g_strconcat("https://duckduckgo.com/html/?q=", q, NULL);
    g_free(q);
    return u;
}

static void on_uri(WebKitWebView* v, GParamSpec* ps, gpointer data) {
    struct tab* t = data;
    (void)ps;
    if (is_active(t)) { send_str(t->app, YW_URL, webkit_web_view_get_uri(v)); send_state(t->app); }
}

static void on_progress(WebKitWebView* v, GParamSpec* ps, gpointer data) {
    struct tab* t = data;
    (void)v; (void)ps;
    if (is_active(t)) send_state(t->app);
}

static void write_ppm(struct app* a, const uint8_t* px, int w, int h, int stride) {
    FILE* f = fopen(a->dump, "wb");
    if (!f) { perror(a->dump); return; }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const uint8_t* p = px + y * stride + x * 4;
            uint8_t rgb[3] = { p[2], p[1], p[0] };
            fwrite(rgb, 1, 3, f);
        }
    fclose(f);
    fprintf(stderr, "ywpe: кадр %dx%d записан в %s\n", w, h, a->dump);
}

static void on_shm(void* data, struct wpe_fdo_shm_exported_buffer* buf) {
    struct tab* t = data;
    struct app* a = t->app;
    struct wl_shm_buffer* shm = wpe_fdo_shm_exported_buffer_get_shm_buffer(buf);
    if (is_active(t)) {
        wl_shm_buffer_begin_access(shm);
        const uint8_t* px = wl_shm_buffer_get_data(shm);
        int w = wl_shm_buffer_get_width(shm), h = wl_shm_buffer_get_height(shm);
        int stride = wl_shm_buffer_get_stride(shm);
        ++a->frames;
        t->painted = 1;
        if (w != a->lastW || h != a->lastH) { fprintf(stderr, "ywpe: кадр %dx%d\n", w, h); a->lastW = w; a->lastH = h; }
        if (a->bench && a->benchStart && ++a->benchFrames % 30 == 0)
            fprintf(stderr, "ywpe: кадр %d на %.2f с\n", a->benchFrames, (double)(g_get_monotonic_time() - a->benchStart) / 1e6);
        if (a->win >= 0) {
            if (g_fp.sync || !queue_frame(a->win, px, w, h, stride)) {
                struct yw_frame hdr = { YW_FRAME, (uint32_t)w, (uint32_t)h, (uint32_t)stride };
                struct iovec io[2] = { { &hdr, sizeof(hdr) }, { (void*)px, (size_t)stride * h } };
                win_writev(a->win, io, 2);
            }
        } else if (a->dump && a->loaded && a->frames > 2) {
            write_ppm(a, px, w, h, stride);
            /* YWPE_DUMP_DELAY=секунд: снимок обновляется, выход по таймеру (для страниц,
             * которые доделывают работу после загрузки, например WebRTC). */
            if (!a->dumpDelay) g_main_loop_quit(a->loop);
        }
        wl_shm_buffer_end_access(shm);
    }
    wpe_view_backend_exportable_fdo_dispatch_release_shm_exported_buffer(t->exportable, buf);
    wpe_view_backend_exportable_fdo_dispatch_frame_complete(t->exportable);
}

static gboolean dump_done(gpointer data) {
    g_main_loop_quit(((struct app*)data)->loop);
    return G_SOURCE_REMOVE;
}

static gboolean bench_done(gpointer data) {
    struct app* a = data;
    double sec = (double)(g_get_monotonic_time() - a->benchStart) / 1e6;
    fprintf(stderr, "ywpe: замер %d кадров за %.1f с = %.1f кадр/с\n", a->benchFrames, sec, a->benchFrames / sec);
    printf("замер: %d кадров за %.1f с = %.1f кадр/с\n", a->benchFrames, sec, a->benchFrames / sec);
    fflush(stdout);
    g_main_loop_quit(a->loop);
    return G_SOURCE_REMOVE;
}

static void on_load(WebKitWebView* v, WebKitLoadEvent ev, gpointer data) {
    struct tab* t = data;
    struct app* a = t->app;
    if (ev == WEBKIT_LOAD_FINISHED) {
        a->loaded = 1;
        fprintf(stderr, "ywpe: загружено %s\n", webkit_web_view_get_uri(v));
        if (a->bench && !a->benchStart) {
            a->benchStart = g_get_monotonic_time();
            g_timeout_add_seconds((guint)a->bench, bench_done, a);
        }
    }
    if (is_active(t)) send_state(a);
    send_tabs(a);
}

static gboolean on_fail(WebKitWebView* v, WebKitLoadEvent ev, gchar* uri, GError* err, gpointer data) {
    (void)v; (void)ev; (void)data;
    fprintf(stderr, "ywpe: не загрузилось %s: %s\n", uri, err ? err->message : "?");
    return FALSE;
}

static void on_title(WebKitWebView* v, GParamSpec* ps, gpointer data) {
    struct tab* t = data;
    (void)ps;
    const char* s = webkit_web_view_get_title(v);
    if (is_active(t) && s && *s) send_str(t->app, YW_TITLE, s);
    send_tabs(t->app);
}

/* ---- страницы Ындекса: yvak://home, yvak://history ... ---- */

/* Запрос к ядру - путь файла, поэтому "/" в запросе экранируется: иначе слой Linux
 * разберёт его как папки. */
static char* page_path(const char* uri) {
    const char* rest = uri + strlen("yvak://");
    GString* p = g_string_new(PAGE_DIR);
    for (const char* c = rest; *c; ++c) {
        if (*c == '/' && (c[1] == 0 || c[1] == '?')) continue;      /* yvak://home/ */
        if (*c == '/') g_string_append(p, "%2F");
        else g_string_append_c(p, *c);
    }
    return g_string_free(p, FALSE);
}

static void on_yvak(WebKitURISchemeRequest* req, gpointer data) {
    (void)data;
    char* path = page_path(webkit_uri_scheme_request_get_uri(req));
    gchar* body = NULL;
    gsize len = 0;
    GError* err = NULL;
    if (!g_file_get_contents(path, &body, &len, &err)) {
        fprintf(stderr, "ywpe: нет страницы %s: %s\n", path, err ? err->message : "?");
        GError* e = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "Такой страницы у Ындекса нет");
        webkit_uri_scheme_request_finish_error(req, e);
        g_error_free(e);
        if (err) g_error_free(err);
        g_free(path);
        return;
    }
    int png = !strncmp(path + strlen(PAGE_DIR), "logo", 4);
    GInputStream* in = g_memory_input_stream_new_from_data(body, (gssize)len, g_free);
    WebKitURISchemeResponse* resp = webkit_uri_scheme_response_new(in, (gint64)len);
    webkit_uri_scheme_response_set_content_type(resp, png ? "image/png" : "text/html; charset=utf-8");
    webkit_uri_scheme_request_finish_with_response(req, resp);
    g_object_unref(resp);
    g_object_unref(in);
    g_free(path);
}

/* ---- полный экран ----
 * Страница (кнопка у видео, requestFullscreen) просит весь экран: окно ЫвакОС
 * разворачивается само, а WebKit сразу узнаёт, что вход состоялся. Без этого обработчика
 * WPE отказывал, и полноэкранные кнопки молчали. */
static bool on_fullscreen(void* data, bool enable) {
    struct tab* t = data;
    if (t->dead) return false;
    struct app* a = t->app;
    if (a->win >= 0) {
        struct yw_fullscreen m = { YW_FULLSCREEN, enable ? 1u : 0u };
        win_write(a->win, &m, sizeof(m));
    }
    /* Подтверждаем, когда придёт новый размер окна: если сказать раньше, WebKit рисует
     * полноэкранный слой в старом размере, и экран остаётся чёрным. */
    if (a->win >= 0) { a->fullPending = t; a->fullPendingOn = enable; }
    else if (enable) wpe_view_backend_dispatch_did_enter_fullscreen(t->backend);
    else wpe_view_backend_dispatch_did_exit_fullscreen(t->backend);
    return true;
}

/* ---- вкладки ---- */

static void destroy_backend(gpointer data) {
    wpe_view_backend_exportable_fdo_destroy(data);
}

/* Новой вкладке ещё нечего показать: вместо прежней страницы пустое окно. */
static void drop_frames(struct app* a, int blank) {
    if (a->win < 0) return;
    __atomic_add_fetch(&g_fp.gen, 1, __ATOMIC_ACQ_REL);
    uint32_t m[2] = { YW_BLANK, 0 };
    if (blank) win_write(a->win, m, sizeof(m));
}

/* ---- выпадающие списки (<select>) ---- */
static void menu_forget(struct app* a) {
    if (!a->menu) return;
    WebKitOptionMenu* m = a->menu;
    a->menu = NULL;
    g_signal_handlers_disconnect_by_data(m, a);
    webkit_option_menu_close(m);
    g_object_unref(m);
}

static void on_menu_close(WebKitOptionMenu* m, gpointer data) {
    struct app* a = data;
    if (m != a->menu) return;
    struct yw_options hdr = { YW_OPTIONS, 0, 0, 0 };
    win_write(a->win, &hdr, sizeof(hdr));
    menu_forget(a);
}

static uint32_t pack(int lo, int hi) {
    lo = lo < 0 ? 0 : lo > 65535 ? 65535 : lo;
    hi = hi < 0 ? 0 : hi > 65535 ? 65535 : hi;
    return (uint32_t)lo | (uint32_t)hi << 16;
}

static gboolean on_option_menu(WebKitWebView* v, WebKitOptionMenu* m, WebKitRectangle* r, gpointer data) {
    struct tab* t = data;
    struct app* a = t->app;
    (void)v;
    if (a->win < 0 || !is_active(t)) return FALSE;
    menu_forget(a);
    GString* s = g_string_new(NULL);
    guint n = webkit_option_menu_get_n_items(m);
    for (guint i = 0; i < n; ++i) {
        WebKitOptionMenuItem* it = webkit_option_menu_get_item(m, i);
        int flags = (webkit_option_menu_item_is_selected(it) ? YW_OPT_SELECTED : 0) | (webkit_option_menu_item_is_enabled(it) ? 0 : YW_OPT_DISABLED) |
                    (webkit_option_menu_item_is_group_label(it) ? YW_OPT_GROUP : 0) | (webkit_option_menu_item_is_group_child(it) ? YW_OPT_CHILD : 0);
        const char* label = webkit_option_menu_item_get_label(it);
        if (!label) label = "";
        if (s->len + strlen(label) + 2 > YW_OPT_BYTES) break;
        g_string_append_c(s, (char)('@' + flags));
        for (; *label; ++label) g_string_append_c(s, *label == '\n' || *label == '\r' ? ' ' : *label);
        g_string_append_c(s, '\n');
    }
    a->menu = g_object_ref(m);
    g_signal_connect(m, "close", G_CALLBACK(on_menu_close), a);
    struct yw_options hdr = { YW_OPTIONS, pack(r->x, r->y), pack(r->width, r->height), (uint32_t)s->len };
    struct iovec io[2] = { { &hdr, sizeof(hdr) }, { s->str, s->len } };
    win_writev(a->win, io, 2);
    g_string_free(s, TRUE);
    return TRUE;
}

static void on_option(struct app* a, uint32_t key) {
    if (!a->menu) return;
    if (key != YW_OPT_NONE && key < webkit_option_menu_get_n_items(a->menu)) webkit_option_menu_activate_item(a->menu, key);
    menu_forget(a);
}

static void show_tab(struct app* a, int i) {
    menu_forget(a);
    if (a->tabs[i] != cur(a) || !a->tabs[i]->painted) drop_frames(a, !a->tabs[i]->painted);
    for (int k = 0; k < a->ntabs; ++k)
        if (k != i) wpe_view_backend_remove_activity_state(a->tabs[k]->backend, VISIBLE);
    a->active = i;
    struct tab* t = a->tabs[i];
    wpe_view_backend_dispatch_set_size(t->backend, a->width, a->height);
    wpe_view_backend_add_activity_state(t->backend, VISIBLE);
    send_active(a);
}

static struct tab* new_tab(struct app* a, WebKitWebView* related);

/* Микрофон для звонков (Зум, Телемост): страница спрашивает доступ - даём звук, камеру нет
 * (её у нас и нет). Прочие запросы (уведомления, место) пока отклоняем. */
static gboolean on_permission(WebKitWebView* v, WebKitPermissionRequest* req, gpointer data) {
    (void)v; (void)data;
    if (WEBKIT_IS_USER_MEDIA_PERMISSION_REQUEST(req)) {
        WebKitUserMediaPermissionRequest* um = WEBKIT_USER_MEDIA_PERMISSION_REQUEST(req);
        gboolean audio = webkit_user_media_permission_is_for_audio_device(um);
        gboolean video = webkit_user_media_permission_is_for_video_device(um);
        fprintf(stderr, "ywpe: страница просит %s%s\n", audio ? "микрофон" : "", video ? " камеру" : "");
        if (audio) { webkit_permission_request_allow(req); return TRUE; }
    }
    if (WEBKIT_IS_DEVICE_INFO_PERMISSION_REQUEST(req)) { webkit_permission_request_allow(req); return TRUE; }
    webkit_permission_request_deny(req);
    return TRUE;
}

static WebKitWebView* on_create(WebKitWebView* v, WebKitNavigationAction* nav, gpointer data) {
    struct tab* t = data;
    (void)nav;
    struct tab* n = new_tab(t->app, v);
    if (!n) return NULL;
    show_tab(t->app, t->app->ntabs - 1);
    return n->view;
}

static void close_tab(struct app* a, int i);

static void on_close(WebKitWebView* v, gpointer data) {
    struct tab* t = data;
    (void)v;
    for (int i = 0; i < t->app->ntabs; ++i) if (t->app->tabs[i] == t) { close_tab(t->app, i); return; }
}

/* related - вкладка, из которой открыли (window.open, target=_blank): с ней общие куки
 * и процесс, иначе сайты со входом теряют сессию. */
static struct tab* make_tab(struct app* a, WebKitWebView* related) {
    struct tab* t = g_new0(struct tab, 1);
    static struct wpe_view_backend_exportable_fdo_client client = { .export_shm_buffer = on_shm };
    t->app = a;
    t->exportable = wpe_view_backend_exportable_fdo_create(&client, t, a->width, a->height);
    t->backend = wpe_view_backend_exportable_fdo_get_view_backend(t->exportable);
    wpe_view_backend_set_fullscreen_handler(t->backend, on_fullscreen, t);
    WebKitWebViewBackend* vb = webkit_web_view_backend_new(t->backend, destroy_backend, t->exportable);
    t->view = related
        ? WEBKIT_WEB_VIEW(g_object_new(WEBKIT_TYPE_WEB_VIEW, "backend", vb, "related-view", related, "settings", a->settings,
                                       "website-policies", a->policies, NULL))
        : WEBKIT_WEB_VIEW(g_object_new(WEBKIT_TYPE_WEB_VIEW, "backend", vb, "settings", a->settings,
                                       "website-policies", a->policies, NULL));
    /* Кадр в пикселях экрана, а страница в точках: на 200% увеличение 2 (резко, без растяжки). */
    if (a->scale > 1) webkit_web_view_set_zoom_level(t->view, (double)a->scale);
    g_signal_connect(t->view, "load-changed", G_CALLBACK(on_load), t);
    g_signal_connect(t->view, "load-failed", G_CALLBACK(on_fail), t);
    g_signal_connect(t->view, "notify::title", G_CALLBACK(on_title), t);
    g_signal_connect(t->view, "notify::uri", G_CALLBACK(on_uri), t);
    g_signal_connect(t->view, "notify::estimated-load-progress", G_CALLBACK(on_progress), t);
    g_signal_connect(t->view, "create", G_CALLBACK(on_create), t);
    g_signal_connect(t->view, "close", G_CALLBACK(on_close), t);
    g_signal_connect(t->view, "permission-request", G_CALLBACK(on_permission), t);
    g_signal_connect(t->view, "show-option-menu", G_CALLBACK(on_option_menu), t);
    return t;
}

static struct tab* new_tab(struct app* a, WebKitWebView* related) {
    if (a->ntabs >= YW_MAX_TABS) return NULL;
    return a->tabs[a->ntabs++] = make_tab(a, related);
}

/* Процесс страницы стартует заметное время, поэтому следующая новая вкладка готовится
 * заранее, пока браузер ничем не занят. На машинах с малой памятью этого не делаем. */
#define SPARE_MIN_BYTES (6ull << 30)
#define SPARE_DELAY_MS 1500
static gboolean make_spare(gpointer data) {
    struct app* a = data;
    if (a->spare) return G_SOURCE_REMOVE;
    a->spare = make_tab(a, NULL);
    webkit_web_view_load_uri(a->spare->view, HOME_URI);
    return G_SOURCE_REMOVE;
}
static void plan_spare(struct app* a) {
    static int enough = -1;
    if (enough < 0) enough = (uint64_t)sysconf(_SC_PHYS_PAGES) * (uint64_t)sysconf(_SC_PAGESIZE) >= SPARE_MIN_BYTES;
    if (enough && a->win >= 0 && !a->bench) g_timeout_add(SPARE_DELAY_MS, make_spare, a);
}

static void open_home_tab(struct app* a) {
    if (a->ntabs >= YW_MAX_TABS) return;
    struct tab* t = a->spare;
    a->spare = NULL;
    if (t) {
        a->tabs[a->ntabs++] = t;
        webkit_web_view_reload(t->view);        /* журнал и закладки могли измениться */
    } else {
        t = new_tab(a, NULL);
        webkit_web_view_load_uri(t->view, HOME_URI);
    }
    show_tab(a, a->ntabs - 1);
    plan_spare(a);
}

/* Последняя вкладка закрывается вместе с окном, как в любом браузере. */
static void close_tab(struct app* a, int i) {
    if (i < 0 || i >= a->ntabs) return;
    if (a->ntabs == 1) { g_main_loop_quit(a->loop); return; }
    struct tab* t = a->tabs[i];
    for (int k = i; k + 1 < a->ntabs; ++k) a->tabs[k] = a->tabs[k + 1];
    --a->ntabs;
    int next = a->active;
    if (i < a->active) --next;
    else if (i == a->active && next >= a->ntabs) next = a->ntabs - 1;
    /* Саму запись не освобождаю: вид мог остаться у WebKit, а его вид WPE держит t как
     * данные клиента. Это десятки байт на закрытую вкладку. */
    g_signal_handlers_disconnect_by_data(t->view, t);
    wpe_view_backend_remove_activity_state(t->backend, VISIBLE);
    t->dead = 1;
    g_object_unref(t->view);       /* вид WPE уничтожит destroy_backend */
    show_tab(a, next);
}

/* ---- ввод из окна ЫвакОС ---- */
static void send_key(struct app* a, const struct yw_event* e) {
    struct wpe_input_keyboard_event k = { e->time, e->key, e->code, e->pressed != 0, e->mods };
    wpe_view_backend_dispatch_keyboard_event(cur(a)->backend, &k);
}

static void on_tab_event(struct app* a, const struct yw_event* e) {
    if (e->key == YW_TAB_NEW) {
        open_home_tab(a);
    } else if (e->key == YW_TAB_SELECT && e->x >= 0 && e->x < a->ntabs) {
        show_tab(a, e->x);
    } else if (e->key == YW_TAB_CLOSE) {
        close_tab(a, e->x);
    }
}

static void on_zoom(struct app* a, const struct yw_event* e) {
    static double base = 1.0;
    WebKitWebView* v = cur(a)->view;
    double z = webkit_web_view_get_zoom_level(v);
    if (e->key == YW_ZOOM_BEGIN) { base = z; return; }
    if (e->key == YW_ZOOM_UPDATE) z = base * e->x / 1000.0;
    else if (e->key == YW_ZOOM_IN) z *= 1.1;
    else if (e->key == YW_ZOOM_OUT) z /= 1.1;
    else if (e->key == YW_ZOOM_RESET) z = a->scale;      /* 100% - в точках экрана */
    if (z < 0.3 * a->scale) z = 0.3 * a->scale;
    if (z > 5.0 * a->scale) z = 5.0 * a->scale;
    webkit_web_view_set_zoom_level(v, z);
}

static void on_event(struct app* a, const struct yw_event* e) {
    struct wpe_view_backend* be = cur(a)->backend;
    WebKitWebView* v = cur(a)->view;
    switch (e->type) {
    case YW_EV_MOTION: {
        struct wpe_input_pointer_event p = { wpe_input_pointer_event_type_motion, e->time, e->x, e->y, 0, 0, e->mods };
        wpe_view_backend_dispatch_pointer_event(be, &p);
        break;
    }
    case YW_EV_BUTTON: {
        struct wpe_input_pointer_event p = { wpe_input_pointer_event_type_button, e->time, e->x, e->y, e->key, e->pressed, e->mods };
        wpe_view_backend_dispatch_pointer_event(be, &p);
        break;
    }
    case YW_EV_WHEEL: {
        /* Щелчки колеса, как у cog: ось 0 - вертикаль, 1 - горизонталь, плюс - вверх/влево. */
        if (e->dy) {
            struct wpe_input_axis_event w = { wpe_input_axis_event_type_motion, e->time, e->x, e->y, 0, e->dy, e->mods };
            wpe_view_backend_dispatch_axis_event(be, &w);
        }
        if (e->dx) {
            struct wpe_input_axis_event w = { wpe_input_axis_event_type_motion, e->time, e->x, e->y, 1, e->dx, e->mods };
            wpe_view_backend_dispatch_axis_event(be, &w);
        }
        break;
    }
    case YW_EV_KEY: send_key(a, e); break;
    case YW_EV_OPTION: on_option(a, e->key); break;
    case YW_EV_RESIZE:
        a->width = e->x; a->height = e->y;
        fprintf(stderr, "ywpe: размер %dx%d\n", a->width, a->height);
        /* Скрытым тоже: вернутся к активной уже нужного размера. */
        for (int i = 0; i < a->ntabs; ++i) wpe_view_backend_dispatch_set_size(a->tabs[i]->backend, a->width, a->height);
        if (a->fullPending && !a->fullPending->dead) {
            if (a->fullPendingOn) wpe_view_backend_dispatch_did_enter_fullscreen(a->fullPending->backend);
            else wpe_view_backend_dispatch_did_exit_fullscreen(a->fullPending->backend);
        }
        a->fullPending = NULL;
        break;
    case YW_EV_TEXT:
        if (e->len <= sizeof(e->text) && a->textLen + (int)e->len < (int)sizeof(a->text) - 1) {
            memcpy(a->text + a->textLen, e->text, e->len);
            a->textLen += (int)e->len;
        }
        break;
    case YW_EV_NAVIGATE: {
        a->text[a->textLen] = 0;
        char* u = make_uri(a->text);
        a->textLen = 0;
        if (*u) webkit_web_view_load_uri(v, u);
        g_free(u);
        break;
    }
    case YW_EV_STOP: webkit_web_view_stop_loading(v); break;
    case YW_EV_TOUCH: on_touch(a, e); break;
    case YW_EV_ZOOM: on_zoom(a, e); break;
    case YW_EV_BACK: webkit_web_view_go_back(v); break;
    case YW_EV_FORWARD: webkit_web_view_go_forward(v); break;
    case YW_EV_RELOAD: webkit_web_view_reload(v); break;
    case YW_EV_TAB: on_tab_event(a, e); break;
    case YW_EV_LEAVE_FULLSCREEN: wpe_view_backend_dispatch_request_exit_fullscreen(be); break;
    case YW_EV_CLOSE: g_main_loop_quit(a->loop); break;
    }
}

static gboolean on_window(GIOChannel* ch, GIOCondition cond, gpointer data) {
    struct app* a = data;
    (void)ch;
    if (cond & (G_IO_HUP | G_IO_ERR)) { g_main_loop_quit(a->loop); return FALSE; }
    struct yw_event ev[32];
    ssize_t n = read(a->win, ev, sizeof(ev));
    if (n <= 0) { g_main_loop_quit(a->loop); return FALSE; }
    static int debug = -1;
    if (debug < 0) debug = getenv("YWPE_DEBUG") != NULL;
    for (int i = 0; i < (int)(n / sizeof(ev[0])); ++i) {
        if (debug && ev[i].type != YW_EV_MOTION)
            fprintf(stderr, "ywpe: событие %u x=%d y=%d key=%u pressed=%u dy=%d\n", ev[i].type, ev[i].x, ev[i].y, ev[i].key, ev[i].pressed, ev[i].dy);
        if (ev[i].type == YW_EV_CLOSE) { g_main_loop_quit(a->loop); return FALSE; }
        on_event(a, &ev[i]);
    }
    return TRUE;
}

int main(int argc, char** argv) {
    struct app a = { 0 };
    a.width = 1024; a.height = 700; a.win = -1; a.scale = 1;
    if (!isatty(2)) {                       /* в ЫвакОС терминала нет: журнал в /tmp/ywpe.log */
        int lf = open("/tmp/ywpe.log", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (lf >= 0) { dup2(lf, 2); close(lf); }
    }
    g_fp.sync = getenv("YWPE_SYNC") != NULL;   /* для сравнения: кадр в ядро прямо из обработчика */
    const char* sc = getenv("YVAK_SCALE");
    if (sc && atoi(sc) > 1 && atoi(sc) <= 4) a.scale = atoi(sc);
    const char* uri = NULL;
    uint32_t flags = 0;
    int benchWin = 0;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "-c")) flags |= YW_CHROME;
        else if (!strcmp(argv[i], "-w") && i + 1 < argc) a.width = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-h") && i + 1 < argc) a.height = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-b") && i + 1 < argc) a.bench = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-B") && i + 1 < argc) { a.bench = atoi(argv[++i]); benchWin = 1; }
        else uri = argv[i];
    }
    if (!uri && !(flags & YW_CHROME)) { fprintf(stderr, "ywpe [-c] [-b|-B секунд] [-w ширина] [-h высота] [адрес]\n"); return 2; }
    a.dump = getenv("YWPE_DUMP");
    if (a.dump && getenv("YWPE_DUMP_DELAY")) a.dumpDelay = atoi(getenv("YWPE_DUMP_DELAY"));
    if (!a.bench && getenv("YWPE_BENCH")) a.bench = atoi(getenv("YWPE_BENCH")) > 0 ? atoi(getenv("YWPE_BENCH")) : 10;
    if (!a.dump && (!a.bench || benchWin)) {
        a.win = open("/dev/yvak/window", O_RDWR);
        if (a.win < 0) { perror("ywpe: /dev/yvak/window"); return 1; }
        a.width *= a.scale; a.height *= a.scale;
        struct yw_open o = { YW_OPEN, (uint32_t)a.width, (uint32_t)a.height, flags };
        write(a.win, &o, sizeof(o));
    }
    setenv("WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS", "1", 0);
    wpe_loader_init("libWPEBackend-fdo-1.0.so.1");
    if (!wpe_fdo_initialize_shm()) { fprintf(stderr, "ywpe: WPEBackend-fdo без SHM\n"); return 1; }

    WebKitWebContext* ctx = webkit_web_context_get_default();
    webkit_web_context_register_uri_scheme(ctx, "yvak", on_yvak, &a, NULL);
    webkit_security_manager_register_uri_scheme_as_secure(webkit_web_context_get_security_manager(ctx), "yvak");

    a.settings = webkit_settings_new();
    /* Видео со звуком стартует само (autoplay): урок с роликом на панели не должен ждать
     * касания. Без этого WebKit останавливал ролик со звуком на первом кадре. */
    a.policies = webkit_website_policies_new_with_policies("autoplay", WEBKIT_AUTOPLAY_ALLOW, NULL);
    webkit_settings_set_enable_developer_extras(a.settings, FALSE);
    webkit_settings_set_enable_fullscreen(a.settings, TRUE);
    /* Звонки в браузере: getUserMedia и WebRTC. Если WebKit собран без них, настройки просто
     * ничего не меняют, и страница скажет, что браузер не поддерживается. */
    webkit_settings_set_enable_media_stream(a.settings, TRUE);
    webkit_settings_set_enable_mock_capture_devices(a.settings, getenv("YWPE_MOCK_MIC") != NULL);
    g_object_set(a.settings, "enable-webrtc", TRUE, NULL);
    webkit_settings_set_enable_media(a.settings, TRUE);
    /* Сайт из папки на диске: fetch и XHR к соседним файлам (JSON, тексты), как с сервера.
     * Скрипты, стили, картинки и видео по тегам грузятся и без этого. */
    webkit_settings_set_allow_file_access_from_file_urls(a.settings, TRUE);
    struct tab* first = new_tab(&a, NULL);
    a.active = 0;
    wpe_view_backend_add_activity_state(first->backend, VISIBLE);
    WebKitWebView* view = first->view;
    gchar* html = NULL;
    if (a.bench && uri && uri[0] == '/' && g_file_get_contents(uri, &html, NULL, NULL)) {
        /* Замер со страницей с диска: как HTML (базы MIME в корне может не быть). */
        char* base = g_strconcat("file://", uri, NULL);
        webkit_web_view_load_html(view, html, base);
        g_free(base);
        g_free(html);
    } else if (uri) {
        char* u = make_uri(uri);
        webkit_web_view_load_uri(view, u);
        g_free(u);
    } else webkit_web_view_load_uri(view, HOME_URI);

    a.loop = g_main_loop_new(NULL, FALSE);
    if (a.win >= 0) {
        send_tabs(&a);
        if (flags & YW_CHROME) plan_spare(&a);
        GIOChannel* ch = g_io_channel_unix_new(a.win);
        g_io_add_watch(ch, G_IO_IN | G_IO_HUP | G_IO_ERR, on_window, &a);
    }
    if (a.dumpDelay > 0) g_timeout_add_seconds((guint)a.dumpDelay, dump_done, &a);
    g_main_loop_run(a.loop);
    return 0;
}
