// Самопроверка API приложений версии 2: каждая часть проверяет себя и пишет итог в список.
// Заодно это пример: байты, картинки, шифрование, сеть, буфер, звук, система.

const okno = ui.window("Самопроверка API", 680, 720);
const list = okno.list(10, 10, 660, 610);
const holst = okno.canvas(10, 630, 200, 70);
let good = 0, bad = 0;

function itog(name, ok, more = "") {
  if (ok) good++; else bad++;
  list.add((ok ? "да   " : "НЕТ  ") + name + (more ? ": " + more : ""));
  okno.title = "Самопроверка API: " + good + " да, " + bad + " нет";
}
const hex = b => Array.from(b, x => x.toString(16).padStart(2, "0")).join("");
async function step(name, fn) {
  try { const r = await fn(); itog(name, r === true || (r && r.ok !== false), r && r.more || ""); }
  catch (e) { itog(name, false, String(e && e.message || e)); }
}

async function run() {
  await step("версия и права", () => ({ ok: app.api === 2 && app.has("net") && !app.has("files"), more: app.permissions.join(", ") }));
  await step("TextEncoder", () => new TextDecoder().decode(new TextEncoder().encode("Ывак 2")) === "Ывак 2");
  await step("байты в файл и обратно", () => {
    const data = new Uint8Array([0, 1, 2, 250, 255]);
    if (!fs.writeBytes(app.data + "/проба.bin", data)) return { ok: false, more: "не записалось" };
    const back = fs.readBytes(app.data + "/проба.bin");
    return back && back.length === 5 && back[3] === 250 && back[4] === 255;
  });
  await step("чужая папка без права files", () => fs.read("~/Документы") === null && !fs.writeBytes("~/чужое.bin", new Uint8Array([1])));
  await step("sha256", () => hex(crypto.sha256("abc")) === "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  await step("sha1", () => hex(crypto.sha1("abc")) === "a9993e364706816aba3e25717850c26c9cd0d89d");
  await step("hmac-sha256", () => hex(crypto.hmacSha256("key", "The quick brown fox jumps over the lazy dog")) === "f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8");
  await step("aes-ige туда и обратно", () => {
    const k = crypto.randomBytes(32), iv = crypto.randomBytes(32), d = crypto.randomBytes(64);
    const back = crypto.aesIgeDecrypt(k, iv, crypto.aesIgeEncrypt(k, iv, d));
    return hex(back) === hex(d);
  });
  await step("modPow", () => hex(crypto.modPow(new Uint8Array([4]), new Uint8Array([13]), new Uint8Array([1, 241]))) === "01bd");
  await step("картинка: создать, повернуть, сохранить, открыть", () => {
    const img = ui.createImage(40, 20, 0xFFE0402A);
    const r = img.rotate(90);
    if (r.width !== 20 || r.height !== 40) return { ok: false, more: r.width + "x" + r.height };
    if (!r.save(app.data + "/проба.png")) return { ok: false, more: "не сохранилась" };
    const back = ui.loadImage(app.data + "/проба.png");
    const px = back && back.pixels();
    holst.clear("#202020").image(back, 10, 10).image(img, 50, 10);
    return back && back.width === 20 && px[0] === 0xE0 && px[1] === 0x40 && px[3] === 255;
  });
  await step("буфер обмена", () => { clipboard.writeText("ывак буфер"); return clipboard.readText() === "ывак буфер"; });
  await step("сведения о системе", () => { const s = system.info(); return { ok: s.threads > 0 && s.memTotal > 0, more: s.cpu + ", ядер " + s.threads }; });
  await step("звук: тон и свой поток", () => {
    audio.tone(660, 120, 0.2);
    const st = audio.stream({ rate: 22050, channels: 1, category: "game", name: "самопроверка" });
    const n = st.write(Array.from({ length: 2205 }, (_, i) => 0.2 * Math.sin(i / 22050 * 2 * Math.PI * 440)));
    const ok = n === 2205;
    setTimeout(() => st.close(), 500);
    return { ok, more: "принято " + n + " кадров" };
  });
  await step("fetch http", async () => {
    const r = await fetch("http://example.com/");
    const t = await r.text();
    return { ok: r.ok && t.includes("Example Domain"), more: "код " + r.status + ", " + t.length + " байт" };
  });
  await step("fetch https и json", async () => {
    const r = await fetch("https://httpbin.org/json");
    const j = await r.json();
    return { ok: r.ok && !!j.slideshow, more: "код " + r.status };
  });
  await step("TCP: HTTP руками", () => new Promise(res => {
    const s = net.connect("example.com", 80);
    let got = "";
    s.onopen = () => s.send("GET / HTTP/1.0\r\nHost: example.com\r\n\r\n");
    s.ondata = d => { got += new TextDecoder().decode(d); };
    s.onclose = () => res({ ok: got.startsWith("HTTP/1."), more: got.split("\r\n")[0] });
    setTimeout(() => res({ ok: false, more: "нет ответа за 15 с" }), 15000);
  }));
  await step("TLS: сокет с шифрованием", () => new Promise(res => {
    const s = net.connect("example.com", 443, { tls: true });
    let got = "";
    s.onopen = () => s.send("GET / HTTP/1.0\r\nHost: example.com\r\n\r\n");
    s.ondata = d => { got += new TextDecoder().decode(d); if (got.includes("\r\n\r\n")) { s.close(); res({ ok: got.startsWith("HTTP/1."), more: got.split("\r\n")[0] }); } };
    s.onclose = e => res({ ok: got.startsWith("HTTP/1."), more: e || got.split("\r\n")[0] });
    setTimeout(() => res({ ok: false, more: "нет ответа за 15 с" }), 15000);
  }));
  list.add("Готово: " + good + " да, " + bad + " нет");
  fs.write(app.data + "/итог.txt", list.items.join("\n") + "\n");
}

run();
