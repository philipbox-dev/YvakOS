// ЫвакОС - звуковая подсистема: события, микшер, громкость.

#pragma once
#include "../types.h"

namespace yvak::audio {
constexpr yvak::u32 RATE     = 48000;
constexpr int       CHANNELS = 2;

enum Event {
    SND_START,
    SND_LOGIN,
    SND_CLICK,
    SND_WIN_OPEN,
    SND_WIN_CLOSE,
    SND_ERROR,
    SND_DONE,
    SND_NOTIFY,
    SND_SHUTDOWN,
    SND_WARN,
    SND_DEVICE_IN,
    SND_DEVICE_OUT,
    SND_TRASH,
    SND_SHOT,
    // Эффекты закрытия окна (ui/closefx.hpp): стекло, вода, бумага, взрыв.
    SND_FX_GLASS,
    SND_FX_WATER,
    SND_FX_FIRE,
    SND_FX_BOOM,
    SND_COUNT
};

// Тема системных звуков: свои синтезированные или freedesktop.org, как в KDE.
// Номера хранятся в настройке snd.theme: новые темы только в конец.
enum Theme { THEME_YVAK, THEME_FREEDESKTOP, THEME_LEGACY, THEME_AURORA, THEME_ZEN };
void setTheme(int theme);
int theme();
// Системные события можно заглушить целиком, поток плеера при этом играет.
void setEventsOn(bool on);
bool eventsOn();

const char* eventFile(Event e);

bool fromFile(Event e);

yvak::u32 lengthMs(Event e);

void init();

bool ready();
const char* deviceName();

void play(Event e);
void stopAll();

void setVolume(int percent);
int  volume();
void setMuted(bool m);
bool muted();

void mix(yvak::i16* out, yvak::u32 frames);

// Куда идёт звук: в HDA (плата, HDMI видеокарты) или в USB-гарнитуру. Микшер крутит
// только выбранный вывод, второй получает тишину.
enum Output { OUT_HDA = 0, OUT_USB = 1, OUT_BT = 2 };
// Наушники Bluetooth пришли (звук переходит на них) или ушли (возвращается на прежнее место).
void setBluetooth(bool present);
bool bluetoothPresent();
void setOutput(int out);
int output();
// Звук для вывода out: смесь, если он выбран, иначе тишина.
void mixFor(int out, yvak::i16* buf, yvak::u32 frames);
// Есть ли рабочий вывод (HDA или USB).
bool anyOutput();

bool streamOpen();
yvak::u32 streamSpace();
yvak::u32 streamQueued();
yvak::u32 streamWrite(const yvak::i16* frames, yvak::u32 n);
void streamFlush();
void streamPause(bool p);
bool streamPaused();
void streamSetVolume(int percent);
int  streamVolume();

// Свой канал в микшере для каждого видео. Раньше все писали в общий поток плеера: два
// ролика со звуком сразу рвали его на куски вперемешку, а пауза одного глушила оба.
class Voice {
public:
    ~Voice() { close(); }
    bool open(const char* name);
    void close();
    yvak::u32 space() const;
    yvak::u32 write(const yvak::i16* frames, yvak::u32 n);
    void flush();
    void pause(bool p);
private:
    int id_ = -1;
};

void streamScope(yvak::i16* out, int n);

void reloadFromFs();

// Микшер по категориям (mixer::Category): система, музыка, видео, голос, игры. Проценты.
void setCategoryVolume(int cat, int pct);
int categoryVolume(int cat);
// Музыка и видео тише на время уведомлений.
void setDucking(bool on);
bool ducking();
}
