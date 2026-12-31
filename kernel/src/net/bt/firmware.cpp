// ЫвакОС - Bluetooth: прошивки адаптеров по имени (сами файлы в btfw.S).
#include "loader.hpp"
#include "../../lib/string.h"

extern "C" {
extern const yvak::u8 yvak_btfw_AthrBT_0x01020001_dfu[], yvak_btfw_AthrBT_0x01020001_dfu_end[];
extern const yvak::u8 yvak_btfw_AthrBT_0x01020200_dfu[], yvak_btfw_AthrBT_0x01020200_dfu_end[];
extern const yvak::u8 yvak_btfw_AthrBT_0x01020201_dfu[], yvak_btfw_AthrBT_0x01020201_dfu_end[];
extern const yvak::u8 yvak_btfw_AthrBT_0x11020000_dfu[], yvak_btfw_AthrBT_0x11020000_dfu_end[];
extern const yvak::u8 yvak_btfw_AthrBT_0x11020100_dfu[], yvak_btfw_AthrBT_0x11020100_dfu_end[];
extern const yvak::u8 yvak_btfw_AthrBT_0x31010000_dfu[], yvak_btfw_AthrBT_0x31010000_dfu_end[];
extern const yvak::u8 yvak_btfw_AthrBT_0x31010100_dfu[], yvak_btfw_AthrBT_0x31010100_dfu_end[];
extern const yvak::u8 yvak_btfw_AthrBT_0x41020000_dfu[], yvak_btfw_AthrBT_0x41020000_dfu_end[];
extern const yvak::u8 yvak_btfw_ibt_0040_0041_ddc[], yvak_btfw_ibt_0040_0041_ddc_end[];
extern const yvak::u8 yvak_btfw_ibt_0040_0041_sfi[], yvak_btfw_ibt_0040_0041_sfi_end[];
extern const yvak::u8 yvak_btfw_ibt_19_0_4_sfi[], yvak_btfw_ibt_19_0_4_sfi_end[];
extern const yvak::u8 yvak_btfw_ibt_20_0_3_sfi[], yvak_btfw_ibt_20_0_3_sfi_end[];
extern const yvak::u8 yvak_btfw_ibt_20_1_4_sfi[], yvak_btfw_ibt_20_1_4_sfi_end[];
extern const yvak::u8 yvak_btfw_ramps_0x01020001_26_dfu[], yvak_btfw_ramps_0x01020001_26_dfu_end[];
extern const yvak::u8 yvak_btfw_ramps_0x01020200_26_dfu[], yvak_btfw_ramps_0x01020200_26_dfu_end[];
extern const yvak::u8 yvak_btfw_ramps_0x01020200_40_dfu[], yvak_btfw_ramps_0x01020200_40_dfu_end[];
extern const yvak::u8 yvak_btfw_ramps_0x01020201_26_dfu[], yvak_btfw_ramps_0x01020201_26_dfu_end[];
extern const yvak::u8 yvak_btfw_ramps_0x01020201_40_dfu[], yvak_btfw_ramps_0x01020201_40_dfu_end[];
extern const yvak::u8 yvak_btfw_ramps_0x11020000_40_dfu[], yvak_btfw_ramps_0x11020000_40_dfu_end[];
extern const yvak::u8 yvak_btfw_ramps_0x11020100_40_dfu[], yvak_btfw_ramps_0x11020100_40_dfu_end[];
extern const yvak::u8 yvak_btfw_ramps_0x31010000_40_dfu[], yvak_btfw_ramps_0x31010000_40_dfu_end[];
extern const yvak::u8 yvak_btfw_ramps_0x31010100_40_dfu[], yvak_btfw_ramps_0x31010100_40_dfu_end[];
extern const yvak::u8 yvak_btfw_ramps_0x41020000_40_dfu[], yvak_btfw_ramps_0x41020000_40_dfu_end[];
}

