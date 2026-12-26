// Живая проверка протокола: ключ на настоящем сервере Telegram и шифрованный запрос.
// Не входит в make test, ей нужна сеть. Ключи приложения не нужны: ответ
// API_ID_INVALID на заведомо пустой api_id как раз доказывает, что сервер принял и
// расшифровал наше сообщение, а мы расшифровали его ответ.
#include <cstdio>
#include <cstring>
#include <vector>
#include "tg/io.hpp"
#include "tg/mtproto.hpp"
#include "tg/tl.hpp"

using namespace yvak;
using namespace yvak::tg;

struct H : Handler {
    bool done = false;
    void onResult(u64, const Obj* o) override {
        done = true;
        if (!o) { puts("ответ не разобрался"); return; }
        printf("ответ: %s", tlName(o->id));
        if (o->id == C_rpc_error) printf(" %d %s", (int)o->num("error_code"), o->str("error_message"));
        puts("");
    }
    void onUpdate(const Obj* o) override { printf("событие: %s\n", tlName(o->id)); }
};

int main(int argc, char** argv) {
    FILE* f = fopen(argc > 1 ? argv[1] : "kernel/assets/tl.bin", "rb");
    static u8 t[1 << 20];
    size_t n = fread(t, 1, sizeof(t), f);
    fclose(f);
    if (!tlInit(t, n)) { puts("таблица не загрузилась"); return 1; }
    const u32 ip = 149u << 24 | 154u << 16 | 167u << 8 | 50u;
    Conn c;
    if (!c.open(ip, 443, 2)) { puts("нет соединения"); return 1; }
    AuthKey k{};
    int delta = 0;
    char err[ERR_LEN] = "";
    u64 t0 = io::nowMs();
    if (!createAuthKey(c, 2, k, delta, err)) { printf("ключ не выработан: %s\n", err); return 1; }
    printf("ключ готов за %llu мс, id %016llx, расхождение часов %d с\n", (unsigned long long)(io::nowMs() - t0), (unsigned long long)k.id, delta);

    Session s;
    s.bind(&c, k, delta);
    Out q;
    q.u32le(F_invokeWithLayer).u32le(232);
    q.u32le(F_initConnection).u32le(0).u32le(1).str("YvakOS").str("0.1").str("0.1").str("ru").str("").str("ru");
    q.u32le(F_help_getNearestDc);
    u64 id = s.call(q);
    if (!id) { puts("запрос не ушёл"); return 1; }
    H h;
    u64 stop = io::nowMs() + 15000;
    while (!h.done && io::nowMs() < stop) if (!s.poll(500, h)) { puts("сессия оборвалась"); return 1; }
    if (!h.done) { puts("ответа нет"); return 1; }
    puts("tg live: OK");
    return 0;
}
