#include "disk.hpp"
#include "lang.hpp"
#include <cstdlib>

namespace flash {
// YVAK_FLASH_FILE=путь: файл в списке дисков. Так проверяется весь путь, не трогая железо.
void addFileDisk(std::vector<DiskInfo>& v) {
    const char* path = getenv("YVAK_FLASH_FILE");
    if (!path) return;
    try {
        auto r = openFile(path);
        DiskInfo d;
        d.id = path; d.name = "YVAK_FLASH_FILE"; d.where = path; d.size = r->size(); d.removable = true; d.yvak = inspect(*r).yvak;
        v.insert(v.begin(), d);
    } catch (const Error&) {}
}

void carryOut(const Order& o, const Progress& progress) {
    Image image = openImage(openFile(o.image));
    if (!image.trusted && !o.unsignedOk)
        throw Error(L("Образ без подписи Ывак Inc.: он старше 2.1 или его кто-то изменил", "The image is not signed by Yvak Inc.: it is older than 2.1 or someone changed it"));
    Extra extra;
    extra.setup = o.setup; extra.linuxVersion = o.linuxVersion;
    if (!o.linux.empty()) extra.linux = openLinux(o.linux);
    auto disk = openDisk(o.disk);
    if (o.update) update(image, *disk, progress); else install(image, *disk, progress, extra);
}
}
