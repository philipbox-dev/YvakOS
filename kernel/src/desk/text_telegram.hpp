// ЫвакОС - Телеграм в текстовом режиме: вход по шагам, список чатов, переписка,
// отправка текста. Тот же клиент MTProto из tg/, что и у окна в графике, и тот же
// файл сессии ~/.telegram/session: вошли в одной сборке - вошли во всех.
#pragma once
#include "text_grid.hpp"
#include "../ui/wm.hpp"
#include "../tg/client.hpp"

namespace yvak::desk::tgrid {

class TextTg {
public:
    // Каждый кадр: разобрать события клиента. Клиент поднимается при первом открытии
    // экрана или сразу, если сессия уже есть.
    void tick();
    void paint(Grid& g, int c, int r, int w, int h);
    // false - клавиша не нужна (Esc в списке чатов: выйти из экрана).
    bool key(const ui::KeyEvent& e);
    void open();                     // экран показали
    const char* keysHint() const;
    int unread() const;              // для меню: сколько непрочитанного

private:
    static constexpr int MAX_DIALOGS = 200, MAX_MSGS = 300, TEXT_LEN = 512, INPUT_LEN = 1024;
    struct Dlg { tg::PeerKey peer; char name[48]; int unread, date; bool readOnly, pinned; };
    struct Line { int id; bool out; char from[40]; char text[TEXT_LEN]; };

    bool started_ = false;
    int auth_ = tg::AS_CONNECTING;
    char status_[160] = "";
    int keyStep_ = 0;                // вход: 0 api_id, 1 api_hash
    int apiId_ = 0;

    Dlg dlg_[MAX_DIALOGS];
    int ndlg_ = 0, sel_ = 0, top_ = 0;
    bool inChat_ = false;
    tg::PeerKey open_;
    Line* msgs_ = nullptr;           // MAX_MSGS строк, выделяется при первом чате
    int nmsg_ = 0, scroll_ = 0;
    bool markedRead_ = false;

    char input_[INPUT_LEN] = "";
    int inputLen_ = 0;

    void startClient();
    void handle(tg::Event* e);
    void onDialog(const tg::DialogInfo& d);
    void onMessage(const tg::Msg& m, int kind);
    void openChat(int i);
    void submit();
    void saveSession(const u8* d, u32 n);
    Dlg* find(const tg::PeerKey& p);
    void sortDialogs();
    void paintLogin(Grid& g, int c, int r, int w, int h);
    void paintList(Grid& g, int c, int r, int w, int h);
    void paintChat(Grid& g, int c, int r, int w, int h);
    void paintInput(Grid& g, int c, int r, int w, const char* prompt, bool secret);
};
}