namespace yvak::net::bt {
Blob firmware(const char* name) {
    static const struct { const char* name; const u8 *from, *to; } FILES[] = {
        { "AthrBT_0x01020001.dfu", yvak_btfw_AthrBT_0x01020001_dfu, yvak_btfw_AthrBT_0x01020001_dfu_end },
        { "AthrBT_0x01020200.dfu", yvak_btfw_AthrBT_0x01020200_dfu, yvak_btfw_AthrBT_0x01020200_dfu_end },
        { "AthrBT_0x01020201.dfu", yvak_btfw_AthrBT_0x01020201_dfu, yvak_btfw_AthrBT_0x01020201_dfu_end },
        { "AthrBT_0x11020000.dfu", yvak_btfw_AthrBT_0x11020000_dfu, yvak_btfw_AthrBT_0x11020000_dfu_end },
        { "AthrBT_0x11020100.dfu", yvak_btfw_AthrBT_0x11020100_dfu, yvak_btfw_AthrBT_0x11020100_dfu_end },
        { "AthrBT_0x31010000.dfu", yvak_btfw_AthrBT_0x31010000_dfu, yvak_btfw_AthrBT_0x31010000_dfu_end },
        { "AthrBT_0x31010100.dfu", yvak_btfw_AthrBT_0x31010100_dfu, yvak_btfw_AthrBT_0x31010100_dfu_end },
        { "AthrBT_0x41020000.dfu", yvak_btfw_AthrBT_0x41020000_dfu, yvak_btfw_AthrBT_0x41020000_dfu_end },
        { "ibt-0040-0041.ddc", yvak_btfw_ibt_0040_0041_ddc, yvak_btfw_ibt_0040_0041_ddc_end },
        { "ibt-0040-0041.sfi", yvak_btfw_ibt_0040_0041_sfi, yvak_btfw_ibt_0040_0041_sfi_end },
        { "ibt-19-0-4.sfi", yvak_btfw_ibt_19_0_4_sfi, yvak_btfw_ibt_19_0_4_sfi_end },
        { "ibt-20-0-3.sfi", yvak_btfw_ibt_20_0_3_sfi, yvak_btfw_ibt_20_0_3_sfi_end },
        { "ibt-20-1-4.sfi", yvak_btfw_ibt_20_1_4_sfi, yvak_btfw_ibt_20_1_4_sfi_end },
        { "ramps_0x01020001_26.dfu", yvak_btfw_ramps_0x01020001_26_dfu, yvak_btfw_ramps_0x01020001_26_dfu_end },
        { "ramps_0x01020200_26.dfu", yvak_btfw_ramps_0x01020200_26_dfu, yvak_btfw_ramps_0x01020200_26_dfu_end },
        { "ramps_0x01020200_40.dfu", yvak_btfw_ramps_0x01020200_40_dfu, yvak_btfw_ramps_0x01020200_40_dfu_end },
        { "ramps_0x01020201_26.dfu", yvak_btfw_ramps_0x01020201_26_dfu, yvak_btfw_ramps_0x01020201_26_dfu_end },
        { "ramps_0x01020201_40.dfu", yvak_btfw_ramps_0x01020201_40_dfu, yvak_btfw_ramps_0x01020201_40_dfu_end },
        { "ramps_0x11020000_40.dfu", yvak_btfw_ramps_0x11020000_40_dfu, yvak_btfw_ramps_0x11020000_40_dfu_end },
        { "ramps_0x11020100_40.dfu", yvak_btfw_ramps_0x11020100_40_dfu, yvak_btfw_ramps_0x11020100_40_dfu_end },
        { "ramps_0x31010000_40.dfu", yvak_btfw_ramps_0x31010000_40_dfu, yvak_btfw_ramps_0x31010000_40_dfu_end },
        { "ramps_0x31010100_40.dfu", yvak_btfw_ramps_0x31010100_40_dfu, yvak_btfw_ramps_0x31010100_40_dfu_end },
        { "ramps_0x41020000_40.dfu", yvak_btfw_ramps_0x41020000_40_dfu, yvak_btfw_ramps_0x41020000_40_dfu_end },
    };
    // Одна прошивка на несколько ревизий: в linux-firmware это ссылки.
    static const struct { const char *name, *file; } SAME[] = {
        { "ibt-20-1-3.sfi", "ibt-20-0-3.sfi" }, { "ibt-1040-0041.sfi", "ibt-0040-0041.sfi" },
        { "ibt-19-0-0.sfi", "ibt-19-0-4.sfi" }, { "ibt-19-0-1.sfi", "ibt-19-0-4.sfi" }, { "ibt-19-0-3.sfi", "ibt-19-0-4.sfi" },
    };
    for (const auto& s : SAME) if (!strcmp(s.name, name)) { name = s.file; break; }
    for (const auto& f : FILES) if (!strcmp(f.name, name)) return { f.from, (int)(f.to - f.from) };
    return {};
}
}
