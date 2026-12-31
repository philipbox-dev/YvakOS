#!/usr/bin/env python3
# ЫвакОС - таблицы раскладок клавиатуры из базы xkeyboard-config через libxkbcommon.
# Нужен только тому, кто добавляет раскладку: результат лежит в репозитории.
#   python3 tools/genlayouts.py > kernel/src/drivers/layouts_data.inc
import ctypes as C, sys, unicodedata as U

# имя в настройке, подпись на панели, название, раскладка xkb, вариант
LIST = [
    ("us", "EN", "Английская (США)", "us", ""),
    ("gb", "UK", "Английская (Британия)", "gb", ""),
    ("us-intl", "EN", "Английская с акцентами", "us", "intl"),
    ("dvorak", "DV", "Дворак", "us", "dvorak"),
    ("colemak", "CO", "Колемак", "us", "colemak"),
    ("colemak-dh", "CO", "Колемак DH", "us", "colemak_dh"),
    ("workman", "WO", "Уоркман", "us", "workman"),
    ("ru", "RU", "Русская", "ru", ""),
    ("ru-typewriter", "RU", "Русская, машинопись", "ru", "typewriter"),
    ("ru-phonetic", "RU", "Русская, фонетическая", "ru", "phonetic"),
    ("ua", "UA", "Украинская", "ua", ""),
    ("by", "BY", "Белорусская", "by", ""),
    ("kz", "KZ", "Казахская", "kz", ""),
    ("tt", "TT", "Татарская", "ru", "tt"),
    ("bak", "BA", "Башкирская", "ru", "bak"),
    ("kg", "KG", "Киргизская", "kg", ""),
    ("tj", "TJ", "Таджикская", "tj", ""),
    ("uz", "UZ", "Узбекская", "uz", ""),
    ("uz-latin", "UZ", "Узбекская (латиница)", "uz", "latin"),
    ("az", "AZ", "Азербайджанская", "az", ""),
    ("am", "AM", "Армянская", "am", ""),
    ("ge", "GE", "Грузинская", "ge", ""),
    ("mn", "MN", "Монгольская", "mn", ""),
    ("bg", "BG", "Болгарская", "bg", ""),
    ("bg-phonetic", "BG", "Болгарская, фонетическая", "bg", "phonetic"),
    ("rs", "SR", "Сербская (кириллица)", "rs", ""),
    ("rs-latin", "SR", "Сербская (латиница)", "rs", "latin"),
    ("mk", "MK", "Македонская", "mk", ""),
    ("ro", "RO", "Румынская", "ro", ""),
    ("pl", "PL", "Польская", "pl", ""),
    ("cz", "CZ", "Чешская", "cz", ""),
    ("cz-qwerty", "CZ", "Чешская QWERTY", "cz", "qwerty"),
    ("sk", "SK", "Словацкая", "sk", ""),
    ("hu", "HU", "Венгерская", "hu", ""),
    ("hr", "HR", "Хорватская", "hr", ""),
    ("si", "SI", "Словенская", "si", ""),
    ("ee", "EE", "Эстонская", "ee", ""),
    ("lv", "LV", "Латышская", "lv", ""),
    ("lt", "LT", "Литовская", "lt", ""),
    ("de", "DE", "Немецкая", "de", ""),
    ("ch", "CH", "Швейцарская (немецкая)", "ch", ""),
    ("ch-fr", "CH", "Швейцарская (французская)", "ch", "fr"),
    ("fr", "FR", "Французская AZERTY", "fr", ""),
    ("fr-bepo", "FR", "Французская BÉPO", "fr", "bepo"),
    ("be", "BE", "Бельгийская", "be", ""),
    ("ca", "CA", "Канадская (французская)", "ca", ""),
    ("nl", "NL", "Нидерландская", "nl", ""),
    ("es", "ES", "Испанская", "es", ""),
    ("latam", "LA", "Испанская (Латинская Америка)", "latam", ""),
    ("pt", "PT", "Португальская", "pt", ""),
    ("br", "BR", "Португальская (Бразилия)", "br", ""),
    ("it", "IT", "Итальянская", "it", ""),
    ("se", "SE", "Шведская", "se", ""),
    ("no", "NO", "Норвежская", "no", ""),
    ("dk", "DK", "Датская", "dk", ""),
    ("fi", "FI", "Финская", "fi", ""),
    ("is", "IS", "Исландская", "is", ""),
    ("tr", "TR", "Турецкая Q", "tr", ""),
    ("tr-f", "TR", "Турецкая F", "tr", "f"),
    ("gr", "GR", "Греческая", "gr", ""),
    ("vn", "VN", "Вьетнамская", "vn", ""),
    ("eo", "EO", "Эсперанто", "epo", ""),
]
# Скан-коды набора 1 совпадают с номерами evdev; у xkb они сдвинуты на 8.
KEYS = [*range(0x02, 0x0E), *range(0x10, 0x1C), *range(0x1E, 0x29), 0x29, 0x2B, *range(0x2C, 0x36), 0x56]
KP_DECIMAL = 0x53
ALTGR_MIN = 4
DEAD_BASE = 0xF700
# мёртвая клавиша: знак при сложении, что даёт сама с пробелом, что даёт дважды
DEAD = {
    "grave": (0x300, "`", "`"), "acute": (0x301, "'", "´"), "circumflex": (0x302, "^", "^"), "tilde": (0x303, "~", "~"),
    "macron": (0x304, "¯", "¯"), "breve": (0x306, "˘", "˘"), "abovedot": (0x307, "˙", "˙"), "diaeresis": (0x308, '"', "¨"),
    "hook": (0x309, "ˀ", "ˀ"), "abovering": (0x30A, "°", "°"), "doubleacute": (0x30B, "˝", "˝"), "caron": (0x30C, "ˇ", "ˇ"),
    "horn": (0x31B, "ʼ", "ʼ"), "belowdot": (0x323, ".", "."), "belowcomma": (0x326, ",", ","), "cedilla": (0x327, "¸", "¸"),
    "ogonek": (0x328, "˛", "˛"), "stroke": (0x338, "/", "/"),
}
STROKE = dict(zip("dDlLoOhHtTbBgGiI", "đĐłŁøØħĦŧŦƀɃǥǤɨƗ"))
NAMES = list(DEAD)

