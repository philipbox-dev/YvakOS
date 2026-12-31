// ЫвакОС - команда kbd: раскладки клавиатуры из терминала и текстового режима.

void xKbd() {
    namespace lay = keyboard::layouts;
    const char* a = argN(0);
    if (a && (streq(a, "list") || streq(a, "все"))) {
        for (int i = 0; i < lay::count(); ++i) pf("%s%s%s", lay::get(i).id, i + 1 == lay::count() ? "" : ", ", i % 14 == 13 ? "\n" : "");
        pr("\n");
        return;
    }
    if (a && streq(a, "next")) keyboard::toggleLayout();
    else if (a && a[0] != '-') {
        int list[keyboard::MAX_LAYOUTS];
        const int n = lay::parseList(a, list, keyboard::MAX_LAYOUTS);
        if (!n) { fail(1, "нет такой раскладки, список: kbd list"); return; }
        char s[96];
        lay::formatList(list, n, s, sizeof(s));
        desk::setCfg("kb.layouts", s);
        desk::applyKeyboard(true);
        if (strcmp(s, a)) pf("Взято: %s. Остальное не знаю, список: kbd list\n", s);
    } else if (a) { pr("kbd              какие раскладки включены\nkbd us,ru        включить эти, первая сразу\nkbd next         следующая\nkbd list         все, что есть\n"); g_status = 1; return; }
    for (int i = 0; i < keyboard::layoutCount(); ++i) {
        const lay::Layout& l = lay::get(keyboard::layoutAt(i));
        pf("%s %s  %s\n", i == keyboard::layoutIndex() ? "*" : " ", l.id, l.name);
    }
}
