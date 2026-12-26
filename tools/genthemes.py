#!/usr/bin/env python3
# ЫвакОС - набор тем из палитр: современные редакторные и старые системы.
# Пишет kernel/src/ui/theme_presets_ext.inc, его включает theme_presets.cpp.
# Палитры взяты из официальных описаний схем; оттенки, которых в схеме нет
# (наведение, нажатие), смешиваются из соседних.
import sys

def hx(c): return int(c[1:7], 16)
def mix(a, b, t):
    a, b = hx(a), hx(b)
    r = [round(((a >> s) & 255) * (1 - t) + ((b >> s) & 255) * t) for s in (16, 8, 0)]
    return '#%02X%02X%02X' % tuple(r)

def lum(c):
    v = hx(c)
    ch = [((v >> s) & 255) / 255 for s in (16, 8, 0)]
    ch = [x / 12.92 if x <= 0.03928 else ((x + 0.055) / 1.055) ** 2.4 for x in ch]
    return 0.2126 * ch[0] + 0.7152 * ch[1] + 0.0722 * ch[2]
def contrast(a, b):
    x, y = sorted((lum(a), lum(b)), reverse=True)
    return (x + 0.05) / (y + 0.05)

# id, имя, тёмная, фон окна, боковая, карточка, текст, приглушённый, бледный, акцент
MODERN = [
    ('breezelight', 'Бриз светлая', 0, '#EFF0F1', '#E3E5E7', '#FFFFFF', '#232629', '#4D5257', '#7F8C8D', '#3DAEE9'),
    ('onedark', 'Один тёмный', 1, '#282C34', '#21252B', '#2C313A', '#ABB2BF', '#828997', '#5C6370', '#61AFEF'),
    ('onelight', 'Один светлый', 0, '#FAFAFA', '#EAEAEB', '#FFFFFF', '#383A42', '#696C77', '#A0A1A7', '#4078F2'),
    ('ayudark', 'Аю тёмная', 1, '#0B0E14', '#0D1017', '#131721', '#BFBDB6', '#8A9199', '#565B66', '#E6B450'),
    ('ayulight', 'Аю светлая', 0, '#FCFCFC', '#F3F4F5', '#FFFFFF', '#5C6166', '#8A9199', '#ADAEB1', '#FF9940'),
    ('ayumirage', 'Аю мираж', 1, '#1F2430', '#1C212B', '#242936', '#CCCAC2', '#707A8C', '#5C6773', '#FFCC66'),
    ('latte', 'Капучино латте', 0, '#EFF1F5', '#E6E9EF', '#FFFFFF', '#4C4F69', '#6C6F85', '#9CA0B0', '#8839EF'),
    ('frappe', 'Капучино фраппе', 1, '#303446', '#292C3C', '#414559', '#C6D0F5', '#A5ADCE', '#737994', '#CA9EE6'),
    ('macchiato', 'Капучино маккиато', 1, '#24273A', '#1E2030', '#363A4F', '#CAD3F5', '#A5ADCB', '#6E738D', '#C6A0F6'),
    ('mocha', 'Капучино мокко', 1, '#1E1E2E', '#181825', '#313244', '#CDD6F4', '#A6ADC8', '#6C7086', '#CBA6F7'),
    ('dracula', 'Дракула', 1, '#282A36', '#21222C', '#44475A', '#F8F8F2', '#BFBFB6', '#6272A4', '#BD93F9'),
    ('ghdark', 'Хаб тёмный', 1, '#0D1117', '#010409', '#161B22', '#E6EDF3', '#8D96A0', '#6E7681', '#2F81F7'),
    ('ghlight', 'Хаб светлый', 0, '#FFFFFF', '#F6F8FA', '#FFFFFF', '#1F2328', '#656D76', '#8C959F', '#0969DA'),
    ('gruvdark', 'Груб тёмный', 1, '#282828', '#1D2021', '#3C3836', '#EBDBB2', '#A89984', '#7C6F64', '#FE8019'),
    ('gruvlight', 'Груб светлый', 0, '#FBF1C7', '#EBDBB2', '#F9F5D7', '#3C3836', '#7C6F64', '#A89984', '#AF3A03'),
    ('monokai', 'Монокай', 1, '#272822', '#1E1F1C', '#3E3D32', '#F8F8F2', '#CFCFC2', '#75715E', '#F92672'),
    ('nord', 'Север', 1, '#2E3440', '#272C36', '#3B4252', '#ECEFF4', '#D8DEE9', '#4C566A', '#88C0D0'),
    ('soldark', 'Солярис тёмный', 1, '#002B36', '#00212B', '#073642', '#93A1A1', '#839496', '#586E75', '#268BD2'),
    ('sollight', 'Солярис светлый', 0, '#FDF6E3', '#EEE8D5', '#FFFBF0', '#586E75', '#657B83', '#93A1A1', '#268BD2'),
    ('tokyo', 'Токио ночь', 1, '#1A1B26', '#16161E', '#1F2335', '#C0CAF5', '#A9B1D6', '#565F89', '#7AA2F7'),
    ('tokyostorm', 'Токио гроза', 1, '#24283B', '#1F2335', '#292E42', '#C0CAF5', '#A9B1D6', '#565F89', '#7AA2F7'),
    ('tokyoday', 'Токио день', 0, '#E1E2E7', '#D0D5E3', '#F2F2F5', '#3760BF', '#6172B0', '#8990B3', '#2E7DE9'),
    ('codium', 'Кодиум', 1, '#1F1F1F', '#181818', '#2B2B2B', '#CCCCCC', '#9D9D9D', '#6E7681', '#0078D4'),
]

