// ЫвакОС - лёгкая замена TinyMCE. Настоящий редактор живёт в iframe с
// designMode, которых у движка нет. Здесь поле остаётся обычным textarea,
// а сайт видит привычный API: init, get, getContent, triggerSave, события.
(function () {
'use strict';
const G = globalThis;
if (G.tinymce && G.tinymce.__yvak) return;
let seq = 0;

function each(o, f, s) {
  if (!o) return;
  if (o.length !== undefined) { for (let i = 0; i < o.length; i++) if (f.call(s, o[i], i) === false) return; }
  else for (const k in o) if (Object.prototype.hasOwnProperty.call(o, k) && f.call(s, o[k], k) === false) return;
}
const Tools = {
  each, map: (a, f) => Array.prototype.map.call(a || [], f), grep: (a, f) => Array.prototype.filter.call(a || [], f || (x => x)),
  inArray: (a, v) => (a ? Array.prototype.indexOf.call(a, v) : -1), isArray: Array.isArray, trim: s => (s == null ? '' : String(s).trim()),
  extend: (t, ...a) => { for (const o of a) if (o) for (const k in o) t[k] = o[k]; return t; },
  is: (o, t) => (t ? (t === 'array' ? Array.isArray(o) : typeof o === t) : o !== undefined),
  makeMap: (s, d) => { const m = {}; String(s || '').split(d || /[ ,]/).forEach(x => { if (x) m[x] = {}; }); return m; },
  explode: (s, d) => (Array.isArray(s) ? s : String(s || '').split(d || ',').map(x => x.trim()).filter(Boolean)),
  resolve: (n, o) => String(n).split('.').reduce((a, k) => (a ? a[k] : undefined), o || G),
  hasOwn: (o, k) => Object.prototype.hasOwnProperty.call(o, k),
};
const noop = () => {};
const registry = () => ({ add: noop, get: () => undefined, load: noop, requireLangPack: noop, urls: {}, lookup: {}, createUrl: () => '' });

class Editor {
  constructor(el, settings, mgr) {
    if (!el.id) el.id = 'mce_' + seq++;
    this.id = el.id;
    this.targetElm = el;
    this.settings = settings;
    this.editorManager = mgr;
    this.initialized = false;
    this.removed = false;
    this._h = Object.create(null);
    this.plugins = {}; this.buttons = {}; this.menuItems = {};
    this.editorContainer = el; this.bodyElement = el; this.contentAreaContainer = el;
    this.contentDocument = document; this.contentWindow = G; this.documentBaseUrl = mgr.documentBaseURL;
    this.serializer = { serialize: () => this.getContent(), addNodeFilter: noop, addAttributeFilter: noop };
    this.parser = { addNodeFilter: noop, addAttributeFilter: noop, parse: () => null };
    this.selection = { getContent: () => '', setContent: v => this.insertContent(v), getNode: () => el, getStart: () => el, getEnd: () => el,
      getRng: () => document.createRange(), select: noop, collapse: noop, getBookmark: () => ({}), moveToBookmark: noop, isCollapsed: () => true };
    this.dom = { select: s => Array.from(document.querySelectorAll(s)), get: id => document.getElementById(id), addClass: (e, c) => e && e.classList.add(c),
      removeClass: (e, c) => e && e.classList.remove(c), setStyle: noop, getStyle: () => '', create: t => document.createElement(t), encode: s => String(s) };
    this.formatter = { register: noop, apply: noop, remove: noop, match: () => false, toggle: noop, formatChanged: noop };
    this.undoManager = { add: noop, transact: f => f(), clear: noop, hasUndo: () => false, hasRedo: () => false, undo: noop, redo: noop };
    this.windowManager = { open: () => ({ close: noop }), alert: (m, cb) => { G.alert(m); if (cb) cb(); }, confirm: (m, cb) => cb && cb(true), close: noop };
    this.notificationManager = { open: () => ({ close: noop }), close: noop };
    this.ui = { registry: { addButton: noop, addMenuItem: noop, addIcon: noop, addToggleButton: noop, addSplitButton: noop, addContextToolbar: noop } };
    this.shortcuts = { add: noop, remove: noop };
    this.theme = {};
    this.mode = { set: noop, get: () => 'design', isReadOnly: () => false };
  }
  getParam(n, d) { return n in this.settings ? this.settings[n] : d; }
  getElement() { return this.targetElm; }
  getBody() { return this.targetElm; }
  getDoc() { return document; }
  getWin() { return G; }
  getContainer() { return this.targetElm; }
  getContentAreaContainer() { return this.targetElm; }
  getContent(o) { const ev = { content: this.targetElm.value, format: (o && o.format) || 'html' }; this.fire('GetContent', ev); return ev.content; }
  setContent(v) { const ev = { content: v == null ? '' : String(v) }; this.fire('BeforeSetContent', ev); this.targetElm.value = ev.content; this.fire('SetContent', ev); return ev.content; }
  insertContent(v) { const el = this.targetElm; el.value = el.value + String(v == null ? '' : v); this.fire('change', {}); }
  save() { return this.getContent(); }
  load() { return this.getContent(); }
  on(names, cb) { String(names).split(/\s+/).forEach(n => { if (!n) return; n = n.toLowerCase(); (this._h[n] || (this._h[n] = [])).push(cb); }); return this; }
  once(n, cb) { const w = e => { this.off(n, w); return cb.call(this, e); }; return this.on(n, w); }
  off(n, cb) { if (!n) { this._h = Object.create(null); return this; } n = String(n).toLowerCase(); if (!cb) delete this._h[n]; else if (this._h[n]) this._h[n] = this._h[n].filter(f => f !== cb); return this; }
  fire(n, ev) {
    ev = ev || {}; ev.type = n; ev.target = this;
    if (!ev.preventDefault) { ev.preventDefault = () => { ev.isDefaultPrevented = () => true; }; ev.isDefaultPrevented = () => false; ev.stopPropagation = noop; }
    for (const f of (this._h[String(n).toLowerCase()] || []).slice()) { try { f.call(this, ev); } catch (e) { G.reportError(e); } }
    return ev;
  }
  dispatch(n, ev) { return this.fire(n, ev); }
  hasEventListeners(n) { return !!(this._h[String(n).toLowerCase()] || []).length; }
  addButton() {} addMenuItem() {} addContextToolbar() {} addSidebar() {} addQueryStateHandler() {} addQueryValueHandler() {} addShortcut() {} addVisual() {}
  addCommand(n, f, s) { (this._cmd || (this._cmd = {}))[String(n).toLowerCase()] = { f, s }; }
  execCommand(c, ui, v) {
    const k = String(c).toLowerCase(), own = this._cmd && this._cmd[k];
    if (own) { own.f.call(own.s || this, ui, v); return true; }
    if (k === 'mceinsertcontent' || k === 'inserthtml') { this.insertContent(v); return true; }
    if (k === 'mcesetcontent') { this.setContent(v); return true; }
    return false;
  }
  queryCommandState() { return false; }
  queryCommandValue() { return ''; }
  queryCommandSupported() { return false; }
  focus() { this.targetElm.focus(); this.editorManager.activeEditor = this; }
  hasFocus() { return document.activeElement === this.targetElm; }
  isHidden() { return false; }
  hide() { this.targetElm.style.display = 'none'; }
  show() { this.targetElm.style.display = ''; }
  isDirty() { return false; }
  setDirty() {}
  setProgressState() {}
  nodeChanged() {}
  translate(s) { return s; }
  convertURL(u) { return u; }
  getLang(n, d) { return d === undefined ? n : d; }
  remove() {
    if (this.removed) return;
    this.removed = true;
    this.fire('remove');
    const m = this.editorManager, i = m.editors.indexOf(this);
    if (i >= 0) { m.editors.splice(i, 1); delete m.editors[this.id]; }
    if (m.activeEditor === this) m.activeEditor = m.editors[0] || null;
  }
  destroy() { this.remove(); }
  render() {}
}

// Сохранённые страницы приносят с собой уже нарисованный редактор
// (div.mce-tinymce с iframe рядом со скрытым textarea): его убираем.
function unwrap(el) {
  const n = el.nextElementSibling;
  if (n && n.classList && n.classList.contains('mce-tinymce')) n.remove();
  if (el.style.display === 'none') el.style.display = '';
  if (el.style.visibility === 'hidden') el.style.visibility = '';
  el.setAttribute('aria-hidden', 'false');
}

function targets(s) {
  let list = [];
  if (s.target) list.push(s.target);
  if (s.selector) list = list.concat(Array.from(document.querySelectorAll(s.selector)));
  if (s.elements) Tools.explode(s.elements).forEach(id => { const e = document.getElementById(id); if (e) list.push(e); });
  if (s.mode === 'textareas' || s.mode === 'specific_textareas') {
    let all = Array.from(document.querySelectorAll('textarea'));
    if (s.editor_selector) all = all.filter(e => e.classList.contains(s.editor_selector));
    if (s.editor_deselector) all = all.filter(e => !e.classList.contains(s.editor_deselector));
    list = list.concat(all);
  }
  return list.filter((e, i) => e && list.indexOf(e) === i);
}

const mgr = {
  __yvak: true,
  majorVersion: '4', minorVersion: '6.3', releaseDate: '2017-05-30',
  editors: [], activeEditor: null, focusedEditor: null, settings: {},
  baseURL: '', baseURI: { toAbsolute: u => u }, documentBaseURL: '', suffix: '.min',
  i18n: { translate: s => s, add: noop, setCode: noop, getCode: () => 'ru' },
  util: { Tools, I18n: { translate: s => s, add: noop }, Delay: { setTimeout: (f, t) => setTimeout(f, t), debounce: f => f }, JSON, URI: class { constructor(u) { this.source = u; } toAbsolute(u) { return u; } getURI() { return this.source; } } },
  dom: { DOMUtils: { DOM: null }, Event: { bind: noop, unbind: noop }, ScriptLoader: { ScriptLoader: { add: noop, loadQueue: cb => cb && cb(), loadScripts: (a, cb) => cb && cb(), load: (u, cb) => cb && cb() } } },
  html: { Entities: { encodeRaw: s => s, decode: s => s }, Node: class {}, Schema: class {}, Serializer: class { serialize() { return ''; } } },
  Env: { ie: false, gecko: false, webkit: true, opera: false, mac: false, iOS: false, android: false, contentEditable: false },
  PluginManager: registry(), ThemeManager: registry(), IconManager: registry(), AddOnManager: class {},
  Editor, Tools, translate: s => s, isMac: false,
  init(s) {
    s = Object.assign({}, this.settings, s || {});
    this.settings = s;
    const made = [];
    for (const el of targets(s)) {
      if (this.get(el.id)) continue;
      const ed = new Editor(el, s, this);
      unwrap(el);
      this.editors.push(ed);
      this.editors[ed.id] = ed;
      if (!this.activeEditor) this.activeEditor = ed;
      made.push(ed);
      if (typeof s.setup === 'function') { try { s.setup(ed); } catch (e) { G.reportError(e); } }
      ed.fire('PreInit'); ed.fire('BeforeRenderUI'); ed.fire('PostRender');
      el.addEventListener('input', () => ed.fire('input', {}));
      el.addEventListener('change', () => ed.fire('change', {}));
      el.addEventListener('keyup', e => ed.fire('keyup', e));
      el.addEventListener('focus', () => { this.activeEditor = ed; ed.fire('focus', {}); });
      el.addEventListener('blur', () => ed.fire('blur', {}));
    }
    return new Promise(ok => setTimeout(() => {
      for (const ed of made) {
        if (ed.removed) continue;
        ed.initialized = true;
        ed.fire('init', {});
        if (typeof s.init_instance_callback === 'function') { try { s.init_instance_callback(ed); } catch (e) { G.reportError(e); } }
      }
      if (typeof s.oninit === 'function') { try { s.oninit(); } catch (e) { G.reportError(e); } }
      ok(made);
    }, 0));
  },
  // Как в 4.6: без аргументов - все редакторы, get(undefined) - null.
  get(id) {
    if (!arguments.length) return this.editors;
    if (id === undefined || id === null) return null;
    if (typeof id === 'number') return this.editors[id] || null;
    return this.editors.find(e => e.id === String(id)) || null;
  },
  add(ed) { this.editors.push(ed); this.editors[ed.id] = ed; return ed; },
  createEditor(id, s) { const el = document.getElementById(id); return el ? new Editor(el, s || {}, this) : null; },
  remove(sel) {
    if (sel === undefined) { this.editors.slice().forEach(e => e.remove()); return; }
    if (sel instanceof Editor) { sel.remove(); return sel; }
    const ids = typeof sel === 'string' ? Array.from(document.querySelectorAll(sel)).map(e => e.id).concat([sel.replace(/^#/, '')]) : [sel && sel.id];
    this.editors.filter(e => ids.includes(e.id)).forEach(e => e.remove());
  },
  execCommand(c, ui, v) {
    const k = String(c).toLowerCase();
    if (k === 'mceremoveeditor' || k === 'mceremovecontrol') { const e = this.get(v); if (e) e.remove(); return true; }
    if (k === 'mceaddeditor' || k === 'mceaddcontrol') { const el = document.getElementById(v); if (el) this.init(Object.assign({}, this.settings, { selector: null, target: el })); return true; }
    if (k === 'mcetoggleeditor') { const e = this.get(v); if (e) e.remove(); else this.execCommand('mceAddEditor', false, v); return true; }
    return this.activeEditor ? this.activeEditor.execCommand(c, ui, v) : false;
  },
  triggerSave() { this.editors.forEach(e => e.save()); },
  setActive(ed) { this.activeEditor = ed; },
  overrideDefaults(s) { Object.assign(this.settings, s); },
  addI18n: noop, on: noop, off: noop, fire: noop, once: noop,
};
mgr.EditorManager = mgr;
mgr.DOM = mgr.dom.DOMUtils.DOM = { select: s => Array.from(document.querySelectorAll(s)), get: id => document.getElementById(id), loadCSS: noop, addClass: noop, removeClass: noop };
mgr.ScriptLoader = mgr.dom.ScriptLoader.ScriptLoader;
G.tinymce = G.tinyMCE = mgr;
})();
