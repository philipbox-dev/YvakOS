#include "disk.hpp"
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
}
