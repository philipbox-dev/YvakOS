// Пятнашки: собери числа по порядку, пустая клетка в правом нижнем углу.
// Щёлкай по фишке рядом с пустой клеткой, она туда переедет.

const N = 4;
const CELL = 86;
const PAD = 14;
const SIZE = N * CELL + PAD * 2;

const okno = ui.window("Пятнашки", SIZE, SIZE + 86);
const c = okno.canvas(0, 0, SIZE, SIZE);
const info = okno.label("Ходов: 0", PAD, SIZE + 8, 160, 24);

let board = [];
let moves = 0;
let won = false;

function reset() {
  board = [];
  for (let i = 1; i < N * N; ++i) board.push(i);
  board.push(0);
  // Мешаем случайными ходами от собранного положения: так точно получится
  // складываемая расстановка, а не одна из половины неразрешимых.
  for (let i = 0; i < 400; ++i) {
    const n = neighbours(board.indexOf(0));
    swap(n[(Math.random() * n.length) | 0], board.indexOf(0));
  }
  moves = 0;
  won = false;
  info.text = "Ходов: 0";
  draw();
}

function neighbours(i) {
  const r = (i / N) | 0, col = i % N, out = [];
  if (r > 0) out.push(i - N);
  if (r < N - 1) out.push(i + N);
  if (col > 0) out.push(i - 1);
  if (col < N - 1) out.push(i + 1);
  return out;
}

function swap(a, b) {
  const t = board[a];
  board[a] = board[b];
  board[b] = t;
}

function solved() {
  for (let i = 0; i < N * N - 1; ++i) if (board[i] !== i + 1) return false;
  return true;
}

function draw() {
  c.clear("#EFE6D3");
  for (let i = 0; i < N * N; ++i) {
    const x = PAD + (i % N) * CELL;
    const y = PAD + ((i / N) | 0) * CELL;
    const v = board[i];
    if (v === 0) continue;
    const done = v === i + 1;
    c.round(x + 5, y + 5, CELL - 8, CELL - 8, 10, "#161B26");
    c.round(x, y, CELL - 8, CELL - 8, 10, done ? "#F2B229" : "#FBF7EE");
    c.text(x + (v < 10 ? 28 : 20), y + 18, String(v), "#161B26", 30);
  }
  if (won) {
    c.round(PAD, SIZE / 2 - 34, SIZE - PAD * 2, 68, 12, "#161B26");
    c.text(PAD + 24, SIZE / 2 - 18, "Собрано за " + moves + " ходов!", "#F2B229", 24);
  }
}

c.onclick = (px, py) => {
  if (won) { reset(); return; }
  const col = ((px - PAD) / CELL) | 0;
  const row = ((py - PAD) / CELL) | 0;
  if (col < 0 || col >= N || row < 0 || row >= N) return;
  const i = row * N + col;
  const empty = board.indexOf(0);
  if (neighbours(i).indexOf(empty) < 0) return;
  swap(i, empty);
  moves += 1;
  info.text = "Ходов: " + moves;
  if (solved()) {
    won = true;
    ui.notify("Пятнашки", "Собрано за " + moves + " ходов");
  }
  draw();
};

okno.button("Заново", SIZE - 130, SIZE + 4, 116, 34, reset);

okno.onkey = k => { if (k === "Escape") okno.close(); };

reset();
