// ЫвакОС - веб-страница: загрузка (в фоновом потоке), картинки, вёрстка в

#pragma once
#include "dom.hpp"
#include "../ui/core.hpp"
#include "../ui/text.hpp"
#include "../lib/lock.hpp"

namespace yvak::ui { class Painter; }

namespace yvak::web {
enum ImgState : u8 { IMG_WAIT, IMG_LOADING, IMG_OK, IMG_FAIL };
struct PageImage {
    char* url = nullptr;
    volatile u8 state = IMG_WAIT;
    int w = 0, h = 0;
    ui::Surface surf;
    ui::Surface scaled;
    ui::Surface bgScaled;   // под фон (cover и contain): свой размер, не тот, что у <img>
    bool ownUrl = false;    // адрес в куче (картинку добавили после разбора страницы)
};

struct Page {
    Arena arena;
    Node* root = nullptr;
    char url[2048] = {};
    char base[2048] = {};
    char title[256] = {};
    char refresh[1024] = {};
    int  refreshSec = -1;
    int  status = 0;
    char error[200] = {};
    bool isImage = false;
    PageImage* imgs = nullptr;
    volatile int nimg = 0;
    int imgCap = 0;
    Lock imgLk;             // добавление картинок на ходу (скрипты, фоны)
    volatile u32 imgVersion = 0;
    volatile bool abandoned = false;
    int refs = 1;
    u64 bytes = 0;
    int sheets = 0;
    u64 loadMs = 0;

    StyleSet* styles = nullptr;
    void* script = nullptr;
    volatile bool restyle = false;

    bool download = false;
    u8* raw = nullptr;
    u64 rawLen = 0;
    char fileName[128] = {};
};

void pageRelease(Page* p);
// Картинка страницы по адресу (относительно страницы): номер в imgs, новую - в очередь
// загрузки. -1, если мест нет. Зовут скрипты (img.src) и отрисовка (фоны).
int pageImage(Page* p, const char* src);
void setImagesEnabled(bool on);
void setScriptsEnabled(bool on);

struct Loader {
    Lock lock;

    char url[2048] = {};
    char* post = nullptr;
    char* data = nullptr;
    u64 dataLen = 0;
    int viewportW = 1000;
    bool saveOnly = false;      // любой ответ отдать файлом: "Сохранить картинку"
    volatile u32 want = 0;
    volatile bool dead = false;

    volatile u32 done = 0;
    Page* result = nullptr;
    volatile u64 got = 0, total = 0;
    volatile int phase = 0;
    Page* current = nullptr;
};

Loader* loaderNew();
void loaderClose(Loader* l);

void navigate(Loader* l, const char* url, const char* post, int viewportW);

void navigateHtml(Loader* l, const char* url, const char* html, int viewportW);

void resolveRef(const char* base, const char* ref, char* out, int cap);

Page* takeResult(Loader* l);
bool loading(Loader* l);

enum ItemKind : u8 { IT_BOX, IT_TEXT, IT_IMAGE, IT_CONTROL, IT_BULLET, IT_CLIP, IT_UNCLIP };

struct Item {
    u8 kind;
    u8 deco = 0;
    u8 bw[4] = {0, 0, 0, 0};
    u8 bullet = 0;
    u8 layer = 0;
    i16 radius = 0;
    i16 asc = 0;
    int x = 0, y = 0, w = 0, h = 0;
    const ui::Face* face = nullptr;
    u32 color = 0, bg = 0;
    u32 bc[4] = {0, 0, 0, 0};
    const char* text = nullptr;
    int len = 0;
    Node* link = nullptr;
    Node* node = nullptr;
    int img = -1;
};

struct Layout {
    Arena arena;
    Item* items = nullptr;
    int n = 0, cap = 0;
    int width = 0, height = 0;
    u32 bg = 0xFFFFFFFF;
    int anchorY = -1;
    bool needImages = false;
};

struct LayoutOpts {
    int width = 800;
    int zoom = 100;
    const char* anchor = nullptr;
};

void layoutPage(Layout& L, Page* page, const LayoutOpts& o);
void layoutFree(Layout& L);

struct PaintOpts {
    Node* hoverLink = nullptr;
    Node* focusCtl = nullptr;
    int caret = 0;
    bool caretOn = false;
    u32 accent = 0xFFC0392B;
};

void paintLayout(ui::Painter& p, Layout& L, Page* page, int ox, int oy, int top, int bottom, const PaintOpts& o);

void urlEncode(const char* s, char* out, int cap, bool form);

bool formData(Page* page, Node* control, Node* submitter, char* actionOut, int acap, char* data, int dcap, bool& post);
Node* formOf(Node* control);

void ensureValue(Page* page, Node* n);
const char* inputType(const Node* n);
bool isTextInput(const Node* n);
}
