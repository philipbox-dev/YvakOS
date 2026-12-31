// ЫвакОС - USB-камеры на xHCI (часть xhci.cpp). Разбор описаний и сборка кадров в uvc.hpp.
// Изохронная точка IN: по TRB на интервал, до 8000 в секунду, поэтому кольцо своё, на целую страницу.
namespace yvak::xhci {
namespace {
constexpr int CAM_RING = 256, CAM_AHEAD = 240, CAM_SLOT = 4096;
constexpr int CAM_W = 1280, CAM_H = 720;

struct UsbCam {
    bool present = false;
    Dev dev;
    int rootPort = 0, parentSlot = 0, parentPort = 0;
    u32 route = 0, speed = 0;
    uvc::Desc desc;
};
UsbCam g_cam[camera::MAX];

struct CamStream {
    int cam = -1, dci = 0, bytes = 0, tlbpc = 0;
    uvc::Frame frame;
    Trb* trb = nullptr;
    u64 phys = 0;
    int enq = 0, deq = 0;
    u8 cycle = 1;
    u8* buf = nullptr;
    u64 bufPhys = 0;
    u8* pic = nullptr;
    uvc::Assembler make;
    u32 packets = 0, errors = 0, frames = 0;
} g_cs;

bool camAny() { for (const UsbCam& c : g_cam) if (c.present) return true; return false; }

void camFill() {
    CamStream& s = g_cs;
    bool any = false;
    while ((s.enq - s.deq + CAM_RING - 1) % (CAM_RING - 1) < CAM_AHEAD) {
        Trb* t = &s.trb[s.enq];
        t->param = s.bufPhys + (u64)s.enq * CAM_SLOT;
        t->status = (u32)s.bytes;
        t->control = (5u << 10) | (1u << 5) | (1u << 31) | ((u32)s.tlbpc << 16) | s.cycle;
        if (++s.enq == CAM_RING - 1) {
            s.trb[CAM_RING - 1].control = (6u << 10) | (1u << 1) | s.cycle;
            s.enq = 0; s.cycle ^= 1;
        }
        any = true;
    }
    if (any) ringDoorbell(g_cam[s.cam].dev.slot, s.dci);
}

bool camEvent(int c, const Trb& ev, int cc) {
    CamStream& s = g_cs;
    if (s.cam < 0) return false;
    const UsbCam& u = g_cam[s.cam];
    if (c != u.dev.hc || (int)(ev.control >> 24) != u.dev.slot || (int)(ev.control >> 16 & 0x1F) != s.dci) return false;
    if (ev.param >= s.phys && ev.param < s.phys + (u64)(CAM_RING - 1) * sizeof(Trb)) {
        int i = (int)((ev.param - s.phys) / sizeof(Trb));
        // Пропущенные интервалы события не дают: место в кольце считаем по адресу, а не по числу событий.
        s.deq = (i + 1) % (CAM_RING - 1);
        u32 left = ev.status & 0xFFFFFF;
        if (cc == 1 || cc == 13) {
            ++s.packets;
            if (left < (u32)s.bytes)
                s.make.packet(s.buf + (u64)i * CAM_SLOT, (u32)s.bytes - left, [&](const u8* p, u32 n) {
                    ++s.frames;
                    camera::drv::frame(p, n, s.frame.w, s.frame.h, s.frame.kind == uvc::MJPEG);
                });
        } else {
            s.make.lost();
            if (s.errors++ < 4) klog::f("usb: камера, пакет cc=%d\n", cc);
        }
    } else if (cc != 14 && cc != 15) {
        s.make.lost();
    }
    camFill();
    return true;
}

bool camCommand(u64 param, u32 control) {
    Trb ev;
    u64 cp = ringPush(g_cmd, param, 0, control);
    ringDoorbell(0, 0);
    return waitEvent(&ev, 500, 33, cp) == 1;
}
// Точку камеры добавить или убрать. Микрофон той же камеры живёт на том же слоте, его не трогаем.
bool camEndpoint(UsbCam& u, int dci, const uvc::Alt* a) {
    Dev& d = u.dev;
    memset(d.inctx, 0, 4096);
    u32* icc = reinterpret_cast<u32*>(d.inctx);
    icc[a ? 1 : 0] = 1u << dci;
    icc[1] |= 1;
    int top = a ? dci : 1;
    if (g_mic.present && g_mic.hc == d.hc && g_mic.slot == d.slot && g_mic.dci > top) top = g_mic.dci;
    u32* sc = reinterpret_cast<u32*>(d.inctx + g_ctxSize);
    sc[0] = (u32)top << 27 | u.speed << 20 | (u.route & 0xFFFFF);
    sc[1] = (u32)u.rootPort << 16;
    if (u.parentSlot && u.speed < 3) sc[2] = ((u32)u.parentSlot & 0xFF) | ((u32)u.parentPort & 0xFF) << 8;
    if (a) {
        int ival = u.speed >= 3 ? a->interval - 1 : a->interval + 2;
        ival = ival < 0 ? 0 : ival > 15 ? 15 : ival;
        u32* ec = reinterpret_cast<u32*>(d.inctx + g_ctxSize * (dci + 1));
        ec[0] = (u32)ival << 16;
        ec[1] = (5u << 3) | (u32)(a->burst - 1) << 8 | (u32)a->packet << 16;
        ec[4] = (u32)a->bytes() | (u32)a->bytes() << 16;
        *reinterpret_cast<u64*>(reinterpret_cast<u8*>(ec) + 8) = g_cs.phys | 1;
    }
    return camCommand(virt2phys(d.inctx), (12u << 10) | ((u32)d.slot << 24));
}

bool camMemory() {
    CamStream& s = g_cs;
    if (!s.trb) { s.trb = static_cast<Trb*>(dma()); s.phys = virt2phys(s.trb); }
    if (!s.buf) {
        s.bufPhys = pmm::allocContiguousBelow(CAM_RING * CAM_SLOT / 4096, 0x100000000ull);
        if (s.bufPhys) s.buf = static_cast<u8*>(pmm::phys2virt(s.bufPhys));
    }
    if (!s.pic) s.pic = static_cast<u8*>(ui::allocBytes(camera::FRAME_CAP));
    return s.trb && s.buf && s.pic;
}
// Согласование: просим режим, читаем, на что камера согласна, и подтверждаем это.
bool camAgree(UsbCam& u, const uvc::Frame& f, u32& payload) {
    Dev& d = u.dev;
    u16 len = (u16)u.desc.probeLen(), ifNo = (u16)u.desc.vsIf;
    uvc::fillProbe(d.ctrlbuf, f);
    if (!controlTry(d, 0x21, uvc::SET_CUR, uvc::VS_PROBE, ifNo, len, false)) return false;
    memset(d.ctrlbuf, 0, uvc::PROBE_15);
    if (!controlTry(d, 0xA1, uvc::GET_CUR, uvc::VS_PROBE, ifNo, len, true)) return false;
    if (d.ctrlbuf[2] != f.format || d.ctrlbuf[3] != f.index) return false;
    payload = uvc::probePayload(d.ctrlbuf);
    return controlTry(d, 0x21, uvc::SET_CUR, uvc::VS_COMMIT, ifNo, len, false);
}

void camStop() {
    CamStream& s = g_cs;
    if (s.cam < 0) return;
    UsbCam& u = g_cam[s.cam];
    int dci = s.dci;
    klog::f("usb: камера выключена, кадров %u, пакетов %u, ошибок %u, битых кадров %u\n", s.frames, s.packets, s.errors, s.make.broken);
    s.cam = -1;
    if (!u.present) return;
    camCommand(0, (15u << 10) | ((u32)dci << 16) | ((u32)u.dev.slot << 24));
    camEndpoint(u, dci, nullptr);
    controlTry(u.dev, 0x01, 0x0B, 0, (u16)u.desc.vsIf, 0, false);
}
bool camStart(int i) {
    CamStream& s = g_cs;
    UsbCam& u = g_cam[i];
    int fi = uvc::pick(u.desc, CAM_W, CAM_H);
    u32 payload = 0;
    if (fi < 0 || !camMemory()) { klog::f("usb: камера, нет режима или памяти\n"); return false; }
    const uvc::Frame& f = u.desc.frame[fi];
    if (!camAgree(u, f, payload)) { klog::f("usb: камера не приняла режим %dx%d\n", f.w, f.h); return false; }
    const uvc::Alt& a = u.desc.alt[uvc::pickAlt(u.desc, payload)];
    memset(s.trb, 0, 4096);
    s.trb[CAM_RING - 1].param = s.phys;
    s.enq = s.deq = 0; s.cycle = 1;
    s.dci = a.ep * 2 + 1; s.bytes = a.bytes(); s.tlbpc = a.burst - 1; s.frame = f;
    s.packets = s.errors = s.frames = 0;
    s.make.start(s.pic, camera::FRAME_CAP);
    if (!camEndpoint(u, s.dci, &a)) { klog::f("usb: камера, контроллер не дал полосу %d байт\n", s.bytes); return false; }
    if (!controlTry(u.dev, 0x01, 0x0B, a.alt, (u16)u.desc.vsIf, 0, false)) { camEndpoint(u, s.dci, nullptr); return false; }
    s.cam = i;
    klog::f("usb: камера включена, %dx%d %s, %u кадров/с, пакет %d\n", f.w, f.h, f.kind == uvc::MJPEG ? "MJPEG" : "YUY2", uvc::FPS_UNIT / f.interval, s.bytes);
    camFill();
    return true;
}
void serviceCam() {
    int want = camera::drv::wanted();
    if (want == g_cs.cam) return;
    if (g_cs.cam >= 0) { int hc = g_cam[g_cs.cam].dev.hc; loadHc(hc); camStop(); saveHc(hc); }
    if (want < 0 || !g_cam[want].present) return;
    int hc = g_cam[want].dev.hc;
    loadHc(hc);
    bool ok = camStart(want);
    saveHc(hc);
    if (!ok) camera::drv::failed(want);
}

// true - устройство забрали.
bool setupCam(Dev& d, int rootPort, u32 route, int parentSlot, int parentPort, u32 speed, const uvc::Desc& desc, int cfgValue, int nameIdx) {
    int i = 0;
    while (i < camera::MAX && g_cam[i].present) ++i;
    if (i == camera::MAX) return false;
    UsbCam& u = g_cam[i];
    u.dev = d;
    u.dev.hc = g_curHc;
    u.rootPort = rootPort; u.route = route; u.parentSlot = parentSlot; u.parentPort = parentPort; u.speed = speed;
    u.desc = desc;
    control(u.dev, 0x00, 0x09, (u16)(cfgValue ? cfgValue : 1), 0, 0, false);
    char name[64];
    readName(u.dev, nameIdx, name, sizeof(name));
    if (!name[0]) scopy(name, (int)sizeof(name), "USB-камера");
    u.present = true;
    camera::drv::attach(i, name);
    klog::f("usb: камера \"%s\", UVC %x, режимов %d, порт %d\n", name, desc.version, desc.nframe, rootPort);
    pushHot(HOT_CAMERA, true);
    return true;
}
Dev& camDev(int slot) { for (UsbCam& u : g_cam) if (u.present && u.dev.hc == g_curHc && u.dev.slot == slot) return u.dev; return g_cam[0].dev; }

void camDrop(int port) {
    for (int i = 0; i < camera::MAX; ++i) {
        UsbCam& u = g_cam[i];
        if (!u.present || u.dev.hc != g_curHc || u.rootPort != port) continue;
        u.present = false;
        camera::drv::detach(i);
        if (g_cs.cam == i) camStop();
        releaseDev(u.dev);
        klog::f("usb: камера отключена\n");
        pushHot(HOT_CAMERA, false);
    }
}
}
}
