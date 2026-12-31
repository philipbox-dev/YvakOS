// Камера USB для стенда: 1280x720 MJPEG без таблиц Хаффмана, плюс микрофон с тоном 1 кГц.
// usbcam СОКЕТ ПАПКА  - ждёт QEMU на СОКЕТ, кадры берёт из ПАПКА/000.jpg и дальше по кругу.
//   gcc -O2 -o usbcam usbcam.c -lusbredirparser -lm
//   QEMU: -chardev socket,id=cam,path=СОКЕТ -device usb-redir,chardev=cam,bus=xhci.0
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <usbredirparser.h>

enum { EP_CAM = 0x81, EP_MIC = 0x82, PACKET = 3 * 1024, HEAD = 2, FPS = 30, MAX_PICS = 200 };
static struct usbredirparser *par;
static int sock;
static uint8_t alts[4], conf[1024], probe[48];
static int conf_len, cam_on, mic_on;
static struct { uint8_t *d; int n; } pic[MAX_PICS];
static int npic;

static void put(const uint8_t *d, int n) { memcpy(conf + conf_len, d, n); conf_len += n; }
#define D(...) do { uint8_t t[] = { __VA_ARGS__ }; put(t, sizeof t); } while (0)
#define L4(v) (uint8_t)(v), (uint8_t)((v) >> 8), (uint8_t)((v) >> 16), (uint8_t)((v) >> 24)
static void build(void) {
    D(9, 2, 0, 0, 4, 1, 0, 0x80, 250);
    D(8, 11, 0, 2, 14, 3, 0, 0);
    D(9, 4, 0, 0, 0, 14, 1, 0, 0);
    D(13, 0x24, 1, 0, 1, 13 + 18 + 9, 0, L4(48000000), 1, 1);
    D(18, 0x24, 2, 1, 1, 2, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0);
    D(9, 0x24, 3, 2, 1, 1, 0, 1, 0);
    D(9, 4, 1, 0, 0, 14, 2, 0, 0);
    D(14, 0x24, 1, 1, 14 + 11 + 30, 0, EP_CAM, 0, 2, 0, 0, 0, 1, 0);
    D(11, 0x24, 6, 1, 1, 0, 1, 0, 0, 0, 0);
    D(30, 0x24, 7, 1, 0, 1280 & 255, 1280 >> 8, 720 & 255, 720 >> 8, L4(100000000), L4(200000000), L4(1843200), L4(333333), 1, L4(333333));
    D(9, 4, 1, 1, 1, 14, 2, 0, 0); D(7, 5, EP_CAM, 5, 0x00, 0x04, 1);
    D(9, 4, 1, 2, 1, 14, 2, 0, 0); D(7, 5, EP_CAM, 5, 0x00, 0x14, 1);
    D(8, 11, 2, 2, 1, 0, 0, 0);
    D(9, 4, 2, 0, 0, 1, 1, 0, 0);
    D(9, 0x24, 1, 0, 1, 30, 0, 1, 3);
    D(12, 0x24, 2, 1, 1, 2, 0, 1, 0, 0, 0, 0);
    D(9, 0x24, 3, 2, 1, 1, 0, 1, 0);
    D(9, 4, 3, 0, 0, 1, 2, 0, 0);
    D(9, 4, 3, 1, 1, 1, 2, 0, 0);
    D(7, 0x24, 1, 2, 1, 1, 0);
    D(11, 0x24, 2, 1, 1, 2, 16, 1, 0x80, 0xBB, 0);
    D(9, 5, EP_MIC, 5, 100, 0, 4, 0, 0);
    D(7, 0x25, 1, 0, 0, 0, 0);
    conf[2] = conf_len; conf[3] = conf_len >> 8;
}
static const uint8_t DEV[18] = { 18, 1, 0, 2, 0xEF, 2, 1, 64, 0x34, 0x12, 0xCA, 0xCA, 0, 1, 0, 1, 0, 1 };

