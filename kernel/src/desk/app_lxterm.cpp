// ЫвакОС - Терминал Linux: окно с псевдотерминалом для программ из корня Linux. В отличие
// от обычного Терминала (построчный, свой шелл) здесь настоящий xterm: сырой ввод, цвета,
// курсор, второй экран. Нужен полноэкранным программам: Claude Code, vim, htop.
#include "vt_window.hpp"
#include "../lx/lx.hpp"
#include "../fs/ramfs.hpp"

namespace yvak::desk {
namespace {
void scopy(char* d, const char* s, int cap) { vtw::vtCopy(d, s, cap); }

class LxTerm : public VtWindow {
    int pid = -1;
    int  source(char* buf, int cap) override { return pid < 0 ? 0 : lx::readOutput(pid, buf, cap); }
    void toProgram(const char* s, int n) override { if (pid >= 0) lx::ptyInput(pid, s, n); }
    void programSize(int cols, int rows) override { if (pid >= 0) lx::ptyResize(pid, cols, rows); }
    bool programAlive() override { return pid >= 0 && lx::running(pid); }
    int  programEnd(char* note, int cap) override {
        int code = pid < 0 ? 0 : lx::exitCode(pid);
        scopy(note, "программа завершилась, код ", cap);
        char d[12]; int k = 12, v = code;
        d[--k] = 0;
        do d[--k] = (char)('0' + v % 10); while ((v /= 10) > 0 && k);
        int l = (int)strlen(note);
        scopy(note + l, d + k, cap - l);
        if (pid >= 0) lx::reap(pid);
        pid = -1;
        return code;
    }
    void stop() override {
        if (pid < 0) return;
        if (lx::running(pid)) lx::kill(pid);
        lx::reap(pid);
        pid = -1;
    }

public:
    explicit LxTerm(const char* title) : VtWindow(title) {}
    ~LxTerm() override { stop(); }

    bool start(const char* root, const char* path, int argc, const char* const* argv,
               const lx::Mount* mounts, int nmounts, const char* cwd, char* err, int errCap) {
        if (!openScreen()) { scopy(err, "нет памяти под экран", errCap); return false; }
        pid = lx::spawnMounted(root, path, cwd, argc, argv, mounts, nmounts, err, errCap, nullptr,
                               scr.cols(), scr.rows());
        return pid >= 0;
    }
};
}  // namespace

Window* launchLinuxTerminal(const char* path, int argc, const char* const* argv, const char* title) {
    char root[256];
    if (!linuxRootPath(root, sizeof(root))) {
        notify(title, "Нужен слой Linux: поставьте его в окне \"Программы Linux\"", "shield-alert", N_WARN);
        return nullptr;
    }
    char home[256];
    fs::pathOf(homeDir(), home, sizeof(home));
    // Терминал видит все поставленные программы сразу.
    const lx::Mount mounts[] = { { "/media/home", home }, { "/", "/linux/apps" } };
    auto* w = new LxTerm(title);
    if (!w) return nullptr;
    char err[160] = {};
    if (!w->start(root, path, argc, argv, mounts, 2, "/media/home", err, sizeof(err))) {
        char msg[220] = "Не запустилась: ";
        int l = (int)strlen(msg);
        scopy(msg + l, err, (int)sizeof(msg) - l);
        notify(title, msg, "shield-alert", N_WARN);
        w->destroy();
        return nullptr;
    }
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}

namespace {
// Свежая версия, которую поставил сам Claude Code (обновление пишет в ~/.local), лучше
// той, что пришла с системой. /root программы - на разделе данных или в памяти.
const char* claudePath(const char* root) {
    char p[300];
    scopy(p, root, sizeof(p));
    int l = (int)strlen(p);
    scopy(p + l, "/root/.local/bin/claude", (int)sizeof(p) - l);
    if (fs::resolve(p, nullptr)) return "/root/.local/bin/claude";
    char mounted[300];
    lx::userRootDir(mounted, sizeof(mounted));
    l = (int)strlen(mounted);
    scopy(mounted + l, "/.local/bin/claude", (int)sizeof(mounted) - l);
    if (fs::resolve(mounted, nullptr)) return "/root/.local/bin/claude";
    return "/opt/claude";
}
}

Window* launchClaudeCode(int argc, const char* const* argv) {
    char root[256];
    const char* path = linuxRootPath(root, sizeof(root)) ? claudePath(root) : "/opt/claude";
    const char* args[16] = { "claude" };
    int n = 1;
    for (int i = 0; i < argc && n < 15; ++i) args[n++] = argv[i];
    args[n] = nullptr;
    return launchLinuxTerminal(path, n, args, "Claude Code");
}

Window* launchClaude(const char*) { return launchClaudeCode(0, nullptr); }

Window* launchLxTerm(const char*) {
    const char* argv[3] = { "bash", "-l", nullptr };
    return launchLinuxTerminal("/bin/bash", 2, argv, "Терминал Linux");
}
}
