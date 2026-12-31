// ЫвакОС - окно SSH: удалённый терминал, scp и ssh-copy-id с вопросами про пароль и ключ.
#include "vt_window.hpp"
#include "app_ssh.hpp"
#include "../ui/locale.hpp"

namespace yvak::desk {
namespace {
class SshWin : public VtWindow {
    int id = -1;
    sshc::Kind kind;
    int  source(char* buf, int cap) override { return id < 0 ? 0 : sshc::output(id, buf, cap); }
    void toProgram(const char* s, int n) override { if (id >= 0) sshc::input(id, s, n); }
    void programSize(int cols, int rows) override { if (id >= 0) sshc::resize(id, cols, rows); }
    bool programAlive() override { return id >= 0 && sshc::running(id); }
    int  programEnd(char* note, int cap) override {
        char why[200] = "";
        int code = id < 0 ? 255 : sshc::finish(id, why, sizeof(why));
        id = -1;
        bool copy = kind == sshc::Kind::COPY || kind == sshc::Kind::COPY_ID;
        using ui::locale::tr;
        vtw::vtCopy(note, why[0] ? (ui::locale::english ? ui::locale::lookup(why) : why) : code == 0 ? (copy ? tr("готово") : tr("соединение закрыто")) : tr("соединение закрыто, код "), cap);
        if (!why[0] && code) { char d[2] = "0"; int l = (int)strlen(note), div = 100; for (; div; div /= 10) if (code >= div || div == 1) { d[0] = (char)('0' + code / div % 10); vtw::vtCopy(note + l, d, cap - l); ++l; } }
        return code;
    }
    void stop() override { if (id >= 0) sshc::stop(id); id = -1; }

public:
    SshWin(const char* title, sshc::Kind k) : VtWindow(title), kind(k) {}
    ~SshWin() override { stop(); }
    bool start(sshc::Task& t) {
        if (!openScreen()) return false;
        t.cols = scr.cols(); t.rows = scr.rows();
        id = sshc::start(t);
        return id >= 0;
    }
};
}

Window* launchSsh(sshc::Task& t) {
    char title[64];
    vtw::vtCopy(title, t.kind == sshc::Kind::COPY ? "scp: " : "", sizeof(title));
    int l = (int)strlen(title);
    vtw::vtCopy(title + l, t.host, (int)sizeof(title) - l);
    auto* w = new SshWin(title, t.kind);
    if (!w) return nullptr;
    if (!w->start(t)) {
        notify("SSH", "Открыто слишком много соединений. Закройте одно из окон.", "shield-alert", N_WARN);
        w->destroy();
        return nullptr;
    }
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}
}
