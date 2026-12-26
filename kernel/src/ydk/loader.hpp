#pragma once
#include "../types.h"
#include "../../../ydk/include/yvak/driver.h"

namespace yvak::ydk {
struct Image {
    YvDriver driver;
    usize used, codeBytes;
};
// arena выровнена по странице. nullptr означает успех.
const char* link(const u8* file, usize size, u8* arena, usize capacity, Image& out);
void loadBootDriver(const u8* file, usize size);
}
