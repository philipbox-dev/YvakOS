// ЫвакОС - шаблоны приложений в ЫвакIDE: меню "Новое приложение". Первые три на
// старом API, остальные показывают API версии 2 (права, диалоги, сеть, звук).
#pragma once

namespace yvak::desk {
struct IdeTemplate {
    const char* name;      // имя папки и приложения
    const char* appIcon;   // значок приложения
    const char* menu;      // пункт меню
    const char* menuIcon;
    const char* ini;       // дополнительные строки app.ini
    const char* src;       // main.js
};

inline constexpr IdeTemplate IDE_TEMPLATES[] = {
    { "Счётчик", "app-calc", "Окно с кнопками", "mouse-pointer-2", "", R"JS(const w = ui.window('Счётчик', 360, 180);
let n = 0;
const label = w.title2('0', 24, 20, 312, 48);
w.primary('Плюс один', 24, 100, 150, 40, () => { n++; label.text = n; });
w.button('Сброс', 186, 100, 150, 40, () => { n = 0; label.text = n; });
)JS" },
    { "Список дел", "app-tasks", "Список дел", "list-todo", "", R"JS(const w = ui.window('Список дел', 440, 420);
const field = w.field(16, 16, 300, 40, 'Новая задача');
const list = w.list(16, 70, 408, 280);
const FILE = 'дела.json';

function save() { fs.write(FILE, JSON.stringify(list.items)); }
function load() { const s = fs.read(FILE); if (s) list.items = JSON.parse(s); }

function add() {
  const t = field.text.trim();
  if (!t) return;
  list.add(t);
  field.clear();
  save();
}

field.onenter = add;
w.primary('Добавить', 324, 16, 100, 40, add);
w.button('Удалить', 16, 362, 120, 40, () => {
  if (list.selected < 0) return;
  list.remove(list.selected);
  save();
});
load();
)JS" },
    { "Мячик", "app-game", "Игра на холсте", "gamepad-2", "", R"JS(const w = ui.window('Мячик', 480, 400);
const c = w.canvas(0, 0, 480, 360);
const score = w.label('Счёт: 0', 16, 364, 300, 32);
let x = 240, y = 60, dx = 3, dy = 4, pad = 200, pts = 0;

c.onmousemove = mx => { pad = Math.max(0, Math.min(400, mx - 40)); };
w.onkey = k => {
  if (k === 'ArrowLeft') pad = Math.max(0, pad - 30);
  if (k === 'ArrowRight') pad = Math.min(400, pad + 30);
};

setInterval(() => {
  x += dx; y += dy;
  if (x < 8 || x > 472) dx = -dx;
  if (y < 8) dy = -dy;
  if (y > 332 && y < 344 && x > pad && x < pad + 80) { dy = -Math.abs(dy); pts++; score.text = 'Счёт: ' + pts; }
  if (y > 368) { x = 240; y = 60; pts = 0; score.text = 'Счёт: 0'; }
  c.clear('#1d2433');
  c.round(pad, 340, 80, 10, 5, '#e8553e');
  c.circle(x, y, 8, '#f4c542');
}, 16);
)JS" },
    { "Фото", "app-photos", "Просмотр фото", "image", "api=2\n", R"JS(// Просмотр фото на API 2: открыть, повернуть, отразить, сохранить копию.
const w = ui.window('Фото', 720, 560);
const c = w.canvas(0, 56, 720, 504);
const name = w.label('Откройте картинку', 360, 14, 340, 28);
let img = null;

function show() {
  c.clear('#1d2433');
  if (!img) return;
  const k = Math.min(c.width / img.width, c.height / img.height, 1);
  const iw = Math.round(img.width * k), ih = Math.round(img.height * k);
  c.image(img, (c.width - iw) >> 1, (c.height - ih) >> 1, iw, ih);
  name.text = img.width + ' x ' + img.height;
}

function replace(next) { if (img) img.free(); img = next; show(); }

w.primary('Открыть', 12, 8, 110, 40, async () => {
  const p = await ui.openFile({ title: 'Картинка' });
  if (!p) return;
  const im = ui.loadImage(p);
  if (!im) return ui.message('Фото', 'Это не картинка');
  replace(im);
});
w.button('Повернуть', 130, 8, 110, 40, () => { if (img) replace(img.rotate(90)); });
w.button('Ещё', 248, 8, 100, 40, async () => {
  if (!img) return;
  const i = await ui.menu(['Отразить по горизонтали', 'Отразить по вертикали', '-', 'Сохранить копию...']);
  if (i === 0) replace(img.flip(true));
  if (i === 1) replace(img.flip(false));
  if (i === 3) {
    const p = await ui.saveFile({ name: 'копия.png' });
    if (p) ui.notify('Фото', img.save(p) ? 'Сохранено' : 'Не сохранилось');
  }
});
show();
)JS" },
    { "Редактор", "app-notepad", "Редактор с файлами", "file-text", "api=2\n", R"JS(// Маленький редактор на API 2: диалоги "Открыть" и "Сохранить", вопрос перед потерей.
const w = ui.window('Редактор', 600, 460);
const text = w.field(12, 60, 576, 388, 'Текст');
let path = null, saved = '';

const dirty = () => text.text !== saved;
async function keep() { return !dirty() || await ui.confirm('Изменения не сохранены. Выбросить их?'); }
function title() { w.title = (path ? path.split('/').pop() : 'Без имени') + ' - Редактор'; }

w.button('Новый', 12, 8, 100, 40, async () => { if (await keep()) { text.text = saved = ''; path = null; title(); } });
w.button('Открыть', 120, 8, 100, 40, async () => {
  if (!await keep()) return;
  const p = await ui.openFile();
  if (!p) return;
  text.text = saved = fs.read(p) || '';
  path = p; title();
});
w.primary('Сохранить', 228, 8, 120, 40, async () => {
  const p = path || await ui.saveFile({ name: 'заметка.txt' });
  if (!p) return;
  if (fs.write(p, text.text)) { path = p; saved = text.text; title(); }
  else ui.message('Редактор', 'Не удалось сохранить');
});
w.onclose = () => {};
title();
)JS" },
    { "Погода", "app-clock", "Погода из интернета", "globe", "api=2\npermissions=net\n", R"JS(// Погода на API 2: fetch с правом net, данные open-meteo.com (без ключа).
const w = ui.window('Погода', 420, 300);
const city = w.field(16, 16, 260, 40, 'Город');
const c = w.canvas(16, 72, 388, 212);
city.text = 'Москва';

function draw(lines, color = '#e9dfc9') {
  c.clear('#1d2433');
  lines.forEach((s, i) => c.text(16, 20 + i * 44, s, i ? '#a9b4c8' : color, i ? 18 : 30));
}

async function load() {
  draw(['Ищу...']);
  try {
    const q = encodeURIComponent(city.text.trim());
    const g = await (await fetch('https://geocoding-api.open-meteo.com/v1/search?count=1&language=ru&name=' + q)).json();
    if (!g.results || !g.results.length) return draw(['Нет такого города'], '#e8553e');
    const p = g.results[0];
    const u = 'https://api.open-meteo.com/v1/forecast?current=temperature_2m,wind_speed_10m,relative_humidity_2m&latitude=' + p.latitude + '&longitude=' + p.longitude;
    const cur = (await (await fetch(u)).json()).current;
    draw([Math.round(cur.temperature_2m) + ' °C', p.name + (p.country ? ', ' + p.country : ''),
          'Ветер ' + cur.wind_speed_10m + ' км/ч', 'Влажность ' + cur.relative_humidity_2m + '%']);
  } catch (e) {
    draw(['Нет связи', String(e.message || e)], '#e8553e');
  }
}

city.onenter = load;
w.primary('Показать', 288, 16, 116, 40, load);
load();
)JS" },
    { "Звёздная игра", "app-game", "Игра со звуком", "gamepad-2", "api=2\n", R"JS(// Игра на API 2: кадры requestAnimationFrame, звук audio.tone, колесо мыши.
const w = ui.window('Звёздная игра', 480, 440);
const c = w.canvas(0, 0, 480, 400);
const score = w.label('Ловите звёзды стрелками или колесом', 12, 404, 456, 30);
let x = 220, pts = 0, stars = [], last = 0;

w.onkey = k => { if (k === 'ArrowLeft') x -= 30; if (k === 'ArrowRight') x += 30; };
c.onwheel = (mx, my, step) => { x += step * 20; };
c.onmousemove = mx => { x = mx - 30; };

function frame(t) {
  const dt = Math.min(50, t - (last || t)); last = t;
  x = Math.max(0, Math.min(420, x));
  if (Math.random() < 0.03) stars.push({ x: Math.random() * 460 + 10, y: -10, v: 1 + Math.random() * 2 });
  c.clear('#11151f');
  for (const s of stars) {
    s.y += s.v * dt / 16;
    if (s.y > 360 && s.y < 380 && s.x > x && s.x < x + 60) { s.y = 999; pts++; audio.tone(660 + pts * 20, 80, 0.25); score.text = 'Звёзд: ' + pts; }
    c.circle(s.x, s.y, 6, '#f4c542');
  }
  if (stars.some(s => s.y > 400 && s.y < 999)) audio.tone(160, 120, 0.2);
  stars = stars.filter(s => s.y < 400);
  c.round(x, 370, 60, 12, 6, '#e8553e');
  requestAnimationFrame(frame);
}
requestAnimationFrame(frame);
)JS" },
};
inline constexpr int IDE_TEMPLATE_COUNT = sizeof(IDE_TEMPLATES) / sizeof(IDE_TEMPLATES[0]);
}
