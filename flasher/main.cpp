#include "cli.hpp"
#include "lang.hpp"
#include "os.hpp"
#include "ui.hpp"

bool g_english = false;

int appMain(const std::vector<std::string>& args) {
    g_english = os::english();
    int r = runCli(args);
    return r >= 0 ? r : runWindow(args.empty() ? nullptr : args[0].c_str());
}
