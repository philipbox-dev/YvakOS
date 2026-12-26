// ЫвакОС - Web Audio API и new Audio() для страниц. Граф считает ядро (web/webaudio.cpp
// через Y.wa*), здесь только объекты, как их видит страница. Вклеивается после prelude.js.
(function () {
'use strict';
const Y = __y;
const G = globalThis;
const ETP = G.EventTarget.prototype;
const KIND = { dest: 1, gain: 2, pan: 3, biquad: 4, osc: 5, source: 6, stream: 7, conv: 8 };
const OP = { base: 0, at: 1, linear: 2, exp: 3, target: 4, cancel: 5 };
const SET = { type: 0, loop: 1, loopStart: 2, loopEnd: 3 };
const BIQUAD = ['lowpass', 'highpass', 'bandpass', 'lowshelf', 'highshelf', 'peaking', 'notch', 'allpass'];
const WAVE = ['sine', 'square', 'sawtooth', 'triangle'];
const FLT = 3.4028234663852886e38;

function fire(t, type) {
  try { t.dispatchEvent(new G.Event(type)); } catch (e) { Y.log(2, 'Ошибка в обработчике ' + type + ': ' + e); }
}
function audioError(msg) { const e = new Error(msg); e.name = 'EncodingError'; return e; }

// Узлы, буферы и потоки, которые страница бросила, освобождаются в ядре.
const nodeReg = new FinalizationRegistry(h => Y.waRelease(h[0], h[1]));
const bufReg = new FinalizationRegistry(id => Y.waBufFree(id));
const streamReg = new FinalizationRegistry(holder => { if (holder.id >= 0) Y.waStreamFree(holder.id); });

class AudioParam {
  constructor(node, idx, def, min, max) {
    this._n = node; this._i = idx;
    this.defaultValue = def; this.minValue = min; this.maxValue = max; this.automationRate = 'a-rate';
  }
  _op(op, v, t, tc) { Y.waParam(this._n.context._id, this._n._h, this._i, op, +v || 0, +t || 0, +tc || 0); return this; }
  get value() { return Y.waParamGet(this._n.context._id, this._n._h, this._i); }
  set value(v) { this._op(OP.base, v, 0, 0); }
  setValueAtTime(v, t) { return this._op(OP.at, v, t, 0); }
  linearRampToValueAtTime(v, t) { return this._op(OP.linear, v, t, 0); }
  exponentialRampToValueAtTime(v, t) { return this._op(OP.exp, v, t, 0); }
  setTargetAtTime(v, t, tc) { return this._op(OP.target, v, t, tc); }
  setValueCurveAtTime(curve, t, dur) {
    const n = curve ? curve.length : 0;
    if (!n) return this;
    // Кривую заменяем ломаной: в расписании ядра 32 места, этого хватает с запасом.
    const step = Math.max(1, Math.ceil(n / 24));
    this.setValueAtTime(curve[0], t);
    for (let i = step; i < n; i += step) this.linearRampToValueAtTime(curve[i], t + dur * i / (n - 1));
    return this.linearRampToValueAtTime(curve[n - 1], t + dur);
  }
  cancelScheduledValues(t) { return this._op(OP.cancel, 0, t, 0); }
  cancelAndHoldAtTime(t) { const v = this.value; this.cancelScheduledValues(t); return this.setValueAtTime(v, t); }
}
// Параметр, которого в ядре нет (у узлов-заглушек): просто хранит число.
class FakeParam {
  constructor(v) { this.value = v; this.defaultValue = v; this.minValue = -FLT; this.maxValue = FLT; }
  setValueAtTime(v) { this.value = v; return this; }
  linearRampToValueAtTime(v) { this.value = v; return this; }
  exponentialRampToValueAtTime(v) { this.value = v; return this; }
  setTargetAtTime(v) { this.value = v; return this; }
  setValueCurveAtTime(c) { if (c && c.length) this.value = c[c.length - 1]; return this; }
  cancelScheduledValues() { return this; }
  cancelAndHoldAtTime() { return this; }
}

class AudioNode {
  constructor(ctx, kind, nin, nout) {
    if (!ctx || ctx._id === undefined) throw new TypeError('AudioNode: нужен AudioContext');
    this.context = ctx;
    this._h = Y.waNode(ctx._id, kind);
    this.numberOfInputs = nin; this.numberOfOutputs = nout;
    this.channelCount = 2; this.channelCountMode = 'max'; this.channelInterpretation = 'speakers';
    if (this._h >= 0 && kind !== KIND.dest) nodeReg.register(this, [ctx._id, this._h]);
  }
  connect(dest) {
    if (dest instanceof AudioNode) { Y.waConnect(this.context._id, this._h, dest._h); return dest; }
    return undefined;   // в параметр (модуляция) не подключаем
  }
  disconnect(dest) { Y.waDisconnect(this.context._id, this._h, dest instanceof AudioNode ? dest._h : -1); }
}
Object.assign(AudioNode.prototype, ETP);

class AudioDestinationNode extends AudioNode {
  constructor(ctx) { super(ctx, KIND.dest, 1, 0); this.maxChannelCount = 2; }
}
class GainNode extends AudioNode {
  constructor(ctx, o) { super(ctx, KIND.gain, 1, 1); this.gain = new AudioParam(this, 0, 1, -FLT, FLT); if (o && o.gain !== undefined) this.gain.value = o.gain; }
}
class StereoPannerNode extends AudioNode {
  constructor(ctx, o) { super(ctx, KIND.pan, 1, 1); this.pan = new AudioParam(this, 0, 0, -1, 1); if (o && o.pan !== undefined) this.pan.value = o.pan; }
}
class BiquadFilterNode extends AudioNode {
  constructor(ctx, o) {
    super(ctx, KIND.biquad, 1, 1);
    this.frequency = new AudioParam(this, 0, 350, 0, ctx.sampleRate / 2);
    this.Q = new AudioParam(this, 1, 1, -FLT, FLT);
    this.gain = new AudioParam(this, 2, 0, -FLT, 1541);
    this.detune = new AudioParam(this, 3, 0, -153600, 153600);
    this._type = 'lowpass';
    if (o) { if (o.type) this.type = o.type; if (o.frequency !== undefined) this.frequency.value = o.frequency; if (o.Q !== undefined) this.Q.value = o.Q; if (o.gain !== undefined) this.gain.value = o.gain; }
  }
  get type() { return this._type; }
  set type(v) { const i = BIQUAD.indexOf(String(v)); if (i >= 0) { this._type = BIQUAD[i]; Y.waSet(this.context._id, this._h, SET.type, i); } }
  getFrequencyResponse(f, mag, ph) { for (let i = 0; i < f.length; i++) { mag[i] = 1; ph[i] = 0; } }
}
class ConvolverNode extends AudioNode {
  constructor(ctx, o) { super(ctx, KIND.conv, 1, 1); this.buffer = (o && o.buffer) || null; this.normalize = true; }
}
// Узлы, которые пока пропускают звук как есть (громкость 1).
function passThrough(ctx, extra) {
  const n = new GainNode(ctx);
  Object.assign(n, extra);
  return n;
}

class AudioScheduledSourceNode extends AudioNode {
  constructor(ctx, kind) { super(ctx, kind, 0, 1); this._started = false; }
  start(when, offset, duration) {
    if (this._started) throw new Error('InvalidStateError: start() уже был');
    this._started = true;
    this._beforeStart();
    // Играющий узел держим сами: иначе сборщик мусора отпустил бы его, и onended не пришёл бы.
    this.context._playing.set(this._h, this);
    Y.waStart(this.context._id, this._h, +when || 0, +offset || 0, duration === undefined ? undefined : +duration);
  }
  stop(when) { Y.waStop(this.context._id, this._h, +when || 0); }
  _beforeStart() {}
}
class OscillatorNode extends AudioScheduledSourceNode {
  constructor(ctx, o) {
    super(ctx, KIND.osc);
    this.frequency = new AudioParam(this, 0, 440, -ctx.sampleRate / 2, ctx.sampleRate / 2);
    this.detune = new AudioParam(this, 1, 0, -153600, 153600);
    this._type = 'sine';
    if (o) { if (o.type) this.type = o.type; if (o.frequency !== undefined) this.frequency.value = o.frequency; if (o.detune !== undefined) this.detune.value = o.detune; }
  }
  get type() { return this._type; }
  set type(v) { const i = WAVE.indexOf(String(v)); if (i >= 0) { this._type = WAVE[i]; Y.waSet(this.context._id, this._h, SET.type, i); } }
  setPeriodicWave() { this.type = 'sine'; }
}
class AudioBufferSourceNode extends AudioScheduledSourceNode {
  constructor(ctx, o) {
    super(ctx, KIND.source);
    this.playbackRate = new AudioParam(this, 0, 1, -FLT, FLT);
    this.detune = new AudioParam(this, 1, 0, -FLT, FLT);
    this._buffer = null; this._loop = false; this._ls = 0; this._le = 0;
    if (o) { if (o.buffer) this.buffer = o.buffer; if (o.loop) this.loop = true; if (o.playbackRate !== undefined) this.playbackRate.value = o.playbackRate; }
  }
  get buffer() { return this._buffer; }
  set buffer(b) { this._buffer = b || null; Y.waSetBuffer(this.context._id, this._h, b ? b._sync() : -1); }
  get loop() { return this._loop; }
  set loop(v) { this._loop = !!v; Y.waSet(this.context._id, this._h, SET.loop, this._loop ? 1 : 0); }
  get loopStart() { return this._ls; }
  set loopStart(v) { this._ls = +v || 0; Y.waSet(this.context._id, this._h, SET.loopStart, this._ls); }
  get loopEnd() { return this._le; }
  set loopEnd(v) { this._le = +v || 0; Y.waSet(this.context._id, this._h, SET.loopEnd, this._le); }
  // Отсчёты могли править после присвоения buffer: перед стартом отдаём их ядру ещё раз.
  _beforeStart() { if (this._buffer) Y.waSetBuffer(this.context._id, this._h, this._buffer._sync()); }
}
// Поток <audio>: разжимается в ядре по ходу игры.
class StreamSourceNode extends AudioScheduledSourceNode {
  constructor(ctx, streamId) {
    super(ctx, KIND.stream);
    this.playbackRate = new AudioParam(this, 0, 1, 0, FLT);
    Y.waSetStream(ctx._id, this._h, streamId);
  }
  set loop(v) { Y.waSet(this.context._id, this._h, SET.loop, v ? 1 : 0); }
}

class AudioBuffer {
  constructor(o) {
    o = o || {};
    this.length = Math.max(1, o.length | 0);
    this.numberOfChannels = Math.max(1, Math.min(2, o.numberOfChannels | 0 || 1));
    this.sampleRate = +o.sampleRate || 48000;
    this.duration = this.length / this.sampleRate;
    this._id = o._id !== undefined ? o._id : Y.waBufNew(this.numberOfChannels, this.length, this.sampleRate);
    this._ch = [];
    this._dirty = false;
    if (this._id >= 0) bufReg.register(this, this._id);
  }
  getChannelData(c) {
    if (c < 0 || c >= this.numberOfChannels) throw new RangeError('IndexSizeError: нет канала ' + c);
    if (!this._ch[c]) { const ab = Y.waBufGet(this._id, c); this._ch[c] = ab ? new Float32Array(ab) : new Float32Array(this.length); }
    this._dirty = true;   // массив отдан странице: она может его менять
    return this._ch[c];
  }
  copyFromChannel(dst, c, off) { off = off | 0; dst.set(this.getChannelData(c).subarray(off, off + dst.length)); }
  copyToChannel(src, c, off) { this.getChannelData(c).set(src, off | 0); }
  _sync() {
    if (this._dirty) { this._ch.forEach((a, c) => { if (a) Y.waBufSet(this._id, c, a); }); this._dirty = false; }
    return this._id;
  }
}

class AudioContext {
  constructor() {
    this._id = Y.waNew();
    if (this._id < 0) throw new Error('NotSupportedError: звуковых контекстов слишком много');
    this.sampleRate = 48000;
    this.baseLatency = 0.01; this.outputLatency = 0.125;
    this.state = 'running';
    this._playing = new Map();
    this.destination = new AudioDestinationNode(this);
    this.listener = { positionX: new FakeParam(0), positionY: new FakeParam(0), positionZ: new FakeParam(0), setPosition() {}, setOrientation() {} };
    this.onstatechange = null;
    this._timer = G.setInterval(() => this._pump(), 15);
  }
  get currentTime() { return Y.waTime(this._id); }
  getOutputTimestamp() { return { contextTime: this.currentTime, performanceTime: G.performance ? G.performance.now() : 0 }; }
  _pump() {
    const ended = Y.waPump(this._id);
    for (const h of ended) {
      const n = this._playing.get(h);
      if (!n) continue;
      this._playing.delete(h);
      fire(n, 'ended');
    }
  }
  _state(s) { if (this.state === s) return; this.state = s; fire(this, 'statechange'); }
  resume() { if (this.state !== 'closed') { Y.waSuspend(this._id, false); this._state('running'); } return Promise.resolve(); }
  suspend() { if (this.state !== 'closed') { Y.waSuspend(this._id, true); this._state('suspended'); } return Promise.resolve(); }
  close() { if (this.state !== 'closed') { G.clearInterval(this._timer); Y.waClose(this._id); this._playing.clear(); this._state('closed'); } return Promise.resolve(); }
  createGain() { return new GainNode(this); }
  createStereoPanner() { return new StereoPannerNode(this); }
  createBiquadFilter() { return new BiquadFilterNode(this); }
  createOscillator() { return new OscillatorNode(this); }
  createBufferSource() { return new AudioBufferSourceNode(this); }
  createConvolver() { return new ConvolverNode(this); }
  createBuffer(ch, len, rate) { return new AudioBuffer({ numberOfChannels: ch, length: len, sampleRate: rate }); }
  createDynamicsCompressor() { return passThrough(this, { threshold: new FakeParam(-24), knee: new FakeParam(30), ratio: new FakeParam(12), attack: new FakeParam(0.003), release: new FakeParam(0.25), reduction: 0 }); }
  createDelay() { return passThrough(this, { delayTime: new FakeParam(0) }); }
  createWaveShaper() { return passThrough(this, { curve: null, oversample: 'none' }); }
  createChannelSplitter() { return passThrough(this, {}); }
  createChannelMerger() { return passThrough(this, {}); }
  createPanner() {
    const p = new StereoPannerNode(this);
    Object.assign(p, { panningModel: 'equalpower', distanceModel: 'inverse', positionX: new FakeParam(0), positionY: new FakeParam(0), positionZ: new FakeParam(0), setPosition() {}, setOrientation() {} });
    return p;
  }
  createAnalyser() {
    return passThrough(this, { fftSize: 2048, frequencyBinCount: 1024, minDecibels: -100, maxDecibels: -30, smoothingTimeConstant: 0.8,
      getByteFrequencyData(a) { a.fill(0); }, getFloatFrequencyData(a) { a.fill(-100); }, getByteTimeDomainData(a) { a.fill(128); }, getFloatTimeDomainData(a) { a.fill(0); } });
  }
  createMediaElementSource(el) { const n = passThrough(this, {}); n.mediaElement = el; return n; }
  createPeriodicWave() { return {}; }
  decodeAudioData(ab, ok, no) {
    return new Promise((resolve, reject) => {
      // Разжатие ощутимо по времени: не в том же такте, где его попросили.
      G.setTimeout(() => {
        const r = ab instanceof ArrayBuffer ? Y.waDecode(ab) : null;
        if (!r) {
          const e = audioError('Не удалось разобрать звук');
          if (typeof no === 'function') { try { no(e); } catch (x) { Y.log(2, String(x)); } }
          reject(e);
          return;
        }
        const b = new AudioBuffer({ _id: r[0], sampleRate: r[1], numberOfChannels: r[2], length: r[3] });
        if (typeof ok === 'function') { try { ok(b); } catch (x) { Y.log(2, String(x)); } }
        resolve(b);
      }, 0);
    });
  }
}
Object.assign(AudioContext.prototype, ETP);

Object.assign(G, {
  AudioContext, webkitAudioContext: AudioContext, BaseAudioContext: AudioContext, AudioNode, AudioParam, AudioBuffer,
  GainNode, StereoPannerNode, BiquadFilterNode, OscillatorNode, AudioBufferSourceNode, ConvolverNode,
  AudioScheduledSourceNode, AudioDestinationNode,
});

// ---- new Audio() ----
// Один общий контекст на страницу; сжатые файлы небольшого размера помним по адресу,
// чтобы шаги и щелчки, которые создают new Audio(url) на каждый звук, не качались заново.
let shared = null;
const sharedCtx = () => shared || (shared = new AudioContext());
const bytesCache = new Map();
const CACHE_MAX = 2 << 20;
function bytesOf(url) {
  const hit = bytesCache.get(url);
  if (hit) return hit;
  const p = G.fetch(url).then(r => { if (!r.ok) throw new Error('HTTP ' + r.status); return r.arrayBuffer(); })
    .then(ab => { if (ab.byteLength > CACHE_MAX) bytesCache.delete(url); return ab; });
  bytesCache.set(url, p);
  p.catch(() => bytesCache.delete(url));
  return p;
}

class Audio {
  constructor(src) {
    this._src = ''; this._vol = 1; this._muted = false; this._loop = false; this._rate = 1;
    this._pos = 0; this._gen = 0; this._waiters = []; this._want = false;
    this._sn = null; this._g = null;
    this._holder = { id: -1 };
    streamReg.register(this, this._holder);
    this.paused = true; this.ended = false; this.readyState = 0; this.networkState = 0;
    this.duration = NaN; this.error = null; this.preload = 'auto'; this.autoplay = false;
    this.defaultMuted = false; this.crossOrigin = null;
    if (src !== undefined) this.src = src;
  }
  get src() { return this._src; }
  set src(v) {
    v = String(v || '');
    try { this._src = v ? new G.URL(v, G.location.href).href : ''; } catch (e) { this._src = v; }
    this._load();
  }
  get currentSrc() { return this._src; }
  setAttribute(k, v) { if (k === 'src') this.src = v; else if (k === 'loop') this.loop = true; else this[k] = v; }
  getAttribute(k) { return k === 'src' ? this._src : null; }
  load() { this._load(); }
  canPlayType(t) { return /mpeg|mp3|wav|ogg|opus|aac|mp4|m4a|flac/i.test(String(t)) ? 'probably' : ''; }
  _load() {
    this._halt();
    this.readyState = 0; this.duration = NaN; this.error = null; this._pos = 0;
    const gen = ++this._gen, url = this._src;
    if (!url) return;
    this.networkState = 2;
    fire(this, 'loadstart');
    bytesOf(url).then(ab => {
      if (gen !== this._gen) return;
      const r = Y.waStream(ab);
      if (!r) throw audioError('Не удалось разобрать звук ' + url);
      if (this._holder.id >= 0) Y.waStreamFree(this._holder.id);
      this._holder.id = r[0];
      this.duration = r[1] > 0 ? r[1] : Infinity;
      this.readyState = 4; this.networkState = 1;
      for (const e of ['durationchange', 'loadedmetadata', 'loadeddata', 'canplay', 'canplaythrough']) fire(this, e);
      if (this._want) this._start();
    }).catch(e => {
      if (gen !== this._gen) return;
      this.error = { code: 4, message: String(e) };
      this.networkState = 3;
      const w = this._waiters; this._waiters = [];
      for (const x of w) x[1](e);
      this.paused = true;
      fire(this, 'error');
    });
  }
  play() {
    if (this.ended && !this._loop) this._pos = 0;
    this.ended = false;
    const was = this.paused;
    this.paused = false;
    if (was) fire(this, 'play');
    return new Promise((ok, no) => {
      if (this.readyState >= 2) { if (was || !this._sn) this._start(); ok(); }
      else { this._want = true; this._waiters.push([ok, no]); if (!this._src) no(new Error('NotSupportedError: нет src')); }
    });
  }
  _start() {
    this._want = false;
    this._halt();
    if (this.paused || this._holder.id < 0) return;
    const ctx = sharedCtx();
    const n = new StreamSourceNode(ctx, this._holder.id);
    const g = ctx.createGain();
    g.gain.value = this._muted ? 0 : this._vol;
    n.loop = this._loop;
    n.playbackRate.value = this._rate;
    n.connect(g); g.connect(ctx.destination);
    n.onended = () => {
      if (this._sn !== n) return;
      this._sn = null;
      this._pos = 0; this.paused = true; this.ended = true;
      fire(this, 'pause'); fire(this, 'ended');
    };
    this._sn = n; this._g = g;
    n.start(0, this._pos);
    const w = this._waiters; this._waiters = [];
    for (const x of w) x[0]();
    fire(this, 'playing');
  }
  // Остановить звук, не трогая paused (это делают pause() и _load()).
  _halt() {
    if (!this._sn) return;
    const n = this._sn;
    this._sn = null;
    try { n.stop(0); n.disconnect(); this._g.disconnect(); } catch (e) { /* контекст уже закрыт */ }
  }
  pause() {
    if (this.paused) return;
    this._pos = this.currentTime;
    this._want = false;
    this._halt();
    this.paused = true;
    fire(this, 'pause');
  }
  get currentTime() { return this._sn ? Y.waPos(this._sn.context._id, this._sn._h) : this._pos; }
  set currentTime(t) {
    this._pos = Math.max(0, +t || 0);
    if (this._sn) this._start();
    fire(this, 'seeked'); fire(this, 'timeupdate');
  }
  fastSeek(t) { this.currentTime = t; }
  get volume() { return this._vol; }
  set volume(v) { this._vol = Math.max(0, Math.min(1, +v || 0)); if (this._g) this._g.gain.value = this._muted ? 0 : this._vol; fire(this, 'volumechange'); }
  get muted() { return this._muted; }
  set muted(v) { this._muted = !!v; if (this._g) this._g.gain.value = this._muted ? 0 : this._vol; fire(this, 'volumechange'); }
  get loop() { return this._loop; }
  set loop(v) { this._loop = !!v; if (this._sn) this._sn.loop = this._loop; }
  get playbackRate() { return this._rate; }
  set playbackRate(v) { this._rate = +v > 0 ? +v : 1; if (this._sn) this._sn.playbackRate.value = this._rate; fire(this, 'ratechange'); }
  get defaultPlaybackRate() { return 1; }
  set defaultPlaybackRate(v) { /* одно значение на всё */ }
}
Object.assign(Audio.prototype, ETP);
G.Audio = Audio;
G.HTMLAudioElement = Audio;
G.HTMLMediaElement = G.HTMLMediaElement || Audio;
})();
