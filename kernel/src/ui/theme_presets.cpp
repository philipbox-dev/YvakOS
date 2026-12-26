// ЫвакОС - встроенные темы. Тот же формат, что и у файлов .ytheme: хотел, чтобы
// свои темы у людей ничем не отличались от родных.
#include "theme.hpp"

namespace yvak::ui {
namespace {
struct Preset { const char* id; const char* text; };

const Preset PRESETS[] = {
    { "neobrut",
      "name=Необрутализм\n"
      "author=Ывак Inc.\n" },

    { "kislota",
      "name=Кислота\n"
      "author=Ывак Inc.\n"
      "dark=0\n"
      "accent=#FF4F8B\n"
      "border=3\nshadow=8\nshadowButton=4\n"
      "radius=0\nradiusSmall=0\nradiusLarge=0\n"
      "titleHeight=46\n"
      "window=#FFF6CF\nsidebar=#FFE066\ncard=#FFFFFF\nhover=#B8F3FF\npressed=#8FE5F5\nselected=#FFC8DD\n"
      "titlebar=#FFE066\ntitleActive=#7CF5C8\ntaskbar=#7CF5C8\nmenu=#FFFFFF\n"
      "text=#000000\ntextDim=#2A2A2A\ntextFaint=#5A5A5A\n"
      "ink=#000000\ninkSoft=#000000\nhardShadow=#000000\nonAccent=#000000\n" },

    { "plazma",
      "name=Плазма\n"
      "author=Ывак Inc.\n"
      "dark=1\n"
      "accent=#2A8FC9\n"
      "border=1\nshadow=0\nshadowButton=0\n"
      "radius=8\nradiusSmall=5\nradiusLarge=10\n"
      "titleHeight=36\n"
      "caption=plain\ntitleCenter=1\n"
      "icons=breeze\n"
      "window=#202326\nsidebar=#1A1C1F\ncard=#2B2F34\nhover=#363B41\npressed=#1E4A62\nselected=#24556F\n"
      "divider=#EEEEEE22\ntitlebar=#202326\ntitleActive=#272A2E\ntaskbar=#202326\nmenu=#202326\ntooltip=#EFF0F1\n"
      "text=#EFF0F1\ntextDim=#BDC3C7\ntextFaint=#7F8C8D\n"
      "ink=#EEEEEE2C\ninkSoft=#EEEEEE18\nhardShadow=#00000000\nonAccent=#FFFFFF\n" },

    { "gnom",
      "name=Гном\n"
      "author=Ывак Inc.\n"
      "dark=1\n"
      "accent=#3584E4\n"
      "border=0\nshadow=0\nshadowButton=0\n"
      "radius=12\nradiusSmall=8\nradiusLarge=14\n"
      "titleHeight=46\n"
      "caption=round\ntitleCenter=1\n"
      "window=#242424\nsidebar=#303030\ncard=#383838\nhover=#3F3F3F\npressed=#2B2B2B\nselected=#2C4A6B\n"
      "divider=#FFFFFF1A\ntitlebar=#303030\ntitleActive=#303030\ntaskbar=#1E1E1E\nmenu=#383838\ntooltip=#EEEEEE\n"
      "text=#FFFFFF\ntextDim=#C0BFBC\ntextFaint=#9A9996\n"
      "ink=#FFFFFF20\ninkSoft=#FFFFFF10\nhardShadow=#00000000\nonAccent=#FFFFFF\n" },

    { "aurora",
      "name=Aurora\nauthor=philipbox, Ывак Inc.\nwallpaper=Aurora\n"
      "skin=aero\ndark=0\naccent=#0F6FA8\nborder=1\nshadow=0\nshadowButton=0\nshadowSoft=26\nframe=8\n"
      "radius=8\nradiusSmall=4\nradiusLarge=8\ntitleHeight=32\ncaption=plain\n"
      "material=glass\nopacity=255\nblur=10\nicons=breeze\n"
      "window=#F4F9FC\nsidebar=#E3EFF7\ncard=#FFFFFF\nhover=#DDF1FB\npressed=#A9DBF3\nselected=#C2E7F8\n"
      "divider=#3176A13C\ntitlebar=#CFE2EE58\ntitleActive=#8FD0F04A\ntaskbar=#04101C96\nbarText=#F4FCFF\nmenu=#F7FBFD\n"
      "text=#0E2233\ntextDim=#3E596C\ntextFaint=#6A8190\nink=#2C5F7E60\ninkSoft=#2C5F7E38\nhardShadow=#00000000\nonAccent=#FFFFFF\n"
      "scroll=#5E7C8E\ninfo=#0F6FA8\nsuccess=#23884A\n"
      "panelStyle=bar\npanelSize=46\npanelOpacity=100\npanelFloat=0\npanelLength=100\npanelCenter=0\nstartIcon=logo\n"
      "widgetStyle=glass\nlockLayout=big\nlockBackground=wallpaper\ncloseEffect=none\ncursorTrail=none\n" },

    { "zen",
      "name=Zen\nauthor=philipbox, Ывак Inc.\nwallpaper=Zen\n"
      "skin=zen\ndark=0\naccent=#3C7563\nborder=1\nshadow=0\nshadowButton=0\nshadowSoft=36\nframe=0\n"
      "radius=16\nradiusSmall=12\nradiusLarge=16\ntitleHeight=44\ncaption=round\ntitleCenter=1\n"
      "material=glass\nopacity=200\nblur=18\nicons=round\n"
      "window=#FAF9F1\nsidebar=#F0F1E6\ncard=#FFFEF8\nhover=#E9EFE2\npressed=#D3E0CE\nselected=#DCE9DA\n"
      "divider=#40665724\ntitlebar=#F4F4EA66\ntitleActive=#FBFAF29C\ntaskbar=#F6F6EC78\nmenu=#FBFAF2C8\n"
      "text=#24382F\ntextDim=#566B60\ntextFaint=#7F9087\nink=#355D5038\ninkSoft=#42655420\nhardShadow=#00000000\nonAccent=#FFFDF4\n"
      "scroll=#7C9488\ndanger=#B0564A\nwarning=#B98A3C\nsuccess=#4B8A62\ninfo=#4A7D93\n"
      "panelStyle=pill\npanelFloat=1\npanelCenter=1\npanelGap=12\npanelSize=58\npanelLength=76\npanelRadius=28\nstartIcon=logo\n"
      "widgetStyle=leaf\nlockLayout=minimal\nlockBackground=wallpaper\ncloseEffect=none\ncursorTrail=none\n" },

    { "steklo",
      "name=Стекло\n"
      "author=Ывак Inc.\n"
      "dark=1\n"
      "accent=#7CC6FF\n"
      "border=1\nshadow=0\nshadowButton=0\n"
      "radius=14\nradiusSmall=9\nradiusLarge=16\n"
      "titleHeight=42\n"
      "caption=dots\ncaptionLeft=1\ntitleCenter=1\n"
      "material=glass\nopacity=120\nblur=24\n"
      "window=#10182A\nsidebar=#0B1220A0\ncard=#FFFFFF18\nhover=#FFFFFF24\npressed=#FFFFFF10\nselected=#7CC6FF38\n"
      "divider=#FFFFFF20\ntitlebar=#FFFFFF10\ntitleActive=#FFFFFF1C\ntaskbar=#10182A\nmenu=#10182AE0\ntooltip=#F2F6FF\n"
      "text=#F5F8FF\ntextDim=#C5D0E2\ntextFaint=#8E9BB3\n"
      "ink=#FFFFFF40\ninkSoft=#FFFFFF20\nhardShadow=#00000000\nonAccent=#0B1220\n" },

    { "derevo",
      "name=Дерево\n"
      "author=Ывак Inc.\n"
      "dark=1\n"
      "accent=#E0A040\n"
      "border=2\nshadow=5\nshadowButton=2\n"
      "radius=8\nradiusSmall=5\nradiusLarge=10\n"
      "titleHeight=44\n"
      "material=wood\nopacity=70\n"
      "window=#2A180C\nsidebar=#1E100860\ncard=#F3E2C466\nhover=#F3E2C43A\npressed=#F3E2C420\nselected=#E0A04060\n"
      "divider=#F3E2C440\ntitlebar=#1E100890\ntitleActive=#1E100860\ntaskbar=#1E1008\nmenu=#3A2414F0\ntooltip=#F3E2C4\n"
      "text=#FBEFD9\ntextDim=#E4CFA9\ntextFaint=#B79B73\n"
      "ink=#140A04\ninkSoft=#3A2414\nhardShadow=#0E0703\nonAccent=#1E1008\n" },

    { "bumaga",
      "name=Бумага\n"
      "author=Ывак Inc.\n"
      "dark=0\n"
      "accent=#B5482F\n"
      "border=1\nshadow=4\nshadowButton=0\n"
      "radius=3\nradiusSmall=2\nradiusLarge=4\n"
      "caption=plain\ntitleCenter=1\n"
      "material=paper\nopacity=90\n"
      "window=#FBF6E9\nsidebar=#F2E9D5A0\ncard=#FFFDF6C0\nhover=#E9DCC0A0\npressed=#DDCDAA\nselected=#EBC9B4\n"
      "divider=#3A322630\ntitlebar=#F2E9D580\ntitleActive=#E9DCC090\ntaskbar=#F2E9D5\nmenu=#FFFDF6\ntooltip=#3A3226\n"
      "text=#2F281E\ntextDim=#5D5344\ntextFaint=#8C8170\n"
      "ink=#3A3226\ninkSoft=#3A322660\nhardShadow=#3A322650\nonAccent=#FFFDF6\n" },

    { "sovet",
      "name=Советская\n"
      "author=Ывак Inc.\n"
      "dark=0\n"
      "accent=#C1121F\n"
      "border=2\nshadow=5\nshadowButton=3\n"
      "radius=2\nradiusSmall=2\nradiusLarge=3\n"
      "window=#F4E9CD\nsidebar=#E9D8A6\ncard=#FBF4E0\nhover=#EBD9A8\npressed=#DFC98C\nselected=#F2C9B8\n"
      "titlebar=#E9D8A6\ntitleActive=#E9C46A\ntaskbar=#E9D8A6\nmenu=#FBF4E0\ntooltip=#22160C\n"
      "text=#22160C\ntextDim=#5C4A32\ntextFaint=#8B7A60\n"
      "ink=#22160C\ninkSoft=#6B5A42\nhardShadow=#22160C\nonAccent=#FFF4D6\n" },

    { "terminal",
      "name=Терминал\n"
      "author=Ывак Inc.\n"
      "dark=1\n"
      "accent=#33FF77\n"
      "border=1\nshadow=0\nshadowButton=0\n"
      "radius=0\nradiusSmall=0\nradiusLarge=0\n"
      "titleHeight=32\n"
      "caption=plain\n"
      "window=#050A06\nsidebar=#07120A\ncard=#0A1A0E\nhover=#10301A\npressed=#0A2412\nselected=#124A24\n"
      "divider=#33FF7740\ntitlebar=#07120A\ntitleActive=#0D2413\ntaskbar=#050A06\nmenu=#07120A\ntooltip=#33FF77\n"
      "text=#7CFFA6\ntextDim=#4FD07C\ntextFaint=#2E8F50\n"
      "ink=#33FF77\ninkSoft=#1E7A3E\nhardShadow=#00000000\nonAccent=#04140A\n" },

    { "karbon",
      "name=Карбон\n"
      "author=Ывак Inc.\n"
      "dark=1\n"
      "accent=#FF6A2B\n"
      "border=1\nshadow=4\nshadowButton=0\n"
      "radius=4\nradiusSmall=3\nradiusLarge=6\n"
      "titleHeight=38\n"
      "material=carbon\nopacity=170\n"
      "window=#121316\nsidebar=#0C0D0F80\ncard=#FFFFFF10\nhover=#FFFFFF18\npressed=#FFFFFF0C\nselected=#FF6A2B40\n"
      "divider=#FFFFFF20\ntitlebar=#0C0D0F90\ntitleActive=#0C0D0F60\ntaskbar=#0C0D0F\nmenu=#17181CF0\ntooltip=#F0F0F0\n"
      "text=#F0F0F0\ntextDim=#B8B9BE\ntextFaint=#7C7D84\n"
      "ink=#FFFFFF30\ninkSoft=#FFFFFF16\nhardShadow=#00000090\nonAccent=#0C0D0F\n" },

    { "myagkiy",
      "name=Мягкая\n"
      "author=Ывак Inc.\n"
      "border=1\nshadow=8\nshadowButton=0\n"
      "radius=12\nradiusSmall=8\nradiusLarge=16\n"
      "hardShadow=#00000050\n" },

    { "ploskiy",
      "name=Плоская\n"
      "author=Ывак Inc.\n"
      "border=1\nshadow=0\nshadowButton=0\n"
      "radius=6\nradiusSmall=4\nradiusLarge=8\n"
      "hardShadow=#00000000\n" },

    // Для Телеграма по вечерам: мягкий синий, углы круглые, чёрных рамок нет.
    { "polnoch",
      "name=Полночь\n"
      "author=Ывак Inc.\n"
      "dark=1\n"
      "accent=#5EB5F7\n"
      "border=0\nshadow=0\nshadowButton=0\n"
      "radius=12\nradiusSmall=8\nradiusLarge=16\n"
      "window=#0E1621\nsidebar=#17212B\ncard=#182533\nhover=#202B36\npressed=#2B5278\nselected=#2B5278\n"
      "titlebar=#17212B\ntitleActive=#17212B\ntaskbar=#17212B\nmenu=#17212B\n"
      "text=#F5F5F5\ntextDim=#8FA3B5\ntextFaint=#5F7486\n"
      "ink=#0E1621\ninkSoft=#202B36\nhardShadow=#000000\nonAccent=#0E1621\n" },
    // Темы ко всему сразу: цвета, рамка виджетов, вид панели, след курсора, эффект
    // закрытия и экран входа. Поведение потом можно поменять в Настройках.
    { "barokko",
      "name=Барокко\n"
      "author=Ывак Inc.\n"
      "description=Бордо и золото, двойные рамки с завитками, окна сгорают как письмо\n"
      "dark=1\n"
      "accent=#D4AF37\n"
      "border=2\nshadow=6\nshadowButton=2\n"
      "radius=3\nradiusSmall=2\nradiusLarge=4\n"
      "titleHeight=44\n"
      "titleCenter=1\n"
      "window=#3B0D16\nsidebar=#2A0910\ncard=#4A1520\nhover=#5C1D2A\npressed=#2A0910\nselected=#6E2A1E\n"
      "divider=#D4AF3750\ntitlebar=#2A0910\ntitleActive=#4A1520\ntaskbar=#2A0910\nmenu=#3B0D16\ntooltip=#F4E3B0\n"
      "text=#F8EBC8\ntextDim=#E0C98F\ntextFaint=#A98E5A\n"
      "ink=#D4AF37\ninkSoft=#8C6B1F\nhardShadow=#12030690\nonAccent=#2A0910\n"
      "icons=mono\nwidgetStyle=baroque\npanelStyle=pill\ncursorTrail=sparks\ncloseEffect=paper\n"
      "lockLayout=big\nlockDim=40\n" },

    { "les",
      "name=Лес\n"
      "author=Ывак Inc.\n"
      "description=Мох, кора и листья: виджеты как листья, окна стекают росой\n"
      "dark=1\n"
      "accent=#8BC34A\n"
      "border=1\nshadow=4\nshadowButton=0\n"
      "radius=12\nradiusSmall=8\nradiusLarge=16\n"
      "titleHeight=42\n"
      "material=wood\nopacity=150\n"
      "window=#1B2A1C\nsidebar=#142016A0\ncard=#2A3F2A\nhover=#35503460\npressed=#1B2A1C\nselected=#4E7A3A80\n"
      "divider=#C8E6A030\ntitlebar=#142016A0\ntitleActive=#1F3320A0\ntaskbar=#142016\nmenu=#1F3320F0\ntooltip=#E8F5D0\n"
      "text=#EAF5DC\ntextDim=#C2D9A8\ntextFaint=#86A070\n"
      "ink=#0D160E\ninkSoft=#35503A\nhardShadow=#0A120B90\nonAccent=#142016\n"
      "icons=round\nwidgetStyle=leaf\npanelStyle=pill\ncursorTrail=dots\ncloseEffect=water\n"
      "lockLayout=minimal\nlockDim=20\n" },

    { "vyrviglaz",
      "name=Вырвиглаз\n"
      "author=Ывак Inc.\n"
      "description=Необрутализм на полную: кислотные цвета, толстые рамки, окна взрываются\n"
      "dark=0\n"
      "accent=#FF2E88\n"
      "border=4\nshadow=8\nshadowButton=5\n"
      "radius=0\nradiusSmall=0\nradiusLarge=0\n"
      "titleHeight=48\n"
      "window=#F7FF3C\nsidebar=#00F0FF\ncard=#FFFFFF\nhover=#B6FF00\npressed=#FF8A00\nselected=#FF2E88\n"
      "titlebar=#00F0FF\ntitleActive=#B6FF00\ntaskbar=#FF8A00\nmenu=#FFFFFF\ntooltip=#000000\n"
      "text=#000000\ntextDim=#1A1A1A\ntextFaint=#444444\n"
      "ink=#000000\ninkSoft=#000000\nhardShadow=#000000\nonAccent=#000000\n"
      "widgetStyle=brutal\npanelStyle=bar\ncursorTrail=rainbow\ncloseEffect=boom\n"
      "lockLayout=side\n" },

    { "zhidkoe",
      "name=Жидкое стекло\n"
      "author=Ывак Inc.\n"
      "description=Прозрачная панель-пилюля с каплей под значком, окна бьются как стекло\n"
      "dark=1\n"
      "accent=#8FD3FF\n"
      "border=1\nshadow=0\nshadowButton=0\n"
      "radius=16\nradiusSmall=10\nradiusLarge=16\n"
      "titleHeight=42\n"
      "caption=dots\ncaptionLeft=1\ntitleCenter=1\n"
      "material=glass\nopacity=110\nblur=30\n"
      "window=#0E1626\nsidebar=#0A1120A0\ncard=#FFFFFF16\nhover=#FFFFFF22\npressed=#FFFFFF10\nselected=#8FD3FF38\n"
      "divider=#FFFFFF20\ntitlebar=#FFFFFF0E\ntitleActive=#FFFFFF1A\ntaskbar=#0E1626\nmenu=#0E1626E0\ntooltip=#F2F8FF\n"
      "text=#F5F9FF\ntextDim=#C8D4E8\ntextFaint=#8C9AB5\n"
      "ink=#FFFFFF40\ninkSoft=#FFFFFF20\nhardShadow=#00000000\nonAccent=#0A1120\n"
      "icons=round\nwidgetStyle=glass\npanelStyle=liquid\ncursorTrail=comet\ncloseEffect=glass\n"
      "lockLayout=minimal\nlockBackground=wallpaper\nlockBlur=1\nlockDim=20\n" },
    // Темы сборок (profile.cpp): ставятся при первом запуске своего профиля, а в
    // полной системе просто лежат в галерее вместе с остальными.
    { "yvak95",
      "name=Ывак-95\n"
      "author=Ывак Inc.\n"
      "description=ЭВМ коллективного пользования: серый металл, кумачовый заголовок, ГОСТ\n"
      "dark=0\n"
      "accent=#7A1212\n"
      "bevel=1\n"
      "border=2\nshadow=0\nshadowButton=0\n"
      "radius=0\nradiusSmall=0\nradiusLarge=0\n"
      "titleHeight=30\n"
      "caption=box\n"
      "material=none\n"
      "window=#C4C0B4\nsidebar=#B8B4A6\ncard=#FFFFFF\nhover=#D6D2C4\npressed=#A8A496\nselected=#7A1212\n"
      "divider=#8A8676\ntitlebar=#7E7A6E\ntitleActive=#7A1212\ntaskbar=#C4C0B4\nmenu=#C4C0B4\ntooltip=#FFFFE1\n"
      "text=#000000\ntextDim=#2E2A20\ntextFaint=#6E6A5E\n"
      "ink=#1A1810\ninkSoft=#7E7A6E\nhardShadow=#00000000\nonAccent=#FFFFFF\n"
      "titleText=#FFFFFF\nbarText=#000000\n"
      "wallpaper=Машзал\n"
      "startLabel=Поехали!\nstartIcon=cpu\n"
      "panel=bottom\npanelSize=44\npanelFloat=0\npanelGap=0\npanelRadius=0\npanelOpacity=100\npanelStyle=bar\npanelAlign=start\n"
      "menuFavorites=list\n"
      "closeEffect=none\ncursorTrail=none\nwidgetStyle=brutal\n"
      "lockLayout=cards\nlockBackground=wallpaper\nlockBlur=0\nlockDim=0\n" },

    { "legkaya",
      "name=Лёгкая\n"
      "author=Ывак Inc.\n"
      "description=Плоско, без стекла и теней: на слабой машине всё летает\n"
      "dark=0\n"
      "accent=#2E6DB4\n"
      "border=1\nshadow=0\nshadowButton=0\n"
      "radius=3\nradiusSmall=2\nradiusLarge=4\n"
      "titleHeight=32\n"
      "caption=plain\n"
      "material=none\n"
      "window=#F2F2F0\nsidebar=#E6E6E2\ncard=#FFFFFF\nhover=#E2E8F0\npressed=#D2DCE8\nselected=#CFE0F5\n"
      "divider=#D0D0CC\ntitlebar=#E6E6E2\ntitleActive=#DADAD6\ntaskbar=#3A3F47\nmenu=#FFFFFF\ntooltip=#2A2E35\n"
      "text=#1E2228\ntextDim=#4A5058\ntextFaint=#80868E\n"
      "ink=#B8BCC2\ninkSoft=#D0D3D8\nhardShadow=#00000000\nonAccent=#FFFFFF\n"
      "barText=#F2F2F0\n"
      "wallpaper=Берёзы\n"
      "startLabel=Приложения\nstartIcon=layout-grid\n"
      "panel=top\npanelSize=36\npanelFloat=0\npanelGap=0\npanelRadius=0\npanelOpacity=100\npanelStyle=bar\npanelAlign=start\n"
      "menuFavorites=list\n"
      "closeEffect=none\ncursorTrail=none\nwidgetStyle=outline\n"
      "lockLayout=minimal\nlockBackground=wallpaper\nlockBlur=0\nlockDim=10\n" },

    { "doska",
      "name=Московская школа\n"
      "author=Ывак Inc.\n"
      "description=Для урока на панели: ночное жидкое стекло, крупно и видно с последней парты\n"
      "dark=1\n"
      "accent=#5CC8FF\n"
      "border=1\nshadow=0\nshadowButton=0\n"
      "radius=18\nradiusSmall=12\nradiusLarge=22\n"
      "titleHeight=52\n"
      "caption=round\ntitleCenter=1\n"
      "fontSize=16\n"
      "material=glass\nopacity=150\nblur=18\n"
      "window=#101A36\nsidebar=#0C1430C0\ncard=#FFFFFF18\nhover=#FFFFFF26\npressed=#FFFFFF12\nselected=#5CC8FF40\n"
      "divider=#FFFFFF22\ntitlebar=#FFFFFF10\ntitleActive=#FFFFFF1C\ntaskbar=#0C1430\nmenu=#101A36E6\ntooltip=#F2F8FF\n"
      "text=#F5F9FF\ntextDim=#CAD6EC\ntextFaint=#8E9CB8\n"
      "ink=#FFFFFF40\ninkSoft=#FFFFFF20\nhardShadow=#00000000\nonAccent=#081028\n"
      "wallpaper=Москва\n"
      "icons=round\nwidgetStyle=glass\npanelStyle=liquid\n"
      "startLabel=Урок\n"
      "closeEffect=none\ncursorTrail=none\n"
      "lockLayout=minimal\nlockBackground=wallpaper\nlockBlur=0\nlockDim=10\n" },

    { "kruzhok",
      "name=Кружок\n"
      "author=Ывак Inc.\n"
      "description=Кружок информатики: тёмный редактор, жёлтый акцент как у Python\n"
      "dark=1\n"
      "accent=#FFD43B\n"
      "border=1\nshadow=0\nshadowButton=0\n"
      "radius=8\nradiusSmall=6\nradiusLarge=10\n"
      "titleHeight=38\n"
      "caption=plain\n"
      "window=#1B2230\nsidebar=#151B27\ncard=#232C3D\nhover=#2C3850\npressed=#1E2738\nselected=#30456E\n"
      "divider=#FFFFFF18\ntitlebar=#151B27\ntitleActive=#1B2230\ntaskbar=#121722\nmenu=#1B2230\ntooltip=#FFD43B\n"
      "text=#E8ECF4\ntextDim=#B4BDD0\ntextFaint=#7A86A0\n"
      "ink=#3776AB\ninkSoft=#2A4A70\nhardShadow=#00000000\nonAccent=#121722\n"
      "wallpaper=Кружок\n"
      "startLabel=Кружок\nstartIcon=terminal\n"
      "closeEffect=none\ncursorTrail=none\n" },

    { "radio",
      "name=Радиоточка\n"
      "author=Ывак Inc.\n"
      "description=Тёплый ламповый эфир, крупные буквы для дивана\n"
      "dark=1\n"
      "accent=#F2B229\n"
      "border=0\nshadow=0\nshadowButton=0\n"
      "radius=16\nradiusSmall=12\nradiusLarge=20\n"
      "titleHeight=48\n"
      "caption=round\ntitleCenter=1\n"
      "fontSize=17\n"
      "window=#1E1813\nsidebar=#18130F\ncard=#2A221B\nhover=#3A2F25\npressed=#241D17\nselected=#5A3F1A\n"
      "divider=#FFFFFF14\ntitlebar=#18130F\ntitleActive=#221B15\ntaskbar=#14100C\nmenu=#221B15\ntooltip=#F2E6C9\n"
      "text=#F5ECDA\ntextDim=#CDBFA6\ntextFaint=#8E8070\n"
      "ink=#F2B22940\ninkSoft=#F2B22920\nhardShadow=#00000000\nonAccent=#14100C\n"
      "wallpaper=Радиола\n"
      "closeEffect=none\ncursorTrail=none\n" },

    { "tablo",
      "name=Табло\n"
      "author=Ывак Inc.\n"
      "description=Чёрный пластик и жёлтые буквы, как на вокзале\n"
      "dark=1\n"
      "accent=#FFC81E\n"
      "border=1\nshadow=0\nshadowButton=0\n"
      "radius=4\nradiusSmall=3\nradiusLarge=6\n"
      "titleHeight=38\n"
      "caption=plain\n"
      "window=#1D2024\nsidebar=#17191C\ncard=#26292E\nhover=#32363C\npressed=#202327\nselected=#4A4016\n"
      "divider=#FFFFFF18\ntitlebar=#17191C\ntitleActive=#24282D\ntaskbar=#121416\nmenu=#1D2024\ntooltip=#FFC81E\n"
      "text=#F4F1E6\ntextDim=#B5BAC1\ntextFaint=#7E858E\n"
      "ink=#454A52\ninkSoft=#33373D\nhardShadow=#00000000\nonAccent=#17191C\n"
      "wallpaper=Ночь\n"
      "closeEffect=none\ncursorTrail=none\n" },

    { "razum",
      "name=Разум\n"
      "author=Ывак Inc.\n"
      "description=Тёмная, спокойная, вся сила в строке запроса\n"
      "dark=1\n"
      "accent=#7CC6FF\n"
      "border=1\nshadow=0\nshadowButton=0\n"
      "radius=12\nradiusSmall=8\nradiusLarge=14\n"
      "titleHeight=40\n"
      "caption=dots\ncaptionLeft=1\ntitleCenter=1\n"
      "window=#0F1422\nsidebar=#0B0F1A\ncard=#161D30\nhover=#1E2740\npressed=#121829\nselected=#1F3A5C\n"
      "divider=#FFFFFF16\ntitlebar=#0B0F1A\ntitleActive=#121829\ntaskbar=#0B0F1A\nmenu=#121829\ntooltip=#E6F2FF\n"
      "text=#E6ECF8\ntextDim=#AEB9D0\ntextFaint=#6E7A96\n"
      "ink=#7CC6FF40\ninkSoft=#7CC6FF20\nhardShadow=#00000000\nonAccent=#0B0F1A\n"
      "wallpaper=Кольцо\n"
      "startLabel=Спросить\nstartIcon=brain\n"
      "panel=bottom\npanelFloat=1\npanelStyle=pill\npanelAlign=center\n"
      "closeEffect=none\ncursorTrail=none\nwidgetStyle=glass\n" },

#include "theme_presets_ext.inc"
};
constexpr int COUNT = sizeof(PRESETS) / sizeof(PRESETS[0]);
}

int themePresetCount() { return COUNT; }
const char* themePresetId(int i) { return PRESETS[iclamp(i, 0, COUNT - 1)].id; }
const char* themePresetText(int i) { return PRESETS[iclamp(i, 0, COUNT - 1)].text; }
}
