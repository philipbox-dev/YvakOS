// ЫвакОС - команда bt: Bluetooth из терминала и текстового режима.

void btList(const net::bt::service::View& v) {
    using namespace net::bt;
    if (!v.present) { pr("Адаптера Bluetooth нет. На ноутбуке проверьте переключатель радио и настройку в BIOS.\n"); return; }
    if (!v.on) { pr("Bluetooth выключен. Включить: bt on\n"); return; }
    if (!v.ready) { pr(v.state[0] ? v.state : "Адаптер запускается"); pr("\n"); return; }
    pr(v.searching ? "Идёт поиск, список пополняется.\n" : "Bluetooth включён. Искать новые: bt search\n");
    if (v.error[0]) { pr(v.error); pr("\n"); }
    service::Media m;
    service::media(m);
    if (m.up) pf("Музыка: %s %s%s%s%s%s\n", m.receive ? "с устройства" : "в наушники", m.name, m.playing ? "" : ", тишина", m.title[0] ? ": " : "", m.title, m.controls ? " (bt play | pause | next | prev)" : "");
    for (int i = 0; i < v.n; ++i) {
        const service::Item& x = v.item[i];
        const char* st = service::stepName(x.step, x.known);
        pf("%d. %s, %s%s%s%s\n", i + 1, x.name[0] ? x.name : "без имени", service::whatName(x.what), st[0] ? ", " : "", st, x.known ? "" : " (новое)");
        if (x.canNet) pf("   интернет: %s\n", x.netUp ? "идёт" : x.net ? "включён, телефон не ответил" : "есть, включить: bt net on");
        if (x.canSms) pf("   сообщения: %s\n", x.sms && x.mine ? "включены, список: bt sms" : "есть, включить: bt sms on");
    }
    if (!v.n && !v.searching) pr("Знакомых устройств пока нет.\n");
    const char* who = v.askName[0] ? v.askName : "Устройство";
    if (v.ask.kind == Ask::CONFIRM) pf("%s показывает %06u? Если цифры те же: bt yes, иначе bt no\n", who, v.ask.digits);
    if (v.ask.kind == Ask::SHOW) pf("Наберите на устройстве \"%s\" %06u и нажмите Enter\n", who, v.ask.digits);
    if (v.ask.kind == Ask::ENTER) pf("%s показывает шесть цифр. Введите их: bt code 123456\n", who);
}

