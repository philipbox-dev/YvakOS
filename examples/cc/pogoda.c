// Погода на ЫвакСС: сеть (http_get), окно своего размера и заголовок.
// Запуск: cc ~/Примеры/pogoda.c     (или открыть в ЫвакIDE и нажать Запустить)
//
// Данные берутся с open-meteo.com по HTTPS. Окно можно тянуть: программа ловит
// событие YV_EV_RESIZE и перерисовывает себя под новый размер без растяжения.

typedef struct { char name[32]; double lat, lon; } Gorod;

Gorod goroda[] = {
    { "Москва", 55.75, 37.62 },
    { "Санкт-Петербург", 59.94, 30.31 },
    { "Новосибирск", 55.03, 82.92 },
    { "Владивосток", 43.12, 131.89 },
};
#define N 4

double temp[N], veter[N];
int est[N];
char otvet[8192];

// Число после "ключ": в JSON. Разбор на коленке, зато видно, как он устроен.
double chislo(char* json, char* klyuch, int* nashel) {
    char shablon[64];
    sprintf(shablon, "\"%s\":", klyuch);
    char* p = strstr(json, shablon);
    *nashel = p != 0;
    return p ? atof(p + strlen(shablon)) : 0;
}

void zagruzit(int i) {
    char url[256];
    sprintf(url, "https://api.open-meteo.com/v1/forecast?current=temperature_2m,wind_speed_10m&latitude=%.2f&longitude=%.2f",
            goroda[i].lat, goroda[i].lon);
    long n = http_get(url, otvet, sizeof(otvet) - 1);
    est[i] = 0;
    if (n <= 0) return;
    char* tek = strstr(otvet, "\"current\":");   // в начале ответа те же имена у единиц
    if (!tek) return;
    int a, b;
    temp[i] = chislo(tek, "temperature_2m", &a);
    veter[i] = chislo(tek, "wind_speed_10m", &b);
    est[i] = a && b;
}

void narisovat() {
    int w = canvas_w(), h = canvas_h();
    clear(0x10131C);
    text(24, 20, "Погода сейчас", 0xFBF7EE);
    int stroka = (h - 70) / N;
    for (int i = 0; i < N; i++) {
        int y = 60 + i * stroka;
        rect(16, y, w - 32, stroka - 8, 0x1C2230);
        text(32, y + 12, goroda[i].name, 0xFBF7EE);
        char s[96];
        if (est[i]) sprintf(s, "%.1f град, ветер %.0f км/ч", temp[i], veter[i]);
        else sprintf(s, "нет данных");
        text(w * 2 / 5, y + 12, s, est[i] ? (temp[i] < 0 ? 0x7FB6FF : 0xF2B229) : 0xE04A33);
        // Полоска температуры от -30 до +40.
        if (est[i]) {
            int dlina = (int)((temp[i] + 30) / 70 * (w - 64));
            if (dlina < 2) dlina = 2;
            rect(32, y + stroka - 22, dlina, 6, temp[i] < 0 ? 0x3D6FE0 : 0xE04A33);
        }
    }
    flush();
}

int main() {
    canvas_size(720, 360);
    window_title("Погода на Си");
    clear(0x10131C);
    text(24, 20, "Загружаю...", 0xFBF7EE);
    flush();
    for (int i = 0; i < N; i++) zagruzit(i);
    narisovat();
    yv_event e;
    for (;;) {
        while (poll(&e)) {
            if (e.type == YV_EV_CLOSE) return 0;
            if (e.type == YV_EV_RESIZE && e.x >= 320 && e.y >= 240) { canvas_size(e.x, e.y); narisovat(); }
            if (e.type == YV_EV_KEY && (e.code == 'r' || e.code == 0x43A)) { for (int i = 0; i < N; i++) zagruzit(i); narisovat(); }
        }
        wait();
    }
}
