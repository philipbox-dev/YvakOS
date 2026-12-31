// Адаптер Bluetooth для стенда: USB (usbredir) с одной стороны, байты HCI (H4) с другой.
// usbbt СОКЕТ_QEMU СОКЕТ_HCI [full]  - full: полная скорость, пакеты по 16 и 64 байта, как у старых адаптеров.
//   gcc -O2 -o usbbt usbbt.c -lusbredirparser      Сам адаптер и клавиатура: tools/stend/btkeys.py
//   QEMU: -chardev socket,id=bt,path=СОКЕТ_QEMU -device usb-redir,chardev=bt,bus=xhci.0
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <usbredirparser.h>

enum { EVT = 0x81, IN = 0x82, OUT = 0x02, Q = 256 };
static struct usbredirparser *par;
static int sock, hci, full, intr_on, evt_mps, bulk_mps;
static uint8_t conf[] = { 9, 2, 39, 0, 1, 1, 0, 0xE0, 50, 9, 4, 0, 0, 3, 0xE0, 1, 1, 0,
    7, 5, EVT, 3, 16, 0, 1, 7, 5, OUT, 2, 64, 0, 0, 7, 5, IN, 2, 64, 0, 0 };
static uint8_t dev[18] = { 18, 1, 0, 2, 0xE0, 1, 1, 64, 0x34, 0x12, 0xB7, 0xB7, 0, 1, 0, 0, 0, 1 };
static struct { uint8_t d[2048]; int n, at; } evq[Q], inq[Q];                // события и данные для системы
static int evh, evc, inh, inc;
static struct { uint64_t id; int len; } want[Q];                             // запросы чтения объёмной точки
static int wh, wc;
static uint8_t acl[2048]; static int acl_n;

