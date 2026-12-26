#include "ydk/loader.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <elf.h>
#include <fstream>
#include <iterator>
#include <vector>

using namespace yvak;
alignas(4096) static u8 arena[64*1024];

int main(int argc, char** argv) {
    assert(argc == 2);
    std::ifstream input(argv[1], std::ios::binary);
    std::vector<u8> file(std::istreambuf_iterator<char>{input}, {});
    ydk::Image image{};
    auto load = [&] { return ydk::link(file.data(), file.size(), arena, sizeof(arena), image); };
    assert(!load());
    assert(!strcmp(image.driver.name, "hostbridge"));
    assert(image.codeBytes && image.codeBytes < image.used);
    assert((uintptr_t)image.driver.probe - (uintptr_t)arena < image.codeBytes);
    assert(ydk::link(file.data(), file.size(), arena, 4096, image));
    for (usize n = 0; n < file.size(); ++n)
        assert(ydk::link(file.data(), n, arena, sizeof(arena), image));

    Elf64_Ehdr h;
    memcpy(&h, file.data(), sizeof(h));
    auto sh = [&](unsigned i) {
        Elf64_Shdr s;
        memcpy(&s, file.data()+h.e_shoff+i*sizeof(s), sizeof(s));
        return s;
    };
    auto reject = [&](usize offset, auto value, const char* message) {
        auto copy = file;
        memcpy(file.data()+offset, &value, sizeof(value));
        auto error = load();
        assert(error && !strcmp(error, message));
        memcpy(file.data()+offset, copy.data()+offset, sizeof(value));
    };
    reject(offsetof(Elf64_Ehdr, e_machine), u16(EM_AARCH64), "expected x86-64 ET_REL");
    reject(offsetof(Elf64_Ehdr, e_shoff), UINT64_MAX, "section table");
    bool desc = false, reloc = false;
    for (int i = 1; i < h.e_shnum; ++i) {
        auto s = sh(i);
        auto name = (const char*)file.data()+sh(h.e_shstrndx).sh_offset+s.sh_name;
        if (!strcmp(name, ".yvdrv")) {
            desc = true;
            reject(s.sh_offset, u32(2), "driver ABI");
            reject(s.sh_offset+offsetof(YvDriver, name), u8(0), "driver name");
        }
        if (!strcmp(name, ".rela.yvdrv")) {
            reloc = true;
            reject(s.sh_offset, UINT64_MAX, "relocation bounds");
            reject(s.sh_offset+8, u32(255), "unsupported relocation");
            reject(s.sh_offset+16, u64(4096), "probe outside code");
            reject(h.e_shoff+i*sizeof(s)+offsetof(Elf64_Shdr, sh_link), u32(0), "relocation table");
        }
    }
    assert(desc && reloc && !load());
    puts("ydk: ok");
}