void xBt() {
    namespace bts = net::bt::service;
    using net::bt::Ask; using net::bt::Step;
    static bts::View v;
    if (!g_remote) bts::setUser(userLogin());                     // в текстовом режиме стола нет, сказать больше некому
    bts::view(v);
    const char *a = argN(0), *b = argN(1);
    auto is = [&](const char* s) { return a && streq(a, s); };
    if (!a) { btList(v); return; }
    if (is("on") || is("вкл") || is("off") || is("выкл")) {
        const bool on = is("on") || is("вкл");
        bts::setOn(on);
        pr(on ? "Bluetooth включён.\n" : "Bluetooth выключен, устройства отключены.\n");
        return;
    }
    if (!v.present || !v.ready) { btList(v); g_status = 1; return; }
    if (is("yes") || is("no") || is("code")) {
        if (g_remote) { fail(1, "сопрягать устройства можно только за самим компьютером"); return; }
        int digits = 0;
        if (v.ask.kind == Ask::NONE) { fail(1, "никто ничего не спрашивал"); return; }
        if (is("code") && (!b || !parseNum(b, digits) || digits < 0 || digits > 999999)) { fail(1, "нужны шесть цифр с устройства: bt code 123456"); return; }
        if (is("yes") && v.ask.kind == Ask::ENTER) { fail(1, "нужны цифры с устройства: bt code 123456"); return; }
        bts::answer(!is("no"), (u32)digits);
    } else if (is("search") || is("поиск")) {
        bts::search(true);
        for (int i = 0; i < 120 && !g_cancel; ++i) sched::nap(50);
        bts::view(v);
        btList(v);
        return;
    } else if (is("play") || is("pause") || is("next") || is("prev")) {
        namespace rc = net::bt::avrcp;
        if (!bts::press(is("play") ? rc::PLAY : is("pause") ? rc::PAUSE : is("next") ? rc::NEXT : rc::PREV)) fail(1, "музыка с телефона сейчас не подключена");
        return;
    } else if (is("net") || is("sms")) {
        const bool sms = is("sms");
        const bool on = b && streq(b, "on"), off = b && streq(b, "off");
        if (g_remote && sms) { fail(1, "сообщения телефона видны только за самим компьютером"); return; }
        if (on || off) {
            bool any = false;
            for (int i = 0; i < v.n; ++i) if (v.item[i].step == Step::READY && (sms ? v.item[i].canSms : v.item[i].canNet)) {
                any = true;
                if (!sms) bts::setNet(v.item[i].a, on);
                else if (!v.item[i].mine) { fail(1, "этот телефон подключал другой человек"); return; }
                else bts::setSms(v.item[i].a, on);
            }
            if (!any) { fail(1, sms ? "нет подключённого телефона с сообщениями" : "нет подключённого телефона с раздачей интернета"); return; }
            if (on) pr("Если телефон спросит, разрешите.\n");
            return;
        }
        if (!sms) { pr("bt net on | off\n"); g_status = 1; return; }
        static bts::Inbox box;
        bts::inbox(box);
        if (!box.any || box.state != net::bt::Messages::State::READY) { fail(1, "сообщений нет: телефон не подключён или не дал доступ. Включить: bt sms on"); return; }
        if (b && streq(b, "send")) {
            const char* to = argN(2);
            char text[600]; int k = 0;
            for (int i = 3; argN(i); ++i) { if (i > 3 && k < 598) text[k++] = ' '; for (const char* c = argN(i); *c && k < 598; ++c) text[k++] = *c; }
            text[k] = 0;
            if (!to || !k) { fail(1, "нужно так: bt sms send +79001234567 текст"); return; }
            if (!bts::sendSms(to, text)) { fail(1, "не отправить: проверьте номер"); return; }
            for (int i = 0; i < 200 && !g_cancel; ++i) { sched::nap(50); bts::inbox(box); if (!box.sending) break; }
            if (box.sent == 2) pr("Отправлено.\n"); else fail(1, "телефон не отправил сообщение");
            return;
        }
        for (int i = box.n - 1; i >= 0; --i) {
            const net::bt::Sms& s = box.sms[i];
            pf("%s%s  %s\n  %s\n", s.read ? "" : "* ", s.name[0] ? s.name : s.number, s.name[0] ? s.number : "", s.text);
        }
        if (!box.n) pr("Сообщений нет.\n");
        return;
    } else if (is("connect") || is("disconnect") || is("forget")) {
        int k = 0;
        if (!b || !parseNum(b, k) || k < 1 || k > v.n) { fail(1, "нужен номер из списка: bt %s 1", a); return; }
        const bts::Item x = v.item[k - 1];
        if (is("disconnect")) { bts::disconnect(x.a); return; }
        if (g_remote) { fail(1, "сопрягать устройства можно только за самим компьютером"); return; }
        if (is("forget")) { bts::forget(x.a); pf("%s больше не подключится само.\n", x.name[0] ? x.name : "Устройство"); return; }
        bts::connect(x.a);
    } else {
        pr("bt                        состояние и список устройств\nbt on | off               включить, выключить\nbt search                 искать новые, 6 секунд\n"
           "bt connect N              подключить устройство N из списка (новое сопрягается)\nbt disconnect N           отключить\nbt forget N               забыть\n"
           "bt yes | no | code ЦИФРЫ  ответить на вопрос при сопряжении\n"
           "bt play | pause | next | prev   музыка телефона\nbt net on | off           интернет телефона\nbt sms [on | off]         сообщения телефона\nbt sms send НОМЕР ТЕКСТ   отправить сообщение\n");
        g_status = 1;
        return;
    }
    // Ждём, чем кончится: подключилось, спросило или отказало.
    for (int i = 0; i < 400 && !g_cancel; ++i) {
        sched::nap(50);
        bts::view(v);
        bool busy = false;
        for (int k = 0; k < v.n; ++k) busy |= v.item[k].step == Step::CONNECTING || v.item[k].step == Step::SECURING || v.item[k].step == Step::OPENING;
        if (v.ask.kind != Ask::NONE || (!busy && i > 4)) break;
    }
    btList(v);
    if (v.error[0]) g_status = 1;
}
