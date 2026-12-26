// Живая проверка клиента целиком: без настоящих ключей приложения дальше ответа
// API_ID_INVALID не пройти, но весь путь от очереди команд до событий он проверяет.
#include <cstdio>
#include "tg/client.hpp"
#include "tg/io.hpp"

using namespace yvak;
using namespace yvak::tg;

int main(int argc, char** argv) {
    FILE* f = fopen(argc > 1 ? argv[1] : "kernel/assets/tl.bin", "rb");
    static u8 t[1 << 20];
    size_t n = fread(t, 1, sizeof(t), f);
    fclose(f);
    if (!tlInit(t, n)) return 1;
    workerInit(nullptr, 0);
    setKeys(1, "00000000000000000000000000000000");
    bool asked = false, done = false;
    u64 stop = io::nowMs() + 25000;
    while (!done && io::nowMs() < stop) {
        workerStep();
        while (Event* e = nextEvent()) {
            if (e->type == EV_STATE) {
                printf("состояние %d\n", e->a);
                if (e->a == AS_NEED_PHONE && !asked) { asked = true; sendPhone("+79990000000"); }
            }
            if (e->type == EV_ERROR) { printf("ошибка: %s (%d)\n", e->text, e->a); done = true; }
            if (e->type == EV_SAVE) printf("сохранить %u байт\n", e->size);
            freeEvent(e);
        }
    }
    puts(done ? "tg client: OK" : "tg client: нет ответа");
    return done ? 0 : 1;
}