static void h4(uint8_t kind, const uint8_t *d, int n) {
    uint8_t b[2100]; b[0] = kind; memcpy(b + 1, d, n);
    if (write(hci, b, n + 1) != n + 1) { perror("hci"); exit(1); }
}
static void info(void) {
    struct usb_redir_interface_info_header ii = { .interface_count = 1 };
    struct usb_redir_ep_info_header ep;
    ii.interface_class[0] = 0xE0; ii.interface_subclass[0] = 1; ii.interface_protocol[0] = 1;
    memset(&ep, 0, sizeof ep);
    for (int i = 0; i < 32; ++i) ep.type[i] = usb_redir_type_invalid;
    ep.type[0] = ep.type[16] = usb_redir_type_control; ep.max_packet_size[0] = ep.max_packet_size[16] = 64;
    ep.type[17] = usb_redir_type_interrupt; ep.interval[17] = full ? 1 : 4; ep.max_packet_size[17] = evt_mps;
    ep.type[2] = ep.type[18] = usb_redir_type_bulk; ep.max_packet_size[2] = ep.max_packet_size[18] = bulk_mps;
    usbredirparser_send_interface_info(par, &ii);
    usbredirparser_send_ep_info(par, &ep);
}
static void on_log(void *p, int l, const char *m) { (void)p; if (l <= usbredirparser_warning) fprintf(stderr, "%s\n", m); }
static int on_read(void *p, uint8_t *d, int n) { (void)p; int r = read(sock, d, n); return r > 0 ? r : r < 0 && errno == EAGAIN ? 0 : -1; }
static int on_write(void *p, uint8_t *d, int n) { (void)p; int r = write(sock, d, n); return r >= 0 ? r : errno == EAGAIN ? 0 : -1; }
static void on_hello(void *p, struct usb_redir_hello_header *h) {
    (void)p; (void)h;
    struct usb_redir_device_connect_header c = { .speed = full ? usb_redir_speed_full : usb_redir_speed_high, .device_class = 0xE0, .device_subclass = 1, .device_protocol = 1, .vendor_id = 0x1234, .product_id = 0xB7B7, .device_version_bcd = 0x100 };
    info();
    usbredirparser_send_device_connect(par, &c);
}
static void on_reset(void *p) { (void)p; intr_on = 0; wc = 0; }
static void on_conf(void *p, uint64_t id, struct usb_redir_set_configuration_header *h) { (void)p; struct usb_redir_configuration_status_header s = { 0, h->configuration }; info(); usbredirparser_send_configuration_status(par, id, &s); }
static void on_getconf(void *p, uint64_t id) { (void)p; struct usb_redir_configuration_status_header s = { 0, 1 }; usbredirparser_send_configuration_status(par, id, &s); }
static void on_alt(void *p, uint64_t id, struct usb_redir_set_alt_setting_header *h) { (void)p; struct usb_redir_alt_setting_status_header s = { 0, h->interface, h->alt }; usbredirparser_send_alt_setting_status(par, id, &s); }
static void on_getalt(void *p, uint64_t id, struct usb_redir_get_alt_setting_header *h) { (void)p; struct usb_redir_alt_setting_status_header s = { 0, h->interface, 0 }; usbredirparser_send_alt_setting_status(par, id, &s); }
static void on_start(void *p, uint64_t id, struct usb_redir_start_interrupt_receiving_header *h) { (void)p; struct usb_redir_interrupt_receiving_status_header s = { 0, h->endpoint }; intr_on = 1; usbredirparser_send_interrupt_receiving_status(par, id, &s); }
static void on_stop(void *p, uint64_t id, struct usb_redir_stop_interrupt_receiving_header *h) { (void)p; struct usb_redir_interrupt_receiving_status_header s = { 0, h->endpoint }; intr_on = 0; usbredirparser_send_interrupt_receiving_status(par, id, &s); }
static void on_control(void *p, uint64_t id, struct usb_redir_control_packet_header *h, uint8_t *d, int n) {
    (void)p;
    const uint8_t *out = NULL; int len = 0;
    h->status = usb_redir_success;
    if (h->requesttype == 0x80 && h->request == 6 && h->value >> 8 == 1) out = dev, len = 18;
    else if (h->requesttype == 0x80 && h->request == 6 && h->value >> 8 == 2) out = conf, len = sizeof conf;
    else if (h->requesttype == 0x20) h4(1, d, n);
    if ((h->requesttype & 0x80) && !out) h->status = usb_redir_stall;
    if (h->requesttype & 0x80) { if (len > h->length) len = h->length; h->length = len; usbredirparser_send_control_packet(par, id, h, (uint8_t *)out, len); }
    else usbredirparser_send_control_packet(par, id, h, NULL, 0);
    if (d) usbredirparser_free_packet_data(par, d);
}
static void on_bulk(void *p, uint64_t id, struct usb_redir_bulk_packet_header *h, uint8_t *d, int n) {
    (void)p;
    const int len = h->length | h->length_high << 16;
    if (h->endpoint == IN) { if (wc < Q) { want[(wh + wc) % Q].id = id; want[(wh + wc++) % Q].len = len; } return; }
    if (acl_n + n <= (int)sizeof acl) { memcpy(acl + acl_n, d, n); acl_n += n; }
    if (acl_n >= 4 && acl_n >= 4 + (acl[2] | acl[3] << 8)) { h4(2, acl, acl_n); acl_n = 0; }
    h->status = usb_redir_success;
    usbredirparser_send_bulk_packet(par, id, h, NULL, 0);
    if (d) usbredirparser_free_packet_data(par, d);
}
static void on_cancel(void *p, uint64_t id) {
    (void)p;
    for (int i = 0; i < wc; ++i) if (want[(wh + i) % Q].id == id) {
        struct usb_redir_bulk_packet_header h = { .endpoint = IN, .status = usb_redir_cancelled };
        usbredirparser_send_bulk_packet(par, id, &h, NULL, 0);
        for (int k = i; k + 1 < wc; ++k) want[(wh + k) % Q] = want[(wh + k + 1) % Q];
        --wc; return;
    }
}
static void on_none(void *p) { (void)p; }

