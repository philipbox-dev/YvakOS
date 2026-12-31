#include "os.hpp"
#include "disk.hpp"
#include "lang.hpp"
#include "wide.hpp"
#include <commdlg.h>
#include <cstdio>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>

int appMain(const std::vector<std::string>& args);

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
    int n = 0;
    LPWSTR* v = CommandLineToArgvW(GetCommandLineW(), &n);
    std::vector<std::string> args;
    for (int i = 1; i < n; ++i) args.push_back(narrow(v[i]));
    // Программа оконная, но из строки тоже отвечает туда, откуда её позвали.
    if (!args.empty() && !GetStdHandle(STD_OUTPUT_HANDLE) && AttachConsole(ATTACH_PARENT_PROCESS)) freopen("CONOUT$", "w", stdout);
    SetConsoleOutputCP(CP_UTF8);
    return appMain(args);
}

namespace os {
const char* const NAME = "win";
namespace {
App* g_app = nullptr;
Canvas* g_canvas = nullptr;
HWND g_window = nullptr;

LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (!g_app) return DefWindowProcW(h, m, w, l);
    auto at = [&](Input::Kind k) { g_app->input({ k, GET_X_LPARAM(l) * 100 / g_canvas->scale, GET_Y_LPARAM(l) * 100 / g_canvas->scale }); };
    switch (m) {
    case WM_MOUSEMOVE: at(Input::MOVE); return 0;
    case WM_LBUTTONDOWN: at(Input::DOWN); return 0;
    case WM_MOUSEWHEEL: g_app->input({ Input::WHEEL, 0, GET_WHEEL_DELTA_WPARAM(w) > 0 ? 1 : -1 }); return 0;
    case WM_KEYDOWN:
        if (w == VK_RETURN) g_app->input({ Input::ENTER });
        if (w == VK_ESCAPE) g_app->input({ Input::ESCAPE });
        return 0;
    case WM_CHAR:
        if (w == 8) g_app->input({ Input::BACKSPACE });
        else if (w == 9) g_app->input({ Input::TAB });
        else if (w >= 32 && w != 127 && (w & 0xF800) != 0xD800) g_app->input({ Input::TEXT, 0, 0, uint32_t(w) });
        return 0;
    case WM_TIMER: if (g_app->tick()) InvalidateRect(h, nullptr, FALSE); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        g_app->paint(*g_canvas);
        BITMAPINFO b{};
        b.bmiHeader.biSize = sizeof b.bmiHeader; b.bmiHeader.biWidth = g_canvas->width; b.bmiHeader.biHeight = -g_canvas->height;
        b.bmiHeader.biPlanes = 1; b.bmiHeader.biBitCount = 32;
        SetDIBitsToDevice(dc, 0, 0, DWORD(g_canvas->width), DWORD(g_canvas->height), 0, 0, 0, UINT(g_canvas->height), g_canvas->px.data(), &b, DIB_RGB_COLORS);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_CLOSE: if (g_app->canClose()) DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
}

bool english() {
    switch (PRIMARYLANGID(GetUserDefaultUILanguage())) { case LANG_RUSSIAN: case LANG_BELARUSIAN: case LANG_UKRAINIAN: case LANG_KAZAK: return false; }
    return true;
}
void quit() { PostMessageW(g_window, WM_CLOSE, 0, 0); }

bool window(App& app, int w, int h, const std::string& title) {
    HDC dc = GetDC(nullptr);
    int scale = Canvas::nearestScale(GetDeviceCaps(dc, LOGPIXELSX) * 100 / 96);
    ReleaseDC(nullptr, dc);
    RECT area;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    while (scale > 100 && h * scale / 100 + 40 > area.bottom - area.top) scale = Canvas::nearestScale(scale - 25 == 175 ? 150 : scale - 25);
    Canvas c(w, h, scale);
    WNDCLASSW cls{};
    cls.lpfnWndProc = proc; cls.hInstance = GetModuleHandleW(nullptr); cls.lpszClassName = L"YvakFlasher";
    cls.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); cls.hIcon = LoadIconW(cls.hInstance, MAKEINTRESOURCEW(1));
    RegisterClassW(&cls);
    constexpr DWORD STYLE = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT r{ 0, 0, c.width, c.height };
    AdjustWindowRect(&r, STYLE, FALSE);
    int ww = r.right - r.left, wh = r.bottom - r.top;
    g_canvas = &c; g_app = &app;
    g_window = CreateWindowExW(0, cls.lpszClassName, wide(title).c_str(), STYLE, area.left + (area.right - area.left - ww) / 2, area.top + std::max(0L, (area.bottom - area.top - wh) / 2),
                               ww, wh, nullptr, nullptr, cls.hInstance, nullptr);
    if (!g_window) return false;
    ShowWindow(g_window, SW_SHOW);
    SetTimer(g_window, 1, TICK_MS, nullptr);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    g_app = nullptr;
    return true;
}

std::string pickImage() {
    wchar_t path[2048] = L"";
    std::wstring dir = wide(downloads());
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o; o.hwndOwner = g_window; o.lpstrFile = path; o.nMaxFile = 2048;
    o.lpstrFilter = L"ISO (*.iso)\0*.iso\0"; o.lpstrInitialDir = dir.c_str();
    o.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    return GetOpenFileNameW(&o) ? narrow(path) : "";
}
std::string downloads() {
    PWSTR p = nullptr;
    static const GUID DOWNLOADS = { 0x374DE290, 0x123F, 0x4565, { 0x91, 0x64, 0x39, 0xC4, 0x92, 0x5E, 0x46, 0x7B } };
    std::string s = SUCCEEDED(SHGetKnownFolderPath(DOWNLOADS, 0, nullptr, &p)) ? narrow(p) : "C:\\";
    CoTaskMemFree(p);
    return s;
}
void openUrl(const std::string& url) { ShellExecuteW(nullptr, L"open", wide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL); }

void burn(const flash::Order& order, const flash::Progress& progress) {
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);       // не заснуть посреди записи
    struct Awake { ~Awake() { SetThreadExecutionState(ES_CONTINUOUS); } } awake;
    flash::carryOut(order, progress);
}
}
