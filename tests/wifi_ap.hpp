// Поддельная точка доступа с WPA2 для проверок драйверов Wi-Fi на хосте.
#pragma once
// ---------------- Точка доступа ----------------
static void wrap(const u8 kek[16], const u8* in, int n, u8* out) {
    br_aes_ct_cbcenc_keys k; br_aes_ct_cbcenc_init(&k, kek, 16);
    u8 a[8]; memset(a, 0xa6, 8); memcpy(out + 8, in, (size_t)n);
    const int blocks = n / 8;
    for (int j = 0; j < 6; ++j) for (int i = 1; i <= blocks; ++i) {
        u8 b[16], iv[16] = {}; memcpy(b, a, 8); memcpy(b + 8, out + i * 8, 8);
        br_aes_ct_cbcenc_run(&k, iv, b, 16);
        memcpy(a, b, 8); const int t = blocks * j + i; a[7] ^= (u8)t; a[6] ^= (u8)(t >> 8);
        memcpy(out + i * 8, b + 8, 8);
    }
    memcpy(out, a, 8);
}
struct Access {
    std::function<void(const Bytes&)> air;                        // отдать кадр приёмнику чипа
    std::string ssid = "Ывак"; int channel = 6;
    u8 bssid[6] = { 2, 0, 0, 0, 0, 1 }, sta[6] = {}, pmk[32], ptk[48] = {}, gtk[16], anonce[32];
    u64 replay = 0, pn = 0, groupPn = 0, lastPn = 0;
    bool keyed = false, silent = false; int m4 = 0, auths = 0, nulls = 0, gtkId = 1;
    std::vector<Bytes> got; std::map<int, int> rates;

    Access() { wpa::pmk("пароль123", (const u8*)ssid.data(), (int)ssid.size(), pmk); for (int i = 0; i < 32; ++i) anonce[i] = (u8)(i * 7); memset(gtk, 0x5a, 16); }
    Bytes head(int type, int flags, const u8* to) { Bytes f(24); f[0] = (u8)type; f[1] = (u8)flags; memcpy(&f[4], to, 6); memcpy(&f[10], bssid, 6); memcpy(&f[16], bssid, 6); return f; }
    void beacon() {
        u8 all[6]; memset(all, 255, 6);
        Bytes f = head(0x80, 0, all); f.resize(36); f[34] = 0x11;
        f.push_back(0); f.push_back((u8)ssid.size()); f.insert(f.end(), ssid.begin(), ssid.end());
        if (channel < 14) { f.push_back(3); f.push_back(1); f.push_back((u8)channel); }
        u8 ie[32]; int n = wpa::rsnIe(ie, 4); f.insert(f.end(), ie, ie + n);
        air(f);
    }
    void data(const u8* to, const Bytes& body, int proto, bool seal, bool qos = false) {
        Bytes f = head(qos ? 0x88 : 0x08, 2, to);
        if (qos) { f.push_back(3); f.push_back(0); }
        const u8 llc[8] = { 0xaa, 0xaa, 3, 0, 0, 0, (u8)(proto >> 8), (u8)proto };
        f.insert(f.end(), llc, llc + 8); f.insert(f.end(), body.begin(), body.end());
        if (seal) {
            int n = (int)f.size(); f.resize(f.size() + 16);
            const bool group = to[0] & 1;
            CHECK(ccmp::seal(group ? gtk : ptk + 32, group ? ++groupPn : ++pn, group ? gtkId : 0, f.data(), n, (int)f.size()) == n + 16);
        }
        air(f);
    }
    void key(int info, const Bytes& plain, bool seal) {
        Bytes k(99);
        k[0] = 2; k[1] = 3; k[4] = 2; k[5] = (u8)(info >> 8); k[6] = (u8)info; k[8] = 16;
        ++replay; for (int i = 0; i < 8; ++i) k[9 + i] = (u8)(replay >> (56 - i * 8));
        memcpy(&k[17], anonce, 32);
        if (!plain.empty()) { Bytes c(plain.size() + 8); wrap(ptk + 16, plain.data(), (int)plain.size(), c.data()); k[97] = (u8)(c.size() >> 8); k[98] = (u8)c.size(); k.insert(k.end(), c.begin(), c.end()); }
        const int body = (int)k.size() - 4; k[2] = (u8)(body >> 8); k[3] = (u8)body;
        if (info & 0x100) { u8 mic[16]; wpa::micSha1(ptk, k.data(), (int)k.size(), mic); memcpy(&k[81], mic, 16); }
        data(sta, k, 0x888e, seal);
    }
    Bytes gtkData() { Bytes p = { 0xdd, 22, 0, 0x0f, 0xac, 1, (u8)gtkId, 0 }; p.insert(p.end(), gtk, gtk + 16); p.push_back(0xdd); while (p.size() % 8) p.push_back(0); return p; }
    void rekey() { ++gtkId; if (gtkId > 2) gtkId = 1; memset(gtk, 0x30 + gtkId, 16); groupPn = 0; key(0x1382, gtkData(), true); }
    void deauth() { Bytes f = head(0xc0, 0, sta); f.push_back(2); f.push_back(0); air(f); }
    void eapol(const u8* k, int n) {
        const int info = k[5] << 8 | k[6];
        if (!(info & 0x100)) return;
        if (!(info & 0x200) && (info & 8)) {                      // сообщение 2: снимаем ключи
            const u8* snonce = k + 17; u8 d[76]; bool f = memcmp(bssid, sta, 6) < 0, g = memcmp(anonce, snonce, 32) < 0;
            memcpy(d, f ? bssid : sta, 6); memcpy(d + 6, f ? sta : bssid, 6);
            memcpy(d + 12, g ? anonce : snonce, 32); memcpy(d + 44, g ? snonce : anonce, 32);
            u8 t[48]; wpa::prf(pmk, 32, "Pairwise key expansion", d, 76, t, 48);
            Bytes c(k, k + n); memset(&c[81], 0, 16); u8 mic[16]; wpa::micSha1(t, c.data(), n, mic);
            if (memcmp(mic, k + 81, 16)) return;                  // чужой пароль: молчим
            memcpy(ptk, t, 48); pn = groupPn = lastPn = 0;
            key(0x13ca, gtkData(), false);
        } else { ++m4; keyed = true; }
    }
    void hear(Bytes f, int rate) {
        if (silent || memcmp(&f[4], bssid, 6)) return;
        memcpy(sta, &f[10], 6);
        const int type = f[0] & 0xfc;
        if (type == 0xb0) { ++auths; keyed = false; Bytes r = head(0xb0, 0, sta); const u8 b[6] = { 0, 0, 2, 0, 0, 0 }; r.insert(r.end(), b, b + 6); air(r); }
        else if (type == 0) { Bytes r = head(0x10, 0, sta); const u8 b[6] = { 0x11, 0, 0, 0, 5, 0xc0 }; r.insert(r.end(), b, b + 6); air(r); key(0x8a, {}, false); }
        else if (type == 0x48) ++nulls;
        else if (type == 8) {
            ++rates[rate];
            int n = (int)f.size();
            if (f[1] & 0x40) { u64 p = 0; n = ccmp::open(ptk + 32, f.data(), n, p); CHECK(n > 0); if (n < 0) return; CHECK(p > lastPn); lastPn = p; }
            if (f[30] == 0x88 && f[31] == 0x8e) eapol(&f[32], n - 32); else got.push_back(Bytes(f.begin() + 32, f.begin() + n));
        }
    }
} ap;

