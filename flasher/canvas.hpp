// Рисование прошивальщика: скруглённые плашки, буквы и значки из atlas.bin.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

enum Face { F_SMALL, F_BODY, F_SEMI, F_TITLE, F_ICON, F_ICON_BIG };
enum Icon { I_USB, I_DRIVE, I_DOWNLOAD, I_FOLDER, I_CHECK, I_X, I_REFRESH, I_ALERT, I_DONE };

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    bool has(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    int right() const { return x + w; }
    int bottom() const { return y + h; }
    Rect in(int d) const { return { x + d, y + d, w - 2 * d, h - 2 * d }; }
};

// Координаты логические, scale в процентах: 100, 125, 150 или 200.
class Canvas {
public:
    Canvas(int w, int h, int scale);
    int scale;
    int width, height;                       // в точках экрана
    std::vector<uint32_t> px;                // 0x00RRGGBB
    void clear(uint32_t c);
    void fill(Rect r, int radius, uint32_t c, int alpha = 255);
    void frame(Rect r, int radius, uint32_t fill, uint32_t line, int thick);   // плашка с обводкой
    void clip(Rect r); void unclip();
    int text(int x, int y, const std::string& s, Face f, uint32_t c, int maxW = 0);     // ширина; maxW - обрезать с точками
    void textIn(Rect r, const std::string& s, Face f, uint32_t c, int align = 0);       // 0 влево, 1 по центру, 2 вправо
    int wrap(Rect r, const std::string& s, Face f, uint32_t c, int lineH);              // высота
    int measure(const std::string& s, Face f);
    void icon(Rect r, Icon i, bool big, uint32_t c);
    static int nearestScale(int percent);
private:
    struct Glyph { int w, h, x, y, adv; const uint8_t* px; };
    std::vector<Glyph> glyphs[6];
    std::vector<uint32_t> codes[6];
    int cx0, cy0, cx1, cy1;
    int s(int v) const { return v * scale / 100; }
    const Glyph* glyph(Face f, uint32_t cp) const;
    void blend(int x, int y, uint32_t c, int a);
    void draw(const Glyph& g, int x, int y, uint32_t c);
    int run(int x, int y, const std::vector<uint32_t>& t, Face f, uint32_t c, bool paint);
};