def modern(t):
    i, name, dark, win, side, card, text, dim, faint, acc = t
    hover = mix(card, text, 0.08)
    sel = mix(card, acc, 0.28)
    on = '#FFFFFF' if contrast('#FFFFFF', acc) >= contrast('#000000', acc) else '#000000'
    return i, [
        f'name={name}', 'author=Ывак Inc.', f'dark={dark}', f'accent={acc}',
        'border=1', 'shadow=0', 'shadowButton=0', 'radius=8', 'radiusSmall=6', 'radiusLarge=10',
        'titleHeight=38', 'caption=plain', 'titleCenter=1',
        f'window={win}', f'sidebar={side}', f'card={card}', f'hover={hover}', f'pressed={mix(card, text, 0.14)}',
        f'selected={sel}', f'titlebar={side}', f'titleActive={win}', f'taskbar={side}', f'menu={card}',
        f'text={text}', f'textDim={dim}', f'textFaint={faint}',
        f'ink={mix(win, text, 0.22)}', f'inkSoft={mix(win, text, 0.12)}', 'hardShadow=#00000000', f'onAccent={on}',
    ]

# Старые системы: квадратные углы, толстые рамки, у многих тёмный заголовок со светлым текстом.
RETRO = [
    ('win95', 'Классика 95', [
        'dark=0', 'accent=#000080', 'border=2', 'shadow=2', 'shadowButton=2', 'radius=0', 'radiusSmall=0', 'radiusLarge=0',
        'titleHeight=30', 'caption=box', 'window=#C0C0C0', 'sidebar=#C0C0C0', 'card=#FFFFFF', 'hover=#D4D0C8',
        'pressed=#A0A0A0', 'selected=#000080', 'titlebar=#808080', 'titleActive=#000080', 'taskbar=#C0C0C0', 'menu=#C0C0C0',
        'text=#000000', 'textDim=#404040', 'textFaint=#808080', 'ink=#000000', 'inkSoft=#808080', 'hardShadow=#000000',
        'onAccent=#FFFFFF', 'titleText=#FFFFFF']),
    ('luna', 'Луна', [
        'dark=0', 'accent=#316AC5', 'border=1', 'shadow=4', 'shadowButton=0', 'radius=6', 'radiusSmall=3', 'radiusLarge=8',
        'titleHeight=34', 'caption=round', 'window=#ECE9D8', 'sidebar=#D6DFF7', 'card=#FFFFFF', 'hover=#C1D2EE',
        'pressed=#98B4E8', 'selected=#316AC5', 'titlebar=#7A96DF', 'titleActive=#0054E3', 'taskbar=#245EDC', 'menu=#FFFFFF',
        'text=#000000', 'textDim=#3B3B3B', 'textFaint=#7F7F7F', 'ink=#0831D9', 'inkSoft=#7A96DF', 'hardShadow=#00000040',
        'onAccent=#FFFFFF', 'titleText=#FFFFFF', 'barText=#FFFFFF']),
    ('platina', 'Платина', [
        'dark=0', 'accent=#6666CC', 'border=1', 'shadow=2', 'shadowButton=1', 'radius=0', 'radiusSmall=0', 'radiusLarge=0',
        'titleHeight=26', 'caption=box', 'captionLeft=1', 'titleCenter=1', 'window=#DDDDDD', 'sidebar=#CCCCCC', 'card=#FFFFFF',
        'hover=#E6E6E6', 'pressed=#BBBBBB', 'selected=#CCCCFF', 'titlebar=#DDDDDD', 'titleActive=#CCCCCC', 'taskbar=#DDDDDD',
        'menu=#DDDDDD', 'text=#000000', 'textDim=#444444', 'textFaint=#888888', 'ink=#000000', 'inkSoft=#777777',
        'hardShadow=#555555', 'onAccent=#FFFFFF']),
    ('akva', 'Аква', [
        'dark=0', 'accent=#3875D7', 'border=1', 'shadow=8', 'shadowButton=0', 'radius=8', 'radiusSmall=5', 'radiusLarge=10',
        'titleHeight=32', 'caption=dots', 'captionLeft=1', 'titleCenter=1', 'material=glass', 'opacity=230', 'blur=16',
        'window=#ECECEC', 'sidebar=#E1E5EB', 'card=#FFFFFF', 'hover=#DCE8FA', 'pressed=#B5CDF4', 'selected=#B5D5FF',
        'titlebar=#E8E8E8', 'titleActive=#DADADA', 'taskbar=#E8E8E8', 'menu=#F6F6F6', 'text=#1A1A1A', 'textDim=#4D4D4D',
        'textFaint=#8C8C8C', 'ink=#A5A5A5', 'inkSoft=#C8C8C8', 'hardShadow=#00000038', 'onAccent=#FFFFFF']),
    ('motif', 'Мотив', [
        'dark=0', 'accent=#B24D7A', 'border=2', 'shadow=2', 'shadowButton=2', 'radius=0', 'radiusSmall=0', 'radiusLarge=0',
        'titleHeight=28', 'caption=box', 'titleCenter=1', 'window=#AEB2C3', 'sidebar=#9397A8', 'card=#C6CADB', 'hover=#BEC2D3',
        'pressed=#8C90A1', 'selected=#7A90B0', 'titlebar=#8C90A1', 'titleActive=#7A90B0', 'taskbar=#AEB2C3', 'menu=#AEB2C3',
        'text=#000000', 'textDim=#2B2E3A', 'textFaint=#5A5E6E', 'ink=#3E4252', 'inkSoft=#73778A', 'hardShadow=#3E4252',
        'onAccent=#FFFFFF', 'titleText=#FFFFFF']),
    ('amiga', 'Верстак', [
        'dark=0', 'accent=#6688BB', 'border=2', 'shadow=0', 'shadowButton=0', 'radius=0', 'radiusSmall=0', 'radiusLarge=0',
        'titleHeight=26', 'caption=box', 'window=#AAAAAA', 'sidebar=#999999', 'card=#BBBBBB', 'hover=#B8B8B8',
        'pressed=#888888', 'selected=#6688BB', 'titlebar=#AAAAAA', 'titleActive=#6688BB', 'taskbar=#0055AA', 'menu=#FFFFFF',
        'text=#000000', 'textDim=#222222', 'textFaint=#555555', 'ink=#000000', 'inkSoft=#555555', 'hardShadow=#00000000',
        'onAccent=#FFFFFF', 'titleText=#FFFFFF', 'barText=#FFFFFF']),
    ('next', 'Следующий шаг', [
        'dark=0', 'accent=#555555', 'border=1', 'shadow=3', 'shadowButton=1', 'radius=0', 'radiusSmall=0', 'radiusLarge=0',
        'titleHeight=26', 'caption=box', 'titleCenter=1', 'window=#AAAAAA', 'sidebar=#999999', 'card=#FFFFFF', 'hover=#BBBBBB',
        'pressed=#777777', 'selected=#FFFFFF', 'titlebar=#555555', 'titleActive=#000000', 'taskbar=#AAAAAA', 'menu=#AAAAAA',
        'text=#000000', 'textDim=#333333', 'textFaint=#666666', 'ink=#000000', 'inkSoft=#555555', 'hardShadow=#000000',
        'onAccent=#FFFFFF', 'titleText=#FFFFFF']),
    ('bee', 'Пчела', [
        'dark=0', 'accent=#3366BB', 'border=1', 'shadow=3', 'shadowButton=1', 'radius=0', 'radiusSmall=2', 'radiusLarge=0',
        'titleHeight=28', 'caption=box', 'window=#D8D8D8', 'sidebar=#CBCBCB', 'card=#FFFFFF', 'hover=#E4E4E4',
        'pressed=#B8B8B8', 'selected=#CBD9F0', 'titlebar=#E8E8E8', 'titleActive=#FFCB00', 'taskbar=#D8D8D8', 'menu=#E8E8E8',
        'text=#000000', 'textDim=#333333', 'textFaint=#777777', 'ink=#606060', 'inkSoft=#A0A0A0', 'hardShadow=#00000060',
        'onAccent=#FFFFFF']),
]

def entry(i, lines):
    body = ''.join(f'      "{l}\\n"\n' for l in lines)
    return f'    {{ "{i}",\n{body.rstrip()} }},\n'

def main(out):
    s = ['// Сгенерировано tools/genthemes.py, правки делать там.\n']
    for t in MODERN: s.append(entry(*modern(t)))
    for i, name, lines in RETRO: s.append(entry(i, [f'name={name}', 'author=Ывак Inc.'] + lines))
    open(out, 'w').write(''.join(s))
    print(f'{out}: тем {len(MODERN) + len(RETRO)}')

if __name__ == '__main__':
    main(sys.argv[1] if len(sys.argv) > 1 else 'kernel/src/ui/theme_presets_ext.inc')
