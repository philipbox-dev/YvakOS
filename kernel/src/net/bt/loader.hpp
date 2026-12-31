// ЫвакОС - Bluetooth: прошивка адаптеров Intel (AX200, AX201). После включения в них живёт только
// загрузчик, и пока он не получит прошивку, протокола HCI нет. Прочие адаптеры готовы сразу.
#pragma once
#include "../../types.h"

namespace yvak::net::bt {
struct Blob { const u8* d = nullptr; int n = 0; };
Blob firmware(const char* name);                     // firmware.cpp; n == 0 - такой нет

class Loader {
public:
    struct Io {
        bool (*command)(const u8*, int) = nullptr;
        bool (*bulk)(const u8*, int) = nullptr;      // команда через объёмную точку: так быстрее
        void (*log)(const char*) = nullptr;
        Blob (*find)(const char*) = firmware;
    };
    void begin(u16 vid, u16 pid, const Io& io, u64 now);
    void event(const u8* p, int n, u64 now);
    void tick(u64 now);
    bool busy() const { return step_ != DONE && step_ != FAILED; }
    bool ok() const { return step_ == DONE; }
    const char* status() const { return text_; }

private:
    enum Step : u8 { DONE, FAILED, VERSION, HEADER, BODY, LOADED, STARTED, DDC, MASK };
    void send(u16 op, const u8* p, int n, u64 now);
    void fail(const char* why);
    void version(const u8* p, int n, u64 now);
    void load(u64 now);
    void next(u64 now);
    void fragment(u8 type, int n, u64 now);
    void finish();

    Io io_;
    Step step_ = DONE;
    char text_[160] = {}, name_[40] = {};
    Blob fw_;
    int at_ = 0, scan_ = 0, part_ = 0, body_ = 0, tries_ = 0;
    u32 bootParam_ = 0;
    u16 wait_ = 0;
    u64 since_ = 0;
    bool ecdsa_ = false, loadedEarly_ = false;
};
}
