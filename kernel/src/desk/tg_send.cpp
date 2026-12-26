// ЫвакОС - отправка файлов в Телеграм: картинки становятся фотографиями в jpeg.
#include "applist.hpp"
#include "fileutil.hpp"
#include "tg_app.hpp"
#include "../fs/ramfs.hpp"
#include "../ui/image.hpp"
#include "../lib/string.h"

namespace yvak::desk {
using namespace tg;
namespace {
constexpr u32 MAX_UPLOAD = 192u << 20;

bool isPicture(const char* name) {
    return hasExt(name, ".jpg") || hasExt(name, ".jpeg") || hasExt(name, ".png") || hasExt(name, ".qoi") || hasExt(name, ".webp") || hasExt(name, ".bmp") || hasExt(name, ".gif") || hasExt(name, ".tga") || hasExt(name, ".webp");
}

}

void tgSendSurface(PeerKey to, const Surface& s) { tgSendDialogSurface(to, s); }

void tgSendFile(PeerKey to, const char* path) {
    fs::Node* f = fs::resolve(path, nullptr);
    if (!f || f->isDir) return;
    if (isPicture(f->name)) { tgSendDialogFile(to, path); return; }
    if (!fs::load(f) || !f->size) { notify("Ывакграм", "Этот файл не прочитался.", "app-telegram", N_WARN); return; }
    if (f->size > MAX_UPLOAD) { notify("Ывакграм", "Файл слишком большой.", "app-telegram", N_WARN); return; }
    u8* copy = (u8*)allocBytes(f->size);
    if (!copy) { notify("Ывакграм", "Не хватило памяти на файл.", "app-telegram", N_WARN); return; }
    memcpy(copy, f->data, f->size);
    const char* mime = hasExt(f->name, ".mp3") ? "audio/mpeg" : hasExt(f->name, ".ogg") ? "audio/ogg" : hasExt(f->name, ".pdf") ? "application/pdf" :
                       hasExt(f->name, ".mp4") ? "video/mp4" : "application/octet-stream";
    upload(to, f->name, mime, copy, (u32)f->size, false, "", tgUploadBegin(to, f->name, (int)(f->size >> 10)));
}
}