class Rmlvo(C.Structure):
    _fields_ = [(n, C.c_char_p) for n in ("rules", "model", "layout", "variant", "options")]

x = C.CDLL("libxkbcommon.so.0")
P, U32 = C.c_void_p, C.c_uint32
def fn(name, res, *args):
    f = getattr(x, name); f.restype = res; f.argtypes = args; return f
new_ctx = fn("xkb_context_new", P, C.c_int)
new_map = fn("xkb_keymap_new_from_names", P, P, C.POINTER(Rmlvo), C.c_int)
new_state = fn("xkb_state_new", P, P)
mod_index = fn("xkb_keymap_mod_get_index", U32, P, C.c_char_p)
update = fn("xkb_state_update_mask", C.c_int, P, U32, U32, U32, U32, U32, U32)
get_sym = fn("xkb_state_key_get_one_sym", U32, P, U32)
sym_name = fn("xkb_keysym_get_name", C.c_int, U32, C.c_char_p, C.c_size_t)
sym_utf = fn("xkb_keysym_to_utf32", U32, U32)

def symbol(state, code):
    s = get_sym(state, code + 8)
    b = C.create_string_buffer(64); sym_name(s, b, 64); n = b.value.decode()
    if n.startswith("dead_"):
        return DEAD_BASE + NAMES.index(n[5:]) if n[5:] in DEAD else 0
    cp = sym_utf(s)
    return cp if 0x20 <= cp < 0xE000 and cp != 0x7F else 0

def table(ctx, layout, variant):
    km = new_map(ctx, C.byref(Rmlvo(b"evdev", b"pc105", layout.encode(), variant.encode(), b"")), 0)
    if not km: sys.exit(f"нет раскладки {layout}/{variant}")
    st = new_state(km)
    bit = {n: 1 << mod_index(km, n.encode()) for n in ("Shift", "Mod5", "Mod2")}
    out = []
    for code in KEYS:
        lv = []
        for m in (0, bit["Shift"], bit["Mod5"], bit["Shift"] | bit["Mod5"]):
            update(st, m, 0, 0, 0, 0, 0); lv.append(symbol(st, code))
        if lv[2] == lv[0] and lv[3] == lv[1]: lv[2] = lv[3] = 0
        out.append(lv)
    update(st, 0, 0, bit["Mod2"], 0, 0, 0)
    return out, symbol(st, KP_DECIMAL) or ord(".")

def upper(cp, turkic):
    if turkic and cp == ord("i"): return 0x130
    if turkic and cp == 0x131: return ord("I")
    u = chr(cp).upper()
    return ord(u) if len(u) == 1 else cp

def main():
    ctx = new_ctx(0)
    print("// Создано tools/genlayouts.py из базы xkeyboard-config, руками не править.")
    print("// Лицензия данных: kernel/third_party/xkeyboard-config/COPYING.")
    print("constexpr u8 CODES[KEYS] = {" + ",".join("0x%02X" % k for k in KEYS) + "};")
    chars, rows = set(range(0x20, 0x7F)), []
    print("constexpr Layout ALL[] = {")
    for id_, code, name, lay, var in LIST:
        t, dec = table(ctx, lay, var)
        turkic = lay in ("tr", "az")
        caps = 0
        for i, (a, b, _, _) in enumerate(t):
            if a and a < DEAD_BASE and b != a and upper(a, turkic) == b: caps |= 1 << i
        # Пара знаков вроде рубля на правом Alt не повод отнимать у человека вторую клавишу Alt.
        alt = sum(1 for l in t if l[2]) >= ALTGR_MIN
        latin = sum(1 for l in t if ord("a") <= l[0] <= ord("z")) >= 20
        for l in t: chars.update(c for c in l if c and c < DEAD_BASE)
        body = ",".join("{" + ",".join("%d" % c if c < 256 else "0x%X" % c for c in l) + "}" for l in t)
        print('{"%s","%s","%s",%s,%s,%d,0x%XULL,{%s}},' % (id_, code, name, str(latin).lower(), str(alt).lower(), dec, caps, body))
    print("};")
    comp = []
    for d, (comb, _, _) in enumerate(DEAD.values()):
        for c in sorted(chars):
            r = STROKE.get(chr(c), "") if comb == 0x338 and chr(c).isalpha() else U.normalize("NFC", chr(c) + chr(comb)) if chr(c).isalpha() else ""
            if len(r) == 1 and ord(r) < 0xE000 and r != chr(c): comp.append((d, c, ord(r)))
    print("constexpr Pair COMPOSE[] = {" + ",".join("{%d,0x%X,0x%X}" % p for p in comp) + "};")
    print("constexpr u16 SPACING[][2] = {" + ",".join("{0x%X,0x%X}" % (ord(a), ord(b)) for _, a, b in DEAD.values()) + "};")
    every = chars | {p[2] for p in comp}
    case = sorted((c, upper(c, False)) for c in every if c > 0x7E and upper(c, False) != c and upper(c, False) in every)
    print("constexpr u16 CASES[][2] = {" + ",".join("{0x%X,0x%X}" % p for p in case) + "};")
    print(f"раскладок {len(LIST)}, сложений {len(comp)}, пар регистра {len(case)}", file=sys.stderr)

main()
