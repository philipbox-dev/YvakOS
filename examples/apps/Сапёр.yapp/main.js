// Сапёр: открывай клетки, не наступая на мины. Правая кнопка ставит флажок.

const W = 10, H = 10, MINES = 12;
const CELL = 40, PAD = 10;
const SW = W * CELL + PAD * 2;
const SH = H * CELL + PAD * 2;

const okno = ui.window("Сапёр", SW, SH + 86);
const c = okno.canvas(0, 0, SW, SH);
const info = okno.label("", PAD, SH + 8, 200, 24);

let mine = [], open = [], flag = [], over = false, winner = false, firstClick = true;

function idx(x, y) { return y * W + x; }

function reset() {
  mine = new Array(W * H).fill(false);
  open = new Array(W * H).fill(false);
  flag = new Array(W * H).fill(false);
  over = false;
  winner = false;
  firstClick = true;
  status();
  draw();
}

// Мины расставляются после первого щелчка, чтобы на него никогда не попасть.
function place(safeX, safeY) {
  let left = MINES;
  while (left > 0) {
    const x = (Math.random() * W) | 0;
    const y = (Math.random() * H) | 0;
    if (mine[idx(x, y)]) continue;
    if (Math.abs(x - safeX) <= 1 && Math.abs(y - safeY) <= 1) continue;
    mine[idx(x, y)] = true;
    left -= 1;
  }
}

function around(x, y) {
  let n = 0;
  for (let dy = -1; dy <= 1; ++dy)
    for (let dx = -1; dx <= 1; ++dx) {
      const nx = x + dx, ny = y + dy;
      if (nx < 0 || nx >= W || ny < 0 || ny >= H) continue;
      if (mine[idx(nx, ny)]) n += 1;
    }
  return n;
}

function reveal(x, y) {
  if (x < 0 || x >= W || y < 0 || y >= H) return;
  const i = idx(x, y);
  if (open[i] || flag[i]) return;
  open[i] = true;
  if (around(x, y) !== 0) return;
  for (let dy = -1; dy <= 1; ++dy)
    for (let dx = -1; dx <= 1; ++dx)
      if (dx || dy) reveal(x + dx, y + dy);
}

function status() {
  let left = MINES;
  for (let i = 0; i < W * H; ++i) if (flag[i]) left -= 1;
  info.text = over ? "Подорвались. Нажмите Заново" : winner ? "Поле разминировано!" : "Мин осталось: " + left;
}

function checkWin() {
  for (let i = 0; i < W * H; ++i) if (!mine[i] && !open[i]) return false;
  return true;
}

const NUMCOL = ["#161B26", "#3D6FE0", "#1F8A57", "#E04A33", "#24334D", "#B8800F", "#22AFC4", "#161B26", "#4F5766"];

function draw() {
  c.clear("#EFE6D3");
  for (let y = 0; y < H; ++y)
    for (let x = 0; x < W; ++x) {
      const i = idx(x, y);
      const px = PAD + x * CELL, py = PAD + y * CELL;
      if (open[i]) {
        c.round(px, py, CELL - 3, CELL - 3, 6, "#FBF7EE");
        if (mine[i]) {
          c.circle(px + 18, py + 18, 11, "#E04A33");
        } else {
          const n = around(x, y);
          if (n) c.text(px + 13, py + 6, String(n), NUMCOL[n], 20);
        }
      } else {
        c.round(px + 3, py + 3, CELL - 3, CELL - 3, 6, "#161B26");
        c.round(px, py, CELL - 3, CELL - 3, 6, "#D8CDB4");
        if (flag[i]) {
          c.rect(px + 17, py + 9, 3, 20, "#161B26");
          c.round(px + 20, py + 9, 12, 9, 2, "#E04A33");
        }
      }
    }
}

c.onmousedown = (px, py, button) => {
  if (over || winner) return;
  const x = ((px - PAD) / CELL) | 0;
  const y = ((py - PAD) / CELL) | 0;
  if (x < 0 || x >= W || y < 0 || y >= H) return;
  const i = idx(x, y);

  if (button === 2) {
    if (!open[i]) flag[i] = !flag[i];
  } else {
    if (flag[i]) return;
    if (firstClick) { place(x, y); firstClick = false; }
    if (mine[i]) {
      over = true;
      for (let k = 0; k < W * H; ++k) if (mine[k]) open[k] = true;
      ui.notify("Сапёр", "Подорвались");
    } else {
      reveal(x, y);
      if (checkWin()) { winner = true; ui.notify("Сапёр", "Поле разминировано"); }
    }
  }
  status();
  draw();
};

okno.button("Заново", SW - 130, SH + 4, 116, 34, reset);
okno.onkey = k => { if (k === "Escape") okno.close(); };

reset();