// Байты адаптера: события и данные в свои очереди.
static int from_hci(void) {
    static uint8_t b[8192]; static int n;
    int r = read(hci, b + n, sizeof b - n);
    if (r <= 0) return r < 0 && errno == EAGAIN;
    n += r;
    for (;;) {
        int head = b[0] == 4 ? 3 : 5; if (n < head) return 1;
        int len = head + (b[0] == 4 ? b[2] : b[3] | b[4] << 8); if (n < len) return 1;
        if (b[0] == 4 && evc < Q) { memcpy(evq[(evh + evc) % Q].d, b + 1, len - 1); evq[(evh + evc) % Q].at = 0; evq[(evh + evc++) % Q].n = len - 1; }
        if (b[0] == 2 && inc < Q) { memcpy(inq[(inh + inc) % Q].d, b + 1, len - 1); inq[(inh + inc) % Q].at = 0; inq[(inh + inc++) % Q].n = len - 1; }
        memmove(b, b + len, n - len); n -= len;
    }
}
static void push(void) {
    static uint64_t seq;
    static double next;
    // Полная скорость: кусок за опрос, как у железа. Пачку сразу QEMU не держит и теряет.
    while (intr_on && evc) {
        struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
        const double now = t.tv_sec + t.tv_nsec / 1e9;
        if (full && now < next) break;
        next = now + 0.002;
        int left = evq[evh].n - evq[evh].at, k = left < evt_mps ? left : evt_mps;
        struct usb_redir_interrupt_packet_header h = { EVT, 0, k };
        usbredirparser_send_interrupt_packet(par, seq++, &h, evq[evh].d + evq[evh].at, k);
        if ((evq[evh].at += k) == evq[evh].n) evh = (evh + 1) % Q, --evc;
    }
    while (wc && inc) {
        int left = inq[inh].n - inq[inh].at, k = left < want[wh].len ? left : want[wh].len;
        struct usb_redir_bulk_packet_header h = { .endpoint = IN, .status = 0, .length = k };
        usbredirparser_send_bulk_packet(par, want[wh].id, &h, inq[inh].d + inq[inh].at, k);
        wh = (wh + 1) % Q; --wc;
        if ((inq[inh].at += k) == inq[inh].n) inh = (inh + 1) % Q, --inc;
    }
}
int main(int c, char **v) {
    if (c < 3) return 1;
    full = c > 3 && !strcmp(v[3], "full");
    evt_mps = full ? 16 : 64; bulk_mps = full ? 64 : 512;
    conf[22] = evt_mps; conf[24] = full ? 1 : 4;
    conf[29] = conf[36] = bulk_mps; conf[30] = conf[37] = bulk_mps >> 8;
    struct sockaddr_un a = { .sun_family = AF_UNIX }; strncpy(a.sun_path, v[1], sizeof a.sun_path - 1); unlink(v[1]);
    int ls = socket(AF_UNIX, SOCK_STREAM, 0); if (bind(ls, (void *)&a, sizeof a) || listen(ls, 1)) { perror("сокет"); return 1; }
    hci = socket(AF_UNIX, SOCK_STREAM, 0); strncpy(a.sun_path, v[2], sizeof a.sun_path - 1);
    if (connect(hci, (void *)&a, sizeof a)) { perror("hci"); return 1; }
    sock = accept(ls, NULL, NULL); fcntl(sock, F_SETFL, O_NONBLOCK); fcntl(hci, F_SETFL, O_NONBLOCK);
    par = usbredirparser_create();
    par->log_func = on_log; par->read_func = on_read; par->write_func = on_write;
    par->hello_func = on_hello; par->reset_func = on_reset;
    par->set_configuration_func = on_conf; par->get_configuration_func = on_getconf; par->set_alt_setting_func = on_alt; par->get_alt_setting_func = on_getalt;
    par->start_interrupt_receiving_func = on_start; par->stop_interrupt_receiving_func = on_stop;
    par->control_packet_func = on_control; par->bulk_packet_func = on_bulk; par->cancel_data_packet_func = on_cancel;
    par->device_disconnect_ack_func = on_none;
    uint32_t caps[USB_REDIR_CAPS_SIZE] = { 0 };
    usbredirparser_caps_set_cap(caps, usb_redir_cap_connect_device_version); usbredirparser_caps_set_cap(caps, usb_redir_cap_ep_info_max_packet_size); usbredirparser_caps_set_cap(caps, usb_redir_cap_64bits_ids); usbredirparser_caps_set_cap(caps, usb_redir_cap_32bits_bulk_length);
    usbredirparser_init(par, "usbbt", caps, USB_REDIR_CAPS_SIZE, usbredirparser_fl_usb_host);
    for (;;) {
        struct pollfd f[2] = { { sock, POLLIN | (usbredirparser_has_data_to_write(par) ? POLLOUT : 0), 0 }, { hci, POLLIN, 0 } };
        poll(f, 2, evc ? 1 : 100);
        if ((f[0].revents & (POLLIN | POLLHUP)) && usbredirparser_do_read(par)) break;
        if ((f[1].revents & (POLLIN | POLLHUP)) && !from_hci()) break;
        push();
        if (usbredirparser_has_data_to_write(par) && usbredirparser_do_write(par)) break;
    }
    return 0;
}
