// ЫвакОС - субтитры и запомненное место для окна видео.
#pragma once
#include "fileutil.hpp"
#include "../media/subs.hpp"

namespace yvak::desk {
class SubTrack {
public:
    ~SubTrack() { clear(); }
    SubTrack() = default;
    SubTrack(const SubTrack&) = delete;
    SubTrack& operator=(const SubTrack&) = delete;
    // false - файла нет, он слишком велик или реплик в нём не нашлось.
    bool load(fs::Node* f);
    void clear();
    bool loaded() const { return n_ > 0; }
    // Меняет набор видимых реплик. true, если картинку надо перерисовать.
    bool at(u64 ms);
    bool showing() const { return shown_ > 0; }
    void paint(Painter& p, Rect video) const;
private:
    static constexpr int MAX_CUES = 12000, MAX_FILE = 4 * 1024 * 1024, MAX_SHOWN = 3;
    char* text_ = nullptr;
    media::subs::Cue* cues_ = nullptr;
    int n_ = 0, shown_ = 0;
    int which_[MAX_SHOWN] = {};
};

// Файлы субтитров рядом с фильмом, до max полных путей.
int findSubs(fs::Node* movie, char (*paths)[300], int max);

u64  videoMark(const char* path);
// ms == 0 - забыть.
void setVideoMark(const char* path, u64 ms);
}