static void info(void) {
    struct usb_redir_interface_info_header ii = { .interface_count = 4 };
    struct usb_redir_ep_info_header ep;
    static const uint8_t c[4][3] = { { 14, 1, 0 }, { 14, 2, 0 }, { 1, 1, 0 }, { 1, 2, 0 } };
    for (int i = 0; i < 4; ++i) { ii.interface[i] = i; ii.interface_class[i] = c[i][0]; ii.interface_subclass[i] = c[i][1]; }
    memset(&ep, 0, sizeof ep);
    for (int i = 0; i < 32; ++i) ep.type[i] = usb_redir_type_invalid;
    ep.type[0] = ep.type[16] = usb_redir_type_control;
    ep.max_packet_size[0] = ep.max_packet_size[16] = 64;
    if (alts[1]) { ep.type[17] = usb_redir_type_iso; ep.interval[17] = 1; ep.interface[17] = 1; ep.max_packet_size[17] = alts[1] == 2 ? 0x1400 : 0x400; }
    if (alts[3]) { ep.type[18] = usb_redir_type_iso; ep.interval[18] = 4; ep.interface[18] = 3; ep.max_packet_size[18] = 100; }
    usbredirparser_send_interface_info(par, &ii);
    usbredirparser_send_ep_info(par, &ep);
}
static void on_log(void *p, int l, const char *m) { (void)p; if (l <= usbredirparser_warning) fprintf(stderr, "%s\n", m); }
static int on_read(void *p, uint8_t *d, int n) { (void)p; int r = read(sock, d, n); return r > 0 ? r : r < 0 && errno == EAGAIN ? 0 : -1; }
static int on_write(void *p, uint8_t *d, int n) { (void)p; int r = write(sock, d, n); return r >= 0 ? r : errno == EAGAIN ? 0 : -1; }
static void on_hello(void *p, struct usb_redir_hello_header *h) {
    (void)p; (void)h;
    struct usb_redir_device_connect_header c = { .speed = usb_redir_speed_high, .device_class = 0xEF, .device_subclass = 2, .device_protocol = 1, .vendor_id = 0x1234, .product_id = 0xCACA, .device_version_bcd = 0x100 };
    info();
    usbredirparser_send_device_connect(par, &c);
}
static void on_reset(void *p) { (void)p; cam_on = mic_on = 0; memset(alts, 0, sizeof alts); }
static void on_conf(void *p, uint64_t id, struct usb_redir_set_configuration_header *h) {
    (void)p; struct usb_redir_configuration_status_header s = { .status = 0, .configuration = h->configuration };
    memset(alts, 0, sizeof alts); info(); usbredirparser_send_configuration_status(par, id, &s);
}
static void on_getconf(void *p, uint64_t id) { (void)p; struct usb_redir_configuration_status_header s = { 0, 1 }; usbredirparser_send_configuration_status(par, id, &s); }
static void on_alt(void *p, uint64_t id, struct usb_redir_set_alt_setting_header *h) {
    (void)p; struct usb_redir_alt_setting_status_header s = { .status = 0, .interface = h->interface, .alt = h->alt };
    printf("интерфейс %d, настройка %d\n", h->interface, h->alt);
    if (h->interface < 4) alts[h->interface] = h->alt;
    if (h->interface == 1) cam_on = 0;
    info(); usbredirparser_send_alt_setting_status(par, id, &s);
}
static void on_getalt(void *p, uint64_t id, struct usb_redir_get_alt_setting_header *h) { (void)p; struct usb_redir_alt_setting_status_header s = { 0, h->interface, alts[h->interface & 3] }; usbredirparser_send_alt_setting_status(par, id, &s); }
static void on_start(void *p, uint64_t id, struct usb_redir_start_iso_stream_header *h) {
    (void)p; struct usb_redir_iso_stream_status_header s = { .status = 0, .endpoint = h->endpoint };
    printf("поток %02x пошёл\n", h->endpoint);
    if (h->endpoint == EP_CAM) cam_on = 1; else mic_on = 1;
    usbredirparser_send_iso_stream_status(par, id, &s);
}
static void on_stop(void *p, uint64_t id, struct usb_redir_stop_iso_stream_header *h) {
    (void)p; struct usb_redir_iso_stream_status_header s = { .status = 0, .endpoint = h->endpoint };
    printf("поток %02x остановлен\n", h->endpoint);
    if (h->endpoint == EP_CAM) cam_on = 0; else mic_on = 0;
    usbredirparser_send_iso_stream_status(par, id, &s);
}
static void on_control(void *p, uint64_t id, struct usb_redir_control_packet_header *h, uint8_t *d, int n) {
    (void)p;
    const uint8_t *out = NULL; int len = 0; uint8_t str[64];
    h->status = usb_redir_success;
    if (h->requesttype == 0x80 && h->request == 6) {
        int t = h->value >> 8, i = h->value & 255;
        if (t == 1) out = DEV, len = 18;
        else if (t == 2) out = conf, len = conf_len;
        else if (t == 3) {
            const char *s = "Stend Cam"; len = i ? 2 + 2 * (int)strlen(s) : 4; memset(str, 0, sizeof str); str[0] = len; str[1] = 3;
            if (!i) str[2] = 9, str[3] = 4; else for (int k = 0; s[k]; ++k) str[2 + k * 2] = s[k];
            out = str;
        }
    } else if (h->requesttype == 0x21 && h->index == 1 && n <= 48) {      // SET_CUR probe и commit
        memcpy(probe, d, n);
        uint32_t frame = 1843200, pay = PACKET; memcpy(probe + 18, &frame, 4); memcpy(probe + 22, &pay, 4);
        printf("%s: формат %d кадр %d\n", h->value == 0x100 ? "проба" : "согласие", probe[2], probe[3]);
    } else if (h->requesttype == 0xA1 && h->index == 1) out = probe, len = 26;
    if ((h->requesttype & 0x80) && !out) h->status = usb_redir_stall;
    if (h->requesttype & 0x80) { if (len > h->length) len = h->length; h->length = len; usbredirparser_send_control_packet(par, id, h, (uint8_t *)out, len); }
    else usbredirparser_send_control_packet(par, id, h, NULL, 0);
    if (d) usbredirparser_free_packet_data(par, d);
}
static void on_cancel(void *p, uint64_t id) { (void)p; (void)id; }
static void on_none(void *p) { (void)p; }

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void iso(uint8_t ep, uint8_t *d, int n) {
    static uint64_t seq;
    struct usb_redir_iso_packet_header h = { .endpoint = ep, .status = 0, .length = n };
    usbredirparser_send_iso_packet(par, seq++, &h, d, n);
}
int main(int c, char **v) {
    if (c < 3) return 1;
    setvbuf(stdout, NULL, _IOLBF, 0);
    for (; npic < MAX_PICS; ++npic) {
        char f[600]; snprintf(f, sizeof f, "%s/%03d.jpg", v[2], npic);
        FILE *h = fopen(f, "rb"); if (!h) break;
        fseek(h, 0, SEEK_END); int n = ftell(h); rewind(h);
        uint8_t *a = malloc(n), *b = malloc(n); if (fread(a, 1, n, h) != (size_t)n) return 1; fclose(h);
        int i = 2, o = 2; b[0] = 0xFF; b[1] = 0xD8;
        while (a[i + 1] != 0xDA) { int l = 2 + (a[i + 2] << 8 | a[i + 3]); if (a[i + 1] != 0xC4) { memcpy(b + o, a + i, l); o += l; } i += l; }
        memcpy(b + o, a + i, n - i); pic[npic].d = b; pic[npic].n = o + n - i; free(a);
    }
    printf("кадров %d\n", npic); if (!npic) return 1;
    build();
    struct sockaddr_un a = { .sun_family = AF_UNIX }; strncpy(a.sun_path, v[1], sizeof a.sun_path - 1); unlink(v[1]);
    int ls = socket(AF_UNIX, SOCK_STREAM, 0); if (bind(ls, (void *)&a, sizeof a) || listen(ls, 1)) { perror("сокет"); return 1; }
    sock = accept(ls, NULL, NULL); fcntl(sock, F_SETFL, O_NONBLOCK);
    par = usbredirparser_create();
    par->log_func = on_log; par->read_func = on_read; par->write_func = on_write;
    par->hello_func = on_hello; par->reset_func = on_reset;
    par->set_configuration_func = on_conf; par->get_configuration_func = on_getconf; par->set_alt_setting_func = on_alt; par->get_alt_setting_func = on_getalt;
    par->start_iso_stream_func = on_start; par->stop_iso_stream_func = on_stop; par->control_packet_func = on_control; par->cancel_data_packet_func = on_cancel;
    par->device_disconnect_ack_func = on_none;
    uint32_t caps[USB_REDIR_CAPS_SIZE] = { 0 };
    usbredirparser_caps_set_cap(caps, usb_redir_cap_connect_device_version); usbredirparser_caps_set_cap(caps, usb_redir_cap_ep_info_max_packet_size); usbredirparser_caps_set_cap(caps, usb_redir_cap_64bits_ids); usbredirparser_caps_set_cap(caps, usb_redir_cap_32bits_bulk_length);
    usbredirparser_init(par, "usbcam", caps, USB_REDIR_CAPS_SIZE, usbredirparser_fl_usb_host);
    int at = 0, k = 0, fid = 0; double cam = 0, mic = 0, frame = 0; long tone = 0;
    for (;;) {
        struct pollfd f = { sock, POLLIN | (usbredirparser_has_data_to_write(par) ? POLLOUT : 0), 0 };
        poll(&f, 1, 1);
        if ((f.revents & (POLLIN | POLLHUP)) && usbredirparser_do_read(par)) break;
        double t = now();
        if (!cam_on) cam = frame = t, at = 0;
        // Интервал 125 мкс. Кадр режется на пакеты, до следующего кадра идут пустые заголовки.
        while (cam_on && cam < t) {
            uint8_t b[PACKET]; int size = alts[1] == 2 ? PACKET : 1024, n = 0;
            cam += 125e-6; b[0] = HEAD; b[1] = 0x80 | fid;
            if (cam >= frame) {
                n = pic[k].n - at; if (n > size - HEAD) n = size - HEAD;
                memcpy(b + HEAD, pic[k].d + at, n); at += n;
                if (at == pic[k].n) { b[1] |= 2; at = 0; fid ^= 1; k = (k + 1) % npic; frame += 1.0 / FPS; }
            }
            iso(EP_CAM, b, HEAD + n);
        }
        if (!mic_on) mic = t;
        while (mic_on && mic < t) { int16_t s[48]; for (int i = 0; i < 48; ++i) s[i] = 8000 * sin(tone++ * 2 * M_PI / 48); mic += 1e-3; iso(EP_MIC, (uint8_t *)s, 96); }
        if (usbredirparser_has_data_to_write(par) && usbredirparser_do_write(par)) break;
    }
    return 0;
}
