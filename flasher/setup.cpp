#include "setup.hpp"
#include "core.hpp"
#include "lang.hpp"
#include "lib/preset.hpp"
#include <algorithm>
#include <cstring>
#include <ctime>
#include <random>

using yvak::preset::Preset;

const std::vector<Feature> FEATURES = {
    { "connect,phonescreen", "Ывак Connect: телефон как пульт", "Yvak Connect: phone as a remote" },
    { "share", "Передача файлов на телефон", "File transfer to a phone" },
    { "vpn", "VPN", "VPN" },
    { "telegram", "Ывакграм", "Yvakgram" },
    { "lxstore,lxterm,claude", "Программы Linux", "Linux programs" },
    { "packages", "Установка пакетов", "Installing packages" },
    { "terminal", "Терминал", "Terminal" },
    { "razum", "Разум (языковая модель)", "Razum (language model)" },
    { "update", "Обновления", "Updates" },
    { "install", "Установка на другой диск", "Installing to another disk" },
};

namespace {
// Открытый пароль живёт только в памяти прошивальщика.
void seal(Preset& p) {
    if (!p.password[0]) return;
    std::vector<uint8_t> work(yvak::passhash::workSize());
    yvak::u8 salt[yvak::passhash::SALT];
    std::random_device rd;
    for (auto& b : salt) b = yvak::u8(rd());
    if (!yvak::passhash::make(p.password, salt, work.data(), p.pass)) throw flash::Error(L("Не вышло подготовить пароль", "Could not prepare the password"));
    yvak::sealed::wipe(p.password, sizeof p.password);
}
std::string render(const Preset& p) {
    char out[yvak::preset::TEXT_MAX];
    int n = yvak::preset::render(p, out, sizeof out);
    if (n <= 0) throw flash::Error(L("Возможности заданы с ошибкой", "The options are not valid"));
    return { out, size_t(n) };
}
int zoneMinutes() {
    time_t now = time(nullptr);
    tm local = *localtime(&now), utc = *gmtime(&now);
    utc.tm_isdst = local.tm_isdst;
    return int(difftime(mktime(&local), mktime(&utc)) / 60);
}
template <size_t N> void copy(char (&to)[N], const std::string& s) { size_t n = std::min(s.size(), N - 1); memcpy(to, s.data(), n); to[n] = 0; }
}

size_t Setup::limit(Field f) {
    switch (f) {
        case LOGIN: return sizeof(Preset::login) - 1;
        case SSID: return sizeof(Preset::ssid) - 1;
        default: return 63;
    }
}
bool Setup::empty() const {
    return std::all_of(std::begin(field), std::end(field), [](auto& s) { return s.empty(); }) && std::find(on.begin(), on.end(), false) == on.end();
}
std::string Setup::problem() const {
    if (field[PASS] != field[PASS2]) return L("Пароли не совпадают", "The passwords do not match");
    if (!field[PASS].empty() && field[NAME].empty() && field[LOGIN].empty()) return L("Для пароля нужно имя пользователя", "A password needs a user name");
    if (!yvak::preset::loginOk(field[LOGIN].c_str())) return L("В логине нельзя пробел, \"/\", \":\" и точку в начале", "No spaces, \"/\", \":\" or leading dot in the login");
    if (!field[KEY].empty() && field[SSID].empty()) return L("Для пароля Wi-Fi нужно имя сети", "A Wi-Fi password needs a network name");
    if (!field[KEY].empty() && field[KEY].size() < 8) return L("Пароль Wi-Fi не короче 8 знаков", "A Wi-Fi password has at least 8 characters");
    return "";
}
std::string Setup::summary() const {
    std::string s;
    auto add = [&](const std::string& t) { s += (s.empty() ? "" : ", ") + t; };
    if (!field[NAME].empty() || !field[LOGIN].empty()) add(L("пользователь ", "user ") + (field[NAME].empty() ? field[LOGIN] : field[NAME]));
    if (!field[SSID].empty()) add("Wi-Fi");
    if (linux) add("Linux");
    if (auto n = std::count(on.begin(), on.end(), false)) add(L("выключено: ", "turned off: ") + std::to_string(n));
    return s;
}
std::string Setup::text() const {
    if (empty()) return "";
    if (auto bad = problem(); !bad.empty()) throw flash::Error(bad);
    Preset p;
    copy(p.name, field[NAME]); copy(p.login, field[LOGIN]); copy(p.password, field[PASS]);
    copy(p.ssid, field[SSID]); copy(p.key, field[KEY]);
    copy(p.lang, english ? "en" : "ru");
    std::string off;
    for (size_t i = 0; i < on.size(); ++i) if (!on[i]) off += (off.empty() ? "" : ",") + std::string(FEATURES[i].ids);
    if (off.size() >= sizeof p.off) throw flash::Error(L("Возможности заданы с ошибкой", "The options are not valid"));
    copy(p.off, off);
    p.tz = zoneMinutes();
    seal(p);
    return render(p);
}

std::string finishSetup(const std::string& text) {
    Preset p;
    int bad;
    if (!yvak::preset::parse(text.data(), text.size(), p, bad)) throw flash::Error(L("Файл настроек с ошибкой, строка ", "Error in the setup file, line ") + std::to_string(bad));
    seal(p);
    return render(p);
}
