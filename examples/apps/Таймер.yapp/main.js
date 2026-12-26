// Таймер и секундомер: пример программы, а не игры. Показывает поля,
// кнопки, ползунок и холст в одном окне.

const okno = ui.window("Таймер", 420, 330);
const c = okno.canvas(0, 0, 420, 170);

let total = 5 * 60;   // сколько отсчитывать, в секундах
let left = total;
let running = false;
let ticker = null;

const slider = okno.slider(1, 60, 5, 20, 186, 280, 36, () => {
  if (running) return;
  total = slider.value * 60;
  left = total;
  show();
});
const minutes = okno.label("5 минут", 312, 190, 90, 28);

const startBtn = okno.primary("Пуск", 20, 240, 120, 40, () => {
  running = !running;
  startBtn.text = running ? "Пауза" : "Пуск";
});

okno.button("Сброс", 150, 240, 120, 40, () => {
  running = false;
  startBtn.text = "Пуск";
  left = total;
  show();
});

okno.button("Закрыть", 280, 240, 120, 40, () => okno.close());

function two(n) { return (n < 10 ? "0" : "") + n; }

function show() {
  const m = (left / 60) | 0, s = left % 60;
  const done = total > 0 ? (total - left) / total : 0;

  c.clear("#EFE6D3");
  // Полоса заполняется по мере того, как время уходит.
  c.round(24, 118, 372, 22, 11, "#161B26");
  c.round(26, 120, Math.max(0, (368 * done) | 0), 18, 9, left === 0 ? "#E04A33" : "#F2B229");
  c.text(96, 20, two(m) + ":" + two(s), left === 0 ? "#E04A33" : "#161B26", 64);

  minutes.text = slider.value + (slider.value === 1 ? " минута" : slider.value < 5 ? " минуты" : " минут");
}

ticker = setInterval(() => {
  if (!running || left <= 0) return;
  left -= 1;
  if (left === 0) {
    running = false;
    startBtn.text = "Пуск";
    ui.notify("Таймер", "Время вышло");
  }
  show();
}, 1000);

okno.onkey = k => { if (k === "Escape") okno.close(); };
okno.onclose = () => clearInterval(ticker);

show();
