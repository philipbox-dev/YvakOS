(function () {
'use strict';
const Y = __y;
const P = __proto_node;
const G = globalThis;
const def = (o, n, get, set) => Object.defineProperty(o, n, { get, set, configurable: true, enumerable: false });
const fn = (o, n, f) => Object.defineProperty(o, n, { value: f, writable: true, configurable: true, enumerable: false });

// ---- события ----
class Event {
  constructor(type, init) {
    init = init || {};
    this.type = String(type);
    this.bubbles = !!init.bubbles;
    this.cancelable = init.cancelable !== false;
    this.composed = !!init.composed;
    this.defaultPrevented = false;
    this.target = null;
    this.currentTarget = null;
    this.eventPhase = 0;
    this.timeStamp = Y.now();
    this.isTrusted = false;
    this._stop = false;
    this._stopNow = false;
  }
  preventDefault() { if (this.cancelable) this.defaultPrevented = true; }
  stopPropagation() { this._stop = true; }
  stopImmediatePropagation() { this._stop = true; this._stopNow = true; }
  composedPath() { return this._path || []; }
  get returnValue() { return !this.defaultPrevented; }
  set returnValue(v) { if (!v) this.preventDefault(); }
  get srcElement() { return this.target; }
}
Event.NONE = 0; Event.CAPTURING_PHASE = 1; Event.AT_TARGET = 2; Event.BUBBLING_PHASE = 3;
class CustomEvent extends Event { constructor(t, i) { super(t, i); this.detail = i && i.detail !== undefined ? i.detail : null; } }
class UIEvent extends Event { constructor(t, i) { super(t, i); this.view = G; this.detail = (i && i.detail) || 0; } }
class MouseEvent extends UIEvent {
  constructor(t, i) {
    super(t, i); i = i || {};
    this.clientX = i.clientX || 0; this.clientY = i.clientY || 0; this.pageX = this.clientX; this.pageY = this.clientY;
    this.screenX = this.clientX; this.screenY = this.clientY; this.offsetX = 0; this.offsetY = 0;
    this.button = i.button || 0; this.buttons = i.buttons || 0;
    this.ctrlKey = !!i.ctrlKey; this.shiftKey = !!i.shiftKey; this.altKey = !!i.altKey; this.metaKey = !!i.metaKey;
    this.relatedTarget = i.relatedTarget || null;
  }
}
class PointerEvent extends MouseEvent { constructor(t, i) { super(t, i); this.pointerId = 1; this.pointerType = 'mouse'; this.isPrimary = true; } }
class KeyboardEvent extends UIEvent {
  constructor(t, i) {
    super(t, i); i = i || {};
    this.key = i.key || ''; this.code = i.code || ''; this.keyCode = i.keyCode || 0; this.which = this.keyCode; this.charCode = 0;
    this.ctrlKey = !!i.ctrlKey; this.shiftKey = !!i.shiftKey; this.altKey = !!i.altKey; this.metaKey = !!i.metaKey; this.repeat = false;
  }
}
class FocusEvent extends UIEvent {}
class InputEvent extends UIEvent { constructor(t, i) { super(t, i); this.data = (i && i.data) || null; this.inputType = (i && i.inputType) || ''; } }
class SubmitEvent extends Event { constructor(t, i) { super(t, i); this.submitter = (i && i.submitter) || null; } }
class ErrorEvent extends Event { constructor(t, i) { super(t, i); this.message = (i && i.message) || ''; this.error = (i && i.error) || null; } }
class MessageEvent extends Event { constructor(t, i) { super(t, i); this.data = i ? i.data : undefined; this.origin = ''; } }
class PopStateEvent extends Event { constructor(t, i) { super(t, i); this.state = i ? i.state : null; } }

function listeners(t) { return t.__l || (Object.defineProperty(t, '__l', { value: Object.create(null), enumerable: false }), t.__l); }
const ET = {
  addEventListener(type, cb, opt) {
    if (!cb) return;
    const capture = typeof opt === 'boolean' ? opt : !!(opt && opt.capture);
    const once = !!(opt && typeof opt === 'object' && opt.once);
    const l = listeners(this); const a = l[type] || (l[type] = []);
    if (a.some(e => e.cb === cb && e.capture === capture)) return;
    a.push({ cb, capture, once });
  },
  removeEventListener(type, cb, opt) {
    const capture = typeof opt === 'boolean' ? opt : !!(opt && opt.capture);
    const a = this.__l && this.__l[type]; if (!a) return;
    const i = a.findIndex(e => e.cb === cb && e.capture === capture); if (i >= 0) a.splice(i, 1);
  },
  dispatchEvent(ev) { return !dispatchTo(this, ev); },
};
function invoke(t, ev, capturePhase) {
  const a = t.__l && t.__l[ev.type];
  const handlers = a ? a.slice() : [];
  for (const e of handlers) {
    if (ev._stopNow) break;
    if (ev.eventPhase !== 2 && e.capture !== capturePhase) continue;
    if (e.once) t.removeEventListener(ev.type, e.cb, e.capture);
    try {
      const r = typeof e.cb === 'function' ? e.cb.call(t, ev) : e.cb.handleEvent(ev);
      if (r === false) ev.preventDefault();
    } catch (err) { reportError(err); }
  }
  if (!capturePhase || ev.eventPhase === 2) {
    const h = t['on' + ev.type];
    if (typeof h === 'function' && !ev._stopNow) {
      try { const r = h.call(t, ev); if (r === false) ev.preventDefault(); } catch (err) { reportError(err); }
    }
  }
}
function dispatchTo(target, ev) {
  ev.target = target;
  const path = [];
  if (target && target.nodeType) {
    for (let n = target; n; n = Y.parent(n)) path.push(n);
    if (path[path.length - 1] === document) path.push(G);
  } else path.push(target);
  ev._path = path;
  for (let i = path.length - 1; i > 0 && !ev._stop; --i) { ev.eventPhase = 1; ev.currentTarget = path[i]; invoke(path[i], ev, true); }
  if (!ev._stop) { ev.eventPhase = 2; ev.currentTarget = target; invoke(target, ev, false); }
  if (ev.bubbles) for (let i = 1; i < path.length && !ev._stop; ++i) { ev.eventPhase = 3; ev.currentTarget = path[i]; invoke(path[i], ev, false); }
  ev.eventPhase = 0; ev.currentTarget = null;
  return ev.defaultPrevented;
}
function reportError(e) { Y.log(2, 'Ошибка в обработчике: ' + (e && e.stack ? e + ' ' + e.stack : e)); }

const BUBBLES = { click: 1, dblclick: 1, mousedown: 1, mouseup: 1, mousemove: 1, mouseover: 1, mouseout: 1, input: 1, change: 1, submit: 1,
  keydown: 1, keyup: 1, keypress: 1, focusin: 1, focusout: 1, pointerdown: 1, pointerup: 1, contextmenu: 1, wheel: 1, reset: 1 };

Y.dispatch = function (target, init) {
  const t = init.type;
  let ev;
  if (t === 'click' || t === 'mousedown' || t === 'mouseup' || t === 'dblclick' || t === 'contextmenu') ev = new MouseEvent(t, init);
  else if (t === 'keydown' || t === 'keyup' || t === 'keypress') ev = new KeyboardEvent(t, init);
  else if (t === 'input') ev = new InputEvent(t, init);
  else if (t === 'submit') ev = new SubmitEvent(t, init);
  else if (t === 'focus' || t === 'blur') ev = new FocusEvent(t, init);
  else ev = new Event(t, init);
  ev.bubbles = !!BUBBLES[t];
  ev.isTrusted = true;
  dispatchTo(target, ev);
  return ev.defaultPrevented;
};

// ---- узлы ----
const CONSTS = { ELEMENT_NODE: 1, TEXT_NODE: 3, COMMENT_NODE: 8, DOCUMENT_NODE: 9, DOCUMENT_FRAGMENT_NODE: 11 };
for (const k in CONSTS) fn(P, k, CONSTS[k]);
for (const k in ET) fn(P, k, ET[k]);
def(P, 'nodeType', function () { return Y.type(this); });
def(P, 'nodeName', function () { return Y.tag(this); });
def(P, 'tagName', function () { return Y.type(this) === 1 ? Y.tag(this) : undefined; });
def(P, 'localName', function () { return Y.tag(this).toLowerCase(); });
def(P, 'ownerDocument', function () { return this === document ? null : document; });
def(P, 'parentNode', function () { return Y.parent(this); });
def(P, 'parentElement', function () { const p = Y.parent(this); return p && Y.type(p) === 1 ? p : null; });
def(P, 'firstChild', function () { return Y.first(this); });
def(P, 'lastChild', function () { return Y.last(this); });
def(P, 'nextSibling', function () { return Y.next(this); });
def(P, 'previousSibling', function () { return Y.prev(this); });
def(P, 'childNodes', function () { return Y.children(this, false); });
def(P, 'children', function () { return Y.children(this, true); });
def(P, 'childElementCount', function () { return Y.children(this, true).length; });
def(P, 'firstElementChild', function () { return Y.children(this, true)[0] || null; });
def(P, 'lastElementChild', function () { const c = Y.children(this, true); return c[c.length - 1] || null; });
def(P, 'nextElementSibling', function () { let n = Y.next(this); while (n && Y.type(n) !== 1) n = Y.next(n); return n; });
def(P, 'previousElementSibling', function () { let n = Y.prev(this); while (n && Y.type(n) !== 1) n = Y.prev(n); return n; });
def(P, 'isConnected', function () { for (let n = this; n; n = Y.parent(n)) if (n === document) return true; return false; });
fn(P, 'hasChildNodes', function () { return !!Y.first(this); });
fn(P, 'contains', function (o) { for (let n = o; n; n = Y.parent(n)) if (n === this) return true; return false; });
fn(P, 'getRootNode', function () { let n = this; while (Y.parent(n)) n = Y.parent(n); return n; });
def(P, 'nodeValue', function () { return Y.type(this) === 3 ? Y.data(this) : null; }, function (v) { if (Y.type(this) === 3) Y.setData(this, String(v)); });
def(P, 'data', function () { return Y.data(this); }, function (v) { Y.setData(this, String(v)); });
def(P, 'length', function () { return Y.type(this) === 3 ? Y.data(this).length : undefined; });
def(P, 'wholeText', function () { return Y.data(this); });
def(P, 'textContent', function () { return Y.type(this) === 3 ? Y.data(this) : Y.text(this); }, function (v) {
  if (Y.type(this) === 3) { Y.setData(this, String(v)); return; }
  let c; while ((c = Y.first(this))) Y.remove(c);
  if (v !== null && v !== undefined && v !== '') Y.insert(this, Y.createText(String(v)), null);
});
def(P, 'innerText', function () { return Y.text(this); }, function (v) { this.textContent = v; });
def(P, 'outerText', function () { return Y.text(this); });
def(P, 'innerHTML', function () { return Y.html(this, false); }, function (v) {
  let c; while ((c = Y.first(this))) Y.remove(c);
  const f = Y.parse(String(v)); if (f) Y.insert(this, f, null);
});
def(P, 'outerHTML', function () { return Y.html(this, true); }, function (v) {
  const p = Y.parent(this); if (!p) return; const f = Y.parse(String(v)); if (f) Y.insert(p, f, this); Y.remove(this);
});
function toNode(x) { return x && x.nodeType ? x : Y.createText(String(x)); }
fn(P, 'appendChild', function (c) { Y.insert(this, c, null); return c; });
fn(P, 'insertBefore', function (c, ref) { Y.insert(this, c, ref || null); return c; });
fn(P, 'removeChild', function (c) { Y.remove(c); return c; });
fn(P, 'replaceChild', function (n, old) { Y.insert(this, n, old); Y.remove(old); return old; });
fn(P, 'remove', function () { Y.remove(this); });
fn(P, 'append', function (...a) { for (const x of a) Y.insert(this, toNode(x), null); });
fn(P, 'prepend', function (...a) { const f = Y.first(this); for (const x of a) Y.insert(this, toNode(x), f); });
fn(P, 'before', function (...a) { const p = Y.parent(this); if (p) for (const x of a) Y.insert(p, toNode(x), this); });
fn(P, 'after', function (...a) { const p = Y.parent(this); if (!p) return; const n = Y.next(this); for (const x of a) Y.insert(p, toNode(x), n); });
fn(P, 'replaceWith', function (...a) { const p = Y.parent(this); if (!p) return; for (const x of a) Y.insert(p, toNode(x), this); Y.remove(this); });
fn(P, 'replaceChildren', function (...a) { let c; while ((c = Y.first(this))) Y.remove(c); this.append(...a); });
fn(P, 'cloneNode', function (deep) { return Y.clone(this, !!deep); });
fn(P, 'isEqualNode', function (o) { return !!o && Y.html(this, true) === Y.html(o, true); });
fn(P, 'isSameNode', function (o) { return this === o; });
fn(P, 'normalize', function () {});
fn(P, 'compareDocumentPosition', function (o) {
  if (o === this) return 0;
  if (this.contains(o)) return 20;
  if (o.contains(this)) return 10;
  const all = Y.query(document, '*', true); const a = all.indexOf(this), b = all.indexOf(o);
  return a < b ? 4 : 2;
});
fn(P, 'insertAdjacentHTML', function (pos, html) {
  const f = Y.parse(String(html)); if (!f) return;
  pos = String(pos).toLowerCase();
  if (pos === 'beforebegin') Y.insert(Y.parent(this), f, this);
  else if (pos === 'afterbegin') Y.insert(this, f, Y.first(this));
  else if (pos === 'beforeend') Y.insert(this, f, null);
  else if (pos === 'afterend') Y.insert(Y.parent(this), f, Y.next(this));
});
fn(P, 'insertAdjacentElement', function (pos, el) {
  pos = String(pos).toLowerCase();
  if (pos === 'beforebegin') Y.insert(Y.parent(this), el, this);
  else if (pos === 'afterbegin') Y.insert(this, el, Y.first(this));
  else if (pos === 'beforeend') Y.insert(this, el, null);
  else if (pos === 'afterend') Y.insert(Y.parent(this), el, Y.next(this));
  return el;
});
fn(P, 'insertAdjacentText', function (pos, t) { this.insertAdjacentElement(pos, Y.createText(String(t))); });

// Атрибуты и свойства элементов.
fn(P, 'getAttribute', function (n) { return Y.getAttr(this, String(n)); });
fn(P, 'setAttribute', function (n, v) { Y.setAttr(this, String(n), String(v)); });
fn(P, 'removeAttribute', function (n) { Y.removeAttr(this, String(n)); });
fn(P, 'hasAttribute', function (n) { return Y.getAttr(this, String(n)) !== null; });
fn(P, 'hasAttributes', function () { return Y.attrNames(this).length > 0; });
fn(P, 'getAttributeNames', function () { return Y.attrNames(this); });
fn(P, 'toggleAttribute', function (n, force) {
  const has = this.hasAttribute(n); const want = force === undefined ? !has : !!force;
  if (want && !has) this.setAttribute(n, ''); else if (!want && has) this.removeAttribute(n);
  return want;
});
// Узел атрибута: живой, value читает и пишет сам атрибут.
function attrNode(el, n) {
  n = String(n).toLowerCase();
  const a = { name: n, localName: n, nodeName: n, nodeType: 2, ownerElement: el, specified: true };
  Object.defineProperty(a, 'value', { get() { const v = Y.getAttr(el, n); return v === null ? '' : v; }, set(v) { Y.setAttr(el, n, String(v)); }, enumerable: true });
  Object.defineProperty(a, 'nodeValue', { get() { return a.value; }, set(v) { a.value = v; } });
  return a;
}
fn(P, 'getAttributeNode', function (n) { return Y.getAttr(this, String(n)) === null ? null : attrNode(this, n); });
fn(P, 'setAttributeNode', function (a) { if (a) Y.setAttr(this, String(a.name), String(a.value === undefined ? '' : a.value)); return null; });
fn(P, 'removeAttributeNode', function (a) { if (a) Y.removeAttr(this, String(a.name)); return a; });
fn(P, 'getAttributeNS', function (ns, n) { return this.getAttribute(n); });
fn(P, 'setAttributeNS', function (ns, n, v) { this.setAttribute(n, v); });
fn(P, 'removeAttributeNS', function (ns, n) { this.removeAttribute(n); });
def(P, 'attributes', function () {
  const el = this; const names = Y.attrNames(el);
  const a = names.map(n => ({ name: n, localName: n, value: Y.getAttr(el, n), nodeName: n, specified: true }));
  a.getNamedItem = n => a.find(x => x.name === String(n).toLowerCase()) || null;
  a.item = i => a[i] || null;
  return a;
});
// У document, текста и фрагмента атрибутов нет: там это обычные свойства
// (MooTools кладёт document.id = function).
function own(o, name, v) { Object.defineProperty(o, name, { value: v, writable: true, configurable: true, enumerable: true }); }
function reflect(name, attr, bool) {
  attr = attr || name.toLowerCase();
  if (bool) def(P, name, function () { return Y.type(this) === 1 ? Y.getAttr(this, attr) !== null : undefined; }, function (v) { if (Y.type(this) !== 1) own(this, name, v); else if (v) Y.setAttr(this, attr, ''); else Y.removeAttr(this, attr); });
  else def(P, name, function () { if (Y.type(this) !== 1) return undefined; const v = Y.getAttr(this, attr); return v === null ? '' : v; }, function (v) { if (Y.type(this) !== 1) own(this, name, v); else Y.setAttr(this, attr, String(v)); });
}
['id', 'title', 'lang', 'dir', 'name', 'alt', 'rel', 'target', 'placeholder', 'role', 'accept', 'autocomplete', 'download', 'enctype', 'width', 'height', 'min', 'max', 'step', 'pattern', 'for', 'label', 'charset', 'media', 'sizes', 'srcset', 'crossOrigin', 'referrerPolicy', 'integrity', 'loading', 'decoding', 'colSpan', 'rowSpan', 'tabIndex', 'accessKey', 'slot', 'translate', 'inputMode', 'enterKeyHint'].forEach(n => reflect(n));
reflect('className', 'class');
reflect('htmlFor', 'for');
['hidden', 'disabled', 'readOnly', 'required', 'multiple', 'autofocus', 'async', 'defer', 'noValidate', 'open', 'selected', 'draggable', 'contentEditable', 'spellcheck'].forEach(n => reflect(n, n.toLowerCase(), true));
['href', 'src', 'action', 'cite', 'poster', 'formAction'].forEach(n => def(P, n, function () {
  const v = Y.getAttr(this, n.toLowerCase()); return v === null ? '' : Y.resolve(v);
}, function (v) { Y.setAttr(this, n.toLowerCase(), String(v)); }));
def(P, 'method', function () { return (Y.getAttr(this, 'method') || 'get').toLowerCase(); }, function (v) { Y.setAttr(this, 'method', String(v)); });
def(P, 'type', function () {
  const t = Y.getAttr(this, 'type'); const tag = Y.tag(this);
  if (tag === 'INPUT') return (t || 'text').toLowerCase();
  if (tag === 'BUTTON') return (t || 'submit').toLowerCase();
  if (tag === 'SELECT') return Y.getAttr(this, 'multiple') !== null ? 'select-multiple' : 'select-one';
  return t || '';
}, function (v) { Y.setAttr(this, 'type', String(v)); });
def(P, 'value', function () {
  const tag = Y.tag(this);
  if (tag === 'INPUT' || tag === 'TEXTAREA') return Y.value(this);
  if (tag === 'SELECT') { const o = this.options[Y.selIndex(this)]; return o ? o.value : ''; }
  if (tag === 'OPTION') { const v = Y.getAttr(this, 'value'); return v === null ? Y.text(this).trim() : v; }
  const v = Y.getAttr(this, 'value'); return v === null ? '' : v;
}, function (v) {
  const tag = Y.tag(this); v = v === null || v === undefined ? '' : String(v);
  if (tag === 'INPUT' || tag === 'TEXTAREA') Y.setValue(this, v);
  else if (tag === 'SELECT') { const i = this.options.findIndex(o => o.value === v); Y.setSelIndex(this, i); }
  else Y.setAttr(this, 'value', v);
});
def(P, 'defaultValue', function () { const v = Y.getAttr(this, 'value'); return v === null ? '' : v; }, function (v) { Y.setAttr(this, 'value', String(v)); });
def(P, 'checked', function () { return Y.checked(this); }, function (v) { Y.setChecked(this, !!v); });
def(P, 'defaultChecked', function () { return Y.getAttr(this, 'checked') !== null; });
def(P, 'selectedIndex', function () { return Y.selIndex(this); }, function (v) { Y.setSelIndex(this, v | 0); });
def(P, 'options', function () { return Y.query(this, 'option', true); });
def(P, 'selectedOptions', function () { const o = this.options[Y.selIndex(this)]; return o ? [o] : []; });
def(P, 'form', function () { return this.closest('form'); });
def(P, 'elements', function () { return Y.query(this, 'input, select, textarea, button', true); });
def(P, 'labels', function () { return this.id ? Y.query(document, 'label[for="' + this.id + '"]', true) : []; });
def(P, 'text', function () { return Y.text(this); }, function (v) { this.textContent = v; });
def(P, 'rows', function () { return Y.query(this, 'tr', true); });
def(P, 'cells', function () { return Y.query(this, 'td, th', true); });
def(P, 'files', function () { return []; });
def(P, 'validity', function () { return { valid: true, valueMissing: false }; });
def(P, 'validationMessage', function () { return ''; });
def(P, 'isContentEditable', function () { return false; });
def(P, 'naturalWidth', function () { return Y.rect(this)[2]; });
def(P, 'naturalHeight', function () { return Y.rect(this)[3]; });
def(P, 'complete', function () { return true; });
def(P, 'currentSrc', function () { return this.src; });
fn(P, 'checkValidity', function () { return true; });
fn(P, 'reportValidity', function () { return true; });
fn(P, 'setCustomValidity', function () {});
fn(P, 'select', function () {});
fn(P, 'setSelectionRange', function () {});
fn(P, 'submit', function () { Y.submit(this); });
fn(P, 'requestSubmit', function () { if (!Y.dispatch(this, { type: 'submit' })) Y.submit(this); });
fn(P, 'reset', function () { for (const e of this.elements) if (e.value !== undefined) e.value = e.defaultValue; });
fn(P, 'focus', function () { if (document.activeElement !== this) { const old = document.activeElement; G.__active = this; if (old && old !== document.body) Y.dispatch(old, { type: 'blur' }); Y.dispatch(this, { type: 'focus' }); } Y.focus(this); });
fn(P, 'blur', function () { if (G.__active === this) { G.__active = null; Y.dispatch(this, { type: 'blur' }); } });
fn(P, 'click', function () {
  if (Y.dispatch(this, { type: 'click' })) return;
  const tag = Y.tag(this), t = this.type;
  if (tag === 'A' && this.href) location.href = this.href;
  else if (tag === 'INPUT' && (t === 'checkbox')) this.checked = !this.checked;
  else if (tag === 'INPUT' && t === 'radio') this.checked = true;
  else if ((tag === 'BUTTON' || tag === 'INPUT') && t === 'submit' && this.form) this.form.requestSubmit();
});
fn(P, 'animate', function () { return { finished: Promise.resolve(), cancel() {}, play() {}, pause() {}, onfinish: null }; });
fn(P, 'getAnimations', function () { return []; });
fn(P, 'attachShadow', function () { return this; });
fn(P, 'scrollIntoView', function () { const r = Y.rect(this); Y.scrollTo(r[1] + Y.viewport()[2]); });
fn(P, 'scrollTo', function () {});
fn(P, 'scrollBy', function () {});
fn(P, 'scroll', function () {});
fn(P, 'play', function () { return Promise.resolve(); });
fn(P, 'pause', function () {});
fn(P, 'load', function () {});
fn(P, 'canPlayType', function () { return ''; });
fn(P, 'getContext', function () { return null; });
fn(P, 'toDataURL', function () { return 'data:,'; });
fn(P, 'setPointerCapture', function () {});
fn(P, 'releasePointerCapture', function () {});
fn(P, 'hasPointerCapture', function () { return false; });
fn(P, 'requestFullscreen', function () { return Promise.reject(new Error('нет')); });

fn(P, 'querySelector', function (s) { return Y.query(this, String(s), false); });
fn(P, 'querySelectorAll', function (s) { const r = Y.query(this, String(s), true); r.item = i => r[i] || null; return r; });
fn(P, 'getElementsByTagName', function (t) { return Y.query(this, t === '*' ? '*' : String(t), true); });
fn(P, 'getElementsByClassName', function (c) { const s = String(c).trim().split(/\s+/).filter(Boolean).map(x => '.' + x).join(''); return s ? Y.query(this, s, true) : []; });
fn(P, 'getElementsByName', function (n) { return Y.query(this, '[name="' + n + '"]', true); });
fn(P, 'matches', function (s) { return Y.matches(this, String(s)); });
fn(P, 'webkitMatchesSelector', function (s) { return Y.matches(this, String(s)); });
fn(P, 'closest', function (s) { for (let n = this; n && Y.type(n) === 1; n = Y.parent(n)) if (Y.matches(n, String(s))) return n; return null; });

fn(P, 'getBoundingClientRect', function () {
  const r = Y.rect(this);
  return { x: r[0], y: r[1], left: r[0], top: r[1], width: r[2], height: r[3], right: r[0] + r[2], bottom: r[1] + r[3], toJSON() { return this; } };
});
fn(P, 'getClientRects', function () { const r = this.getBoundingClientRect(); return r.width || r.height ? [r] : []; });
def(P, 'offsetWidth', function () { return Y.rect(this)[2]; });
def(P, 'offsetHeight', function () { return Y.rect(this)[3]; });
def(P, 'offsetLeft', function () { return Y.rect(this)[0]; });
def(P, 'offsetTop', function () { return Y.rect(this)[1] + Y.viewport()[2]; });
def(P, 'offsetParent', function () { return document.body; });
def(P, 'clientWidth', function () { return this === document.documentElement ? Y.viewport()[0] : Y.rect(this)[2]; });
def(P, 'clientHeight', function () { return this === document.documentElement ? Y.viewport()[1] : Y.rect(this)[3]; });
def(P, 'clientLeft', function () { return 0; });
def(P, 'clientTop', function () { return 0; });
def(P, 'scrollWidth', function () { return Y.rect(this)[2]; });
def(P, 'scrollHeight', function () { return Y.rect(this)[3]; });
def(P, 'scrollTop', function () { return this === document.documentElement || this === document.body ? Y.viewport()[2] : 0; }, function (v) { if (this === document.documentElement || this === document.body) Y.scrollTo(v | 0); });
def(P, 'scrollLeft', function () { return 0; }, function () {});

// classList, dataset, style.
class TokenList {
  constructor(el, attr) { this._el = el; this._attr = attr; }
  _get() { const v = Y.getAttr(this._el, this._attr); return v ? v.trim().split(/\s+/).filter(Boolean) : []; }
  _set(a) { Y.setAttr(this._el, this._attr, a.join(' ')); }
  get length() { return this._get().length; }
  get value() { return this._get().join(' '); }
  set value(v) { Y.setAttr(this._el, this._attr, String(v)); }
  item(i) { return this._get()[i] || null; }
  contains(c) { return this._get().includes(String(c)); }
  add(...c) { const a = this._get(); let ch = false; for (const x of c) if (!a.includes(String(x))) { a.push(String(x)); ch = true; } if (ch) this._set(a); }
  remove(...c) { const a = this._get(); const b = a.filter(x => !c.map(String).includes(x)); if (b.length !== a.length) this._set(b); }
  toggle(c, force) { const has = this.contains(c); const want = force === undefined ? !has : !!force; if (want && !has) this.add(c); else if (!want && has) this.remove(c); return want; }
  replace(o, n) { const a = this._get(); const i = a.indexOf(String(o)); if (i < 0) return false; a[i] = String(n); this._set(a); return true; }
  supports() { return true; }
  forEach(f, t) { this._get().forEach(f, t); }
  entries() { return this._get().entries(); }
  keys() { return this._get().keys(); }
  values() { return this._get().values(); }
  [Symbol.iterator]() { return this._get()[Symbol.iterator](); }
  toString() { return this.value; }
}
def(P, 'classList', function () { return new TokenList(this, 'class'); });
def(P, 'relList', function () { return new TokenList(this, 'rel'); });
def(P, 'dataset', function () {
  const el = this;
  const key = p => 'data-' + String(p).replace(/[A-Z]/g, m => '-' + m.toLowerCase());
  return new Proxy({}, {
    get(t, p) { if (typeof p !== 'string') return undefined; const v = Y.getAttr(el, key(p)); return v === null ? undefined : v; },
    set(t, p, v) { Y.setAttr(el, key(p), String(v)); return true; },
    deleteProperty(t, p) { Y.removeAttr(el, key(p)); return true; },
    has(t, p) { return Y.getAttr(el, key(p)) !== null; },
    ownKeys() { return Y.attrNames(el).filter(n => n.startsWith('data-')).map(n => n.slice(5).replace(/-([a-z])/g, (m, c) => c.toUpperCase())); },
    getOwnPropertyDescriptor(t, p) { const v = Y.getAttr(el, key(p)); return v === null ? undefined : { value: v, enumerable: true, configurable: true, writable: true }; },
  });
});
function cssName(p) { return p.startsWith('--') ? p : p.replace(/[A-Z]/g, m => '-' + m.toLowerCase()).replace(/^(webkit|moz|ms)-/, '-$1-'); }
function parseStyle(s) {
  const m = new Map();
  for (const part of (s || '').split(';')) {
    const i = part.indexOf(':'); if (i < 0) continue;
    const k = part.slice(0, i).trim().toLowerCase(), v = part.slice(i + 1).trim();
    if (k) m.set(k, v);
  }
  return m;
}
function styleObj(el) {
  const get = () => parseStyle(Y.getAttr(el, 'style'));
  const put = m => { let s = ''; for (const [k, v] of m) if (v !== '') s += k + ': ' + v + '; '; if (s) Y.setAttr(el, 'style', s.trim()); else Y.removeAttr(el, 'style'); };
  const api = {
    getPropertyValue(p) { return get().get(String(p).toLowerCase()) || ''; },
    setProperty(p, v, pr) { const m = get(); p = String(p).toLowerCase(); if (v === null || v === undefined || v === '') m.delete(p); else m.set(p, String(v) + (pr === 'important' ? ' !important' : '')); put(m); },
    removeProperty(p) { const m = get(); const old = m.get(String(p).toLowerCase()) || ''; m.delete(String(p).toLowerCase()); put(m); return old; },
    getPropertyPriority() { return ''; },
    item(i) { return Array.from(get().keys())[i] || ''; },
  };
  return new Proxy(api, {
    get(t, p) {
      if (p in api) return api[p];
      if (p === 'cssText') return Y.getAttr(el, 'style') || '';
      if (p === 'length') return get().size;
      if (typeof p !== 'string') return undefined;
      return get().get(cssName(p)) || '';
    },
    set(t, p, v) {
      if (p === 'cssText') { if (v) Y.setAttr(el, 'style', String(v)); else Y.removeAttr(el, 'style'); return true; }
      if (typeof p !== 'string') return true;
      api.setProperty(cssName(p), v === null || v === undefined ? '' : String(v));
      return true;
    },
  });
}
def(P, 'style', function () { return styleObj(this); }, function (v) { if (v) Y.setAttr(this, 'style', String(v)); else Y.removeAttr(this, 'style'); });
// Посчитанный стиль: каскад из движка (Y.cs), а то, что движок не хранит
// (opacity, transform...), - из инлайн-стиля.
G.getComputedStyle = function (el) {
  const own = el && el.nodeType === 1 ? styleObj(el) : null;
  const cs = (el && el.nodeType === 1 && Y.cs(el)) || {};
  const val = q => {
    q = cssName(String(q)).toLowerCase();
    if (q in cs) return cs[q];
    const v = own ? own.getPropertyValue(q) : '';
    if (v) return v;
    if (q === 'opacity') return '1';
    if (q === 'transform') return 'none';
    if (q.startsWith('border-') && q.endsWith('-style')) { const w = cs[q.replace('-style', '-width')]; return w && w !== '0px' ? 'solid' : 'none'; }
    if (q === 'margin') return [cs['margin-top'], cs['margin-right'], cs['margin-bottom'], cs['margin-left']].join(' ');
    if (q === 'padding') return [cs['padding-top'], cs['padding-right'], cs['padding-bottom'], cs['padding-left']].join(' ');
    return '';
  };
  const api = { getPropertyValue: val, getPropertyPriority: () => '', item: i => Object.keys(cs)[i] || '' };
  return new Proxy(api, { get(t, p) {
    if (p in api) return api[p];
    if (p === 'length') return Object.keys(cs).length;
    if (p === 'cssText') return own ? own.cssText : '';
    if (typeof p !== 'string') return undefined;
    return val(p);
  }, set() { return true; } });
};

// Обработчики onclick="..." из атрибутов.
const ON = ['click', 'dblclick', 'mousedown', 'mouseup', 'mouseover', 'mouseout', 'mouseenter', 'mouseleave', 'mousemove', 'keydown', 'keyup', 'keypress', 'input', 'change', 'submit', 'reset', 'focus', 'blur', 'load', 'error', 'scroll', 'resize', 'select', 'contextmenu', 'wheel', 'touchstart', 'touchend', 'pointerdown', 'pointerup', 'animationend', 'transitionend', 'toggle'];
for (const t of ON) {
  const k = 'on' + t, store = '__on' + t;
  def(P, k, function () {
    if (this[store] !== undefined) return this[store];
    const code = Y.getAttr(this, k);
    if (code === null) return null;
    try { const f = new Function('event', code); Object.defineProperty(this, store, { value: f, writable: true }); return f; } catch (e) { reportError(e); return null; }
  }, function (v) { Object.defineProperty(this, store, { value: typeof v === 'function' ? v : null, writable: true, configurable: true }); });
}
fn(P, 'toString', function () { const t = Y.type(this); return t === 1 ? '[object HTML' + Y.tag(this).charAt(0) + Y.tag(this).slice(1).toLowerCase() + 'Element]' : t === 3 ? '[object Text]' : '[object HTMLDocument]'; });

// Конструкторы для instanceof.
const proto = Object.getPrototypeOf(document_root());
function document_root() { return Y.root(); }
function ctor(name) {
  const f = function () { throw new TypeError('Illegal constructor'); };
  Object.defineProperty(f, 'name', { value: name });
  f.prototype = P;
  return f;
}
['Node', 'Element', 'HTMLElement', 'Text', 'CharacterData', 'Document', 'HTMLDocument', 'DocumentFragment', 'EventTarget', 'SVGElement', 'Comment',
  'HTMLAnchorElement', 'HTMLButtonElement', 'HTMLCanvasElement', 'HTMLDivElement', 'HTMLFormElement', 'HTMLIFrameElement', 'HTMLImageElement',
  'HTMLInputElement', 'HTMLLIElement', 'HTMLLinkElement', 'HTMLMediaElement', 'HTMLVideoElement', 'HTMLAudioElement', 'HTMLOptionElement',
  'HTMLScriptElement', 'HTMLSelectElement', 'HTMLSpanElement', 'HTMLStyleElement', 'HTMLTableElement', 'HTMLTemplateElement',
  'HTMLTextAreaElement', 'HTMLUnknownElement', 'HTMLBodyElement', 'HTMLHeadElement', 'HTMLHtmlElement', 'HTMLParagraphElement'].forEach(n => { G[n] = ctor(n); });
G.Text = function (s) { return Y.createText(s === undefined ? '' : String(s)); };
G.Text.prototype = P;
G.DocumentFragment = function () { return Y.createFragment(); };
G.DocumentFragment.prototype = P;
G.Image = function (w, h) { const i = Y.create('img'); if (w) i.width = w; if (h) i.height = h; return i; };
G.Option = function (t, v) { const o = Y.create('option'); if (t !== undefined) o.textContent = t; if (v !== undefined) o.value = v; return o; };
G.Event = Event; G.CustomEvent = CustomEvent; G.UIEvent = UIEvent; G.MouseEvent = MouseEvent; G.PointerEvent = PointerEvent;
G.KeyboardEvent = KeyboardEvent; G.FocusEvent = FocusEvent; G.InputEvent = InputEvent; G.SubmitEvent = SubmitEvent;
G.ErrorEvent = ErrorEvent; G.MessageEvent = MessageEvent; G.PopStateEvent = PopStateEvent;
G.EventTarget = function () {}; Object.assign(G.EventTarget.prototype, ET);

// ---- document ----
const document = Y.root();
G.document = document;
def(document, 'documentElement', () => Y.query(document, 'html', false));
def(document, 'head', () => Y.query(document, 'head', false));
def(document, 'body', () => Y.query(document, 'body', false));
def(document, 'title', () => Y.title(), v => Y.setTitle(String(v)));
def(document, 'URL', () => Y.url());
def(document, 'documentURI', () => Y.url());
def(document, 'baseURI', () => Y.resolve('.'));
def(document, 'domain', () => location.hostname);
def(document, 'referrer', () => '');
def(document, 'characterSet', () => 'UTF-8');
def(document, 'charset', () => 'UTF-8');
def(document, 'contentType', () => 'text/html');
def(document, 'compatMode', () => 'CSS1Compat');
def(document, 'readyState', () => G.__ready || 'loading');
def(document, 'visibilityState', () => 'visible');
def(document, 'hidden', () => false);
def(document, 'activeElement', () => G.__active || document.body);
def(document, 'defaultView', () => G);
def(document, 'cookie', () => Y.cookie(), v => Y.setCookie(String(v)));
def(document, 'forms', () => Y.query(document, 'form', true));
def(document, 'images', () => Y.query(document, 'img', true));
def(document, 'links', () => Y.query(document, 'a[href]', true));
def(document, 'scripts', () => Y.query(document, 'script', true));
def(document, 'currentScript', () => G.__currentScript || null);
def(document, 'fonts', () => ({ ready: Promise.resolve(), load: () => Promise.resolve([]), check: () => true, addEventListener() {} }));
def(document, 'scrollingElement', () => document.documentElement);
fn(document, 'getElementById', id => Y.byId(String(id)));
fn(document, 'createElement', t => Y.create(String(t)));
fn(document, 'createElementNS', (ns, t) => Y.create(String(t)));
fn(document, 'createTextNode', s => Y.createText(String(s)));
fn(document, 'createComment', () => Y.createText(''));
fn(document, 'createAttribute', n => { const a = { name: String(n).toLowerCase(), nodeType: 2, value: '' }; return a; });
fn(document, 'createDocumentFragment', () => Y.createFragment());
fn(document, 'createEvent', () => new Event(''));
fn(document, 'importNode', (n, deep) => Y.clone(n, !!deep));
fn(document, 'adoptNode', n => n);
fn(document, 'hasFocus', () => true);
fn(document, 'write', (...a) => Y.write(a.join('')));
fn(document, 'writeln', (...a) => Y.write(a.join('') + '\n'));
fn(document, 'open', () => document);
fn(document, 'close', () => {});
fn(document, 'execCommand', () => false);
fn(document, 'createRange', () => ({ setStart() {}, setEnd() {}, selectNodeContents() {}, collapse() {}, getBoundingClientRect: () => ({ x: 0, y: 0, width: 0, height: 0, top: 0, left: 0, right: 0, bottom: 0 }), createContextualFragment: h => Y.parse(String(h)) }));
fn(document, 'createTreeWalker', (root) => { const all = Y.query(root, '*', true); let i = -1; return { currentNode: root, nextNode() { i++; this.currentNode = all[i] || null; return this.currentNode; } }; });
fn(document, 'elementFromPoint', () => document.body);
fn(document, 'getSelection', () => ({ toString: () => '', removeAllRanges() {}, addRange() {}, rangeCount: 0 }));
Event.prototype.initEvent = function (t, b, c) { this.type = t; this.bubbles = !!b; this.cancelable = !!c; };
function makeDoc() {
  const html = Y.create('html'), head = Y.create('head'), body = Y.create('body');
  Y.insert(html, head, null); Y.insert(html, body, null);
  const d = {
    documentElement: html, head, body, nodeType: 9,
    createElement: t => Y.create(String(t)), createElementNS: (ns, t) => Y.create(String(t)),
    createTextNode: s => Y.createText(String(s)), createDocumentFragment: () => Y.createFragment(),
    createComment: () => Y.createText(''),
    getElementById: id => Y.query(html, '#' + id, false), querySelector: s => Y.query(html, s, false), querySelectorAll: s => Y.query(html, s, true),
    getElementsByTagName: t => Y.query(html, t, true),
    importNode: (n, deep) => Y.clone(n, !!deep), adoptNode: n => n,
  };
  d.implementation = document.implementation;
  return d;
}
document.implementation = { createHTMLDocument: makeDoc, createDocument: makeDoc, hasFeature: () => true, createDocumentType: () => null };
G.DOMParser = class { parseFromString(s) { const d = makeDoc(); const f = Y.parse(String(s)); if (f) Y.insert(d.body, f, null); return d; } };

// ---- window ----
G.window = G; G.self = G; G.top = G; G.parent = G; G.frames = G; G.opener = null; G.frameElement = null; G.length = 0;
for (const k in ET) G[k] = ET[k];
def(G, 'innerWidth', () => Y.viewport()[0]);
def(G, 'innerHeight', () => Y.viewport()[1]);
def(G, 'outerWidth', () => Y.viewport()[0]);
def(G, 'outerHeight', () => Y.viewport()[1]);
def(G, 'scrollX', () => 0); def(G, 'pageXOffset', () => 0);
def(G, 'scrollY', () => Y.viewport()[2]); def(G, 'pageYOffset', () => Y.viewport()[2]);
G.devicePixelRatio = 1;
G.screen = { width: 1920, height: 1080, availWidth: 1920, availHeight: 1040, colorDepth: 24, pixelDepth: 24, orientation: { type: 'landscape-primary', angle: 0, addEventListener() {} } };
G.scrollTo = (x, y) => { if (typeof x === 'object' && x) y = x.top; Y.scrollTo((y | 0)); };
G.scroll = G.scrollTo;
G.scrollBy = (x, y) => { if (typeof x === 'object' && x) y = x.top; Y.scrollTo(Y.viewport()[2] + (y | 0)); };
G.alert = m => Y.alert(String(m));
G.confirm = () => true;
G.prompt = () => null;
G.print = () => {};
G.focus = () => {}; G.blur = () => {}; G.stop = () => {};
G.open = u => { Y.open(String(u || '')); return null; };
G.close = () => {};
G.postMessage = (data) => { setTimeout(() => dispatchTo(G, new MessageEvent('message', { data })), 0); };
G.matchMedia = q => {
  q = String(q); const w = Y.viewport()[0];
  let m = true;
  const re = /\((min|max)-width:\s*([\d.]+)px\)/g; let r;
  while ((r = re.exec(q))) { const v = parseFloat(r[2]); if (r[1] === 'min' ? w < v : w > v) m = false; }
  if (/prefers-color-scheme:\s*dark/.test(q) || /prefers-reduced-motion:\s*reduce/.test(q) || /\bprint\b/.test(q) || /hover:\s*none/.test(q) || /pointer:\s*coarse/.test(q)) m = false;
  return { matches: m, media: q, onchange: null, addListener() {}, removeListener() {}, addEventListener() {}, removeEventListener() {}, dispatchEvent() { return true; } };
};
G.getSelection = document.getSelection;
G.requestIdleCallback = cb => setTimeout(() => cb({ didTimeout: false, timeRemaining: () => 10 }), 1);
G.cancelIdleCallback = id => clearTimeout(id);
G.reportError = reportError;
G.structuredClone = v => v === undefined ? undefined : JSON.parse(JSON.stringify(v));
G.queueMicrotask = f => Promise.resolve().then(f);
G.isSecureContext = true;
G.crossOriginIsolated = false;
G.origin = '';
G.name = '';
G.status = '';
G.CSS = { supports: () => false, escape: s => String(s).replace(/([^\w-])/g, '\\$1') };
G.performance = { now: () => Y.now() - T0, timeOrigin: Date.now(), mark() {}, measure() {}, getEntriesByType: () => [], getEntriesByName: () => [], clearMarks() {}, clearMeasures() {} };
const T0 = Y.now();
G.console = {};
['log', 'info', 'debug', 'trace', 'dir', 'table'].forEach(k => G.console[k] = (...a) => Y.log(0, a.map(fmt).join(' ')));
G.console.warn = (...a) => Y.log(1, a.map(fmt).join(' '));
G.console.error = (...a) => Y.log(2, a.map(fmt).join(' '));
G.console.assert = (c, ...a) => { if (!c) Y.log(2, 'assert: ' + a.map(fmt).join(' ')); };
['group', 'groupCollapsed', 'groupEnd', 'time', 'timeEnd', 'timeLog', 'count', 'countReset', 'clear'].forEach(k => G.console[k] = () => {});
function fmt(v) { if (typeof v === 'string') return v; try { return v && v.nodeType ? '<' + v.nodeName.toLowerCase() + '>' : JSON.stringify(v); } catch (e) { return String(v); } }

G.navigator = {
  userAgent: Y.ua(), appName: 'Netscape', appVersion: '5.0', platform: 'Linux x86_64',
  language: 'ru-RU', languages: ['ru-RU', 'ru', 'en'], onLine: true, cookieEnabled: true, hardwareConcurrency: 4, maxTouchPoints: 0,
  vendor: '', product: 'Gecko', doNotTrack: '1', webdriver: false, pdfViewerEnabled: false,
  clipboard: { writeText: () => Promise.resolve(), readText: () => Promise.resolve('') },
  sendBeacon: () => true, vibrate: () => false, javaEnabled: () => false,
  serviceWorker: undefined, mediaDevices: undefined, geolocation: undefined,
  userAgentData: undefined, connection: { effectiveType: '4g', saveData: false, addEventListener() {} },
  permissions: { query: () => Promise.resolve({ state: 'denied', addEventListener() {} }) },
};

// ---- location и history ----
function parseUrl(u) {
  const m = /^([a-z][a-z0-9+.-]*:)(?:\/\/(?:([^@/?#]*)@)?([^/?#:]*)(?::(\d+))?)?([^?#]*)(\?[^#]*)?(#.*)?$/i.exec(u) || [];
  return { protocol: (m[1] || '').toLowerCase(), hostname: m[3] || '', port: m[4] || '', pathname: m[5] || '/', search: m[6] && m[6] !== '?' ? m[6] : '', hash: m[7] && m[7] !== '#' ? m[7] : '' };
}
class URL {
  constructor(u, base) {
    u = String(u);
    let abs = u;
    if (!/^[a-z][a-z0-9+.-]*:/i.test(u)) {
      if (base === undefined) throw new TypeError('Invalid URL: ' + u);
      const b = new URL(String(base));
      if (u.startsWith('//')) abs = b.protocol + u;
      else if (u.startsWith('/')) abs = b.origin + u;
      else if (u.startsWith('?')) abs = b.origin + b.pathname + u;
      else if (u.startsWith('#')) abs = b.origin + b.pathname + b.search + u;
      else { const dir = b.pathname.replace(/[^/]*$/, ''); abs = b.origin + dir + u; }
      abs = abs.replace(/\/\.\//g, '/');
      while (/\/[^/]+\/\.\.\//.test(abs)) abs = abs.replace(/\/[^/]+\/\.\.\//, '/');
    }
    const p = parseUrl(abs);
    if (!p.protocol) throw new TypeError('Invalid URL: ' + u);
    Object.assign(this, p);
    this.username = ''; this.password = '';
    this.searchParams = new URLSearchParams(this.search);
    this.searchParams._url = this;
  }
  get host() { return this.hostname + (this.port ? ':' + this.port : ''); }
  get origin() { return this.protocol + '//' + this.host; }
  get href() { const s = this.searchParams && this.searchParams.toString(); return this.origin + this.pathname + (s ? '?' + s : '') + this.hash; }
  set href(v) { const n = new URL(v); Object.assign(this, n); }
  toString() { return this.href; }
  toJSON() { return this.href; }
  static createObjectURL() { return 'blob:yvak'; }
  static revokeObjectURL() {}
  static canParse(u, b) { try { new URL(u, b); return true; } catch (e) { return false; } }
}
class URLSearchParams {
  constructor(init) {
    this._p = [];
    if (typeof init === 'string') {
      for (const part of init.replace(/^\?/, '').split('&')) {
        if (!part) continue;
        const i = part.indexOf('=');
        const dec = s => { try { return decodeURIComponent(s.replace(/\+/g, ' ')); } catch (e) { return s; } };
        this._p.push(i < 0 ? [dec(part), ''] : [dec(part.slice(0, i)), dec(part.slice(i + 1))]);
      }
    } else if (Array.isArray(init)) for (const [k, v] of init) this._p.push([String(k), String(v)]);
    else if (init && typeof init === 'object') for (const k of Object.keys(init)) this._p.push([k, String(init[k])]);
  }
  get(k) { const e = this._p.find(x => x[0] === k); return e ? e[1] : null; }
  getAll(k) { return this._p.filter(x => x[0] === k).map(x => x[1]); }
  has(k) { return this._p.some(x => x[0] === k); }
  set(k, v) { const i = this._p.findIndex(x => x[0] === k); if (i < 0) this._p.push([k, String(v)]); else { this._p[i][1] = String(v); this._p = this._p.filter((x, j) => x[0] !== k || j === i); } }
  append(k, v) { this._p.push([String(k), String(v)]); }
  delete(k) { this._p = this._p.filter(x => x[0] !== k); }
  forEach(f) { this._p.forEach(([k, v]) => f(v, k, this)); }
  keys() { return this._p.map(x => x[0])[Symbol.iterator](); }
  values() { return this._p.map(x => x[1])[Symbol.iterator](); }
  entries() { return this._p.map(x => [x[0], x[1]])[Symbol.iterator](); }
  [Symbol.iterator]() { return this.entries(); }
  get size() { return this._p.length; }
  sort() { this._p.sort((a, b) => a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0); }
  toString() { return this._p.map(([k, v]) => encodeURIComponent(k) + '=' + encodeURIComponent(v).replace(/%20/g, '+')).join('&'); }
}
G.URL = URL; G.URLSearchParams = URLSearchParams;
G.webkitURL = URL;
const location = {
  get href() { return Y.url(); }, set href(v) { Y.nav(String(v), false); },
  get protocol() { return new URL(Y.url()).protocol; }, get host() { return new URL(Y.url()).host; },
  get hostname() { return new URL(Y.url()).hostname; }, get port() { return new URL(Y.url()).port; },
  get pathname() { return new URL(Y.url()).pathname; }, set pathname(v) { const u = new URL(Y.url()); u.pathname = v; Y.nav(u.href, false); },
  get search() { return new URL(Y.url()).search; }, set search(v) { const u = new URL(Y.url()); Y.nav(u.origin + u.pathname + (String(v).startsWith('?') ? v : '?' + v), false); },
  get hash() { return new URL(Y.url()).hash; }, set hash(v) { const u = new URL(Y.url()); Y.pushUrl(u.origin + u.pathname + u.search + '#' + String(v).replace(/^#/, '')); },
  get origin() { return new URL(Y.url()).origin; },
  assign(u) { Y.nav(String(u), false); }, replace(u) { Y.nav(String(u), true); }, reload() { Y.nav(Y.url(), true); },
  toString() { return Y.url(); },
  ancestorOrigins: [],
};
G.location = location;
def(document, 'location', () => location, v => Y.nav(String(v), false));
let histState = null;
G.history = {
  length: 1, scrollRestoration: 'auto',
  get state() { return histState; },
  pushState(s, t, u) { histState = s === undefined ? null : s; if (u !== undefined && u !== null) Y.pushUrl(String(u)); },
  replaceState(s, t, u) { histState = s === undefined ? null : s; if (u !== undefined && u !== null) Y.pushUrl(String(u)); },
  back() {}, forward() {}, go() {},
};

// ---- таймеры ----
const timers = new Map();
let timerSeq = 1;
function addTimer(f, ms, args, rep) {
  const id = timerSeq++;
  timers.set(id, { f, args, rep, ms: Math.max(0, +ms || 0) });
  Y.timer(id, Math.max(0, +ms || 0));
  return id;
}
G.setTimeout = (f, ms, ...a) => addTimer(f, ms, a, false);
G.setInterval = (f, ms, ...a) => addTimer(f, Math.max(10, +ms || 0), a, true);
G.clearTimeout = G.clearInterval = id => { if (timers.delete(id)) Y.clearTimer(id); };
G.requestAnimationFrame = f => addTimer(() => f(Y.now() - T0), 16, [], false);
G.cancelAnimationFrame = G.clearTimeout;
Y.fireTimer = function (id) {
  const t = timers.get(id); if (!t) return;
  if (t.rep) Y.timer(id, t.ms); else timers.delete(id);
  try { if (typeof t.f === 'function') t.f(...t.args); else (0, eval)(String(t.f)); } catch (e) { reportError(e); }
};

// ---- сеть ----
const pending = new Map();
let httpSeq = 1;
class Headers {
  constructor(init) { this._h = new Map(); if (init) { if (init instanceof Headers) init.forEach((v, k) => this.set(k, v)); else if (Array.isArray(init)) init.forEach(([k, v]) => this.set(k, v)); else for (const k of Object.keys(init)) this.set(k, init[k]); } }
  get(k) { const v = this._h.get(String(k).toLowerCase()); return v === undefined ? null : v; }
  set(k, v) { this._h.set(String(k).toLowerCase(), String(v)); }
  append(k, v) { const o = this.get(k); this.set(k, o ? o + ', ' + v : v); }
  has(k) { return this._h.has(String(k).toLowerCase()); }
  delete(k) { this._h.delete(String(k).toLowerCase()); }
  forEach(f) { this._h.forEach((v, k) => f(v, k, this)); }
  entries() { return this._h.entries(); }
  keys() { return this._h.keys(); }
  values() { return this._h.values(); }
  [Symbol.iterator]() { return this._h.entries(); }
}
class Response {
  constructor(body, init) {
    init = init || {};
    this._body = body === undefined || body === null ? '' : String(body);
    this.status = init.status === undefined ? 200 : init.status;
    this.statusText = init.statusText || '';
    this.ok = this.status >= 200 && this.status < 300;
    this.headers = init.headers instanceof Headers ? init.headers : new Headers(init.headers);
    this.url = init.url || ''; this.redirected = false; this.type = 'basic'; this.bodyUsed = false;
    this._bytes = init._bytes || null;   // сырые байты ответа (ArrayBuffer)
  }
  _text() { return this._body === '' && this._bytes && this._bytes.byteLength ? Y.utf8(this._bytes) : this._body; }
  text() { this.bodyUsed = true; return Promise.resolve(this._text()); }
  json() { this.bodyUsed = true; return new Promise((ok, no) => { try { ok(JSON.parse(this._text())); } catch (e) { no(e); } }); }
  arrayBuffer() { if (this._bytes) { const b = this._bytes; if (this.bodyUsed) return Promise.resolve(b.slice(0)); this.bodyUsed = true; return Promise.resolve(b); } const s = this._body; const b = new Uint8Array(s.length); for (let i = 0; i < s.length; i++) b[i] = s.charCodeAt(i) & 255; return Promise.resolve(b.buffer); }
  blob() { const b = new Blob([this._bytes ? '' : this._body], { type: this.headers.get('content-type') || '' }); if (this._bytes) { b._bytes = this._bytes; b.size = this._bytes.byteLength; } return Promise.resolve(b); }
  clone() { return new Response(this._body, { status: this.status, headers: this.headers, url: this.url, _bytes: this._bytes }); }
  static json(v, i) { return new Response(JSON.stringify(v), i); }
  static error() { return new Response('', { status: 0 }); }
}
class Request { constructor(u, o) { o = o || {}; this.url = typeof u === 'string' ? u : u.url; this.method = (o.method || 'GET').toUpperCase(); this.headers = new Headers(o.headers); this.body = o.body; } }
class Blob {
  constructor(parts, o) { this._s = (parts || []).map(p => p instanceof ArrayBuffer || ArrayBuffer.isView(p) ? '' : String(p)).join(''); this.size = this._s.length; this.type = (o && o.type) || ''; this._bytes = null;
    const bin = (parts || []).find(p => p instanceof ArrayBuffer || ArrayBuffer.isView(p)); if (bin) { this._bytes = bin instanceof ArrayBuffer ? bin : bin.buffer; this.size = this._bytes.byteLength; } }
  text() { return Promise.resolve(this._bytes ? Y.utf8(this._bytes) : this._s); }
  arrayBuffer() { if (this._bytes) { const b = this._bytes; if (this.bodyUsed) return Promise.resolve(b.slice(0)); this.bodyUsed = true; return Promise.resolve(b); } return new Response(this._s).arrayBuffer(); }
}
class FormData {
  constructor(form) { this._p = []; if (form && form.elements) for (const e of form.elements) { const n = e.getAttribute('name'); if (!n || e.disabled) continue; const t = e.type; if ((t === 'checkbox' || t === 'radio') && !e.checked) continue; if (t === 'submit' || t === 'button' || t === 'file') continue; this._p.push([n, e.value]); } }
  append(k, v) { this._p.push([String(k), String(v)]); } set(k, v) { this.delete(k); this.append(k, v); }
  get(k) { const e = this._p.find(x => x[0] === k); return e ? e[1] : null; } getAll(k) { return this._p.filter(x => x[0] === k).map(x => x[1]); }
  has(k) { return this._p.some(x => x[0] === k); } delete(k) { this._p = this._p.filter(x => x[0] !== k); }
  entries() { return this._p[Symbol.iterator](); } [Symbol.iterator]() { return this.entries(); } forEach(f) { this._p.forEach(([k, v]) => f(v, k, this)); }
}
G.Headers = Headers; G.Response = Response; G.Request = Request; G.Blob = Blob; G.FormData = FormData;
G.File = Blob;
G.AbortController = class { constructor() { this.signal = { aborted: false, addEventListener() {}, removeEventListener() {}, throwIfAborted() {} }; } abort() { this.signal.aborted = true; } };
G.AbortSignal = { timeout: () => ({ aborted: false, addEventListener() {} }), abort: () => ({ aborted: true, addEventListener() {} }) };
function bodyOf(b) {
  if (b === undefined || b === null) return [null, null];
  if (b instanceof URLSearchParams) return [b.toString(), 'application/x-www-form-urlencoded'];
  if (b instanceof FormData) return [new URLSearchParams(b._p).toString(), 'application/x-www-form-urlencoded'];
  if (b instanceof Blob) return [b._s, b.type || null];
  return [String(b), 'text/plain;charset=UTF-8'];
}
function request(method, url, body, ctype, done, headers) {
  const id = httpSeq++;
  pending.set(id, done);
  Y.http(id, method, String(url), body, ctype, headers || []);
}
Y.httpDone = function (id, status, url, type, body, bytes) {
  const done = pending.get(id); if (!done) return;
  pending.delete(id);
  try { done(status, url, type, body, bytes); } catch (e) { reportError(e); }
};
G.fetch = function (input, opt) {
  opt = opt || {};
  const url = typeof input === 'string' || input instanceof URL ? String(input) : input.url;
  const method = (opt.method || (input && input.method) || 'GET').toUpperCase();
  const [body, ct0] = bodyOf(opt.body);
  const hdr = new Headers(opt.headers);
  const ct = hdr.get('content-type') || ct0;
  const extra = []; hdr.forEach((v, k) => { if (k !== 'content-type') extra.push([k, v]); });
  return new Promise((ok, no) => {
    request(method, url, body, ct, (status, final, type, text, bytes) => {
      if (!status) { no(new TypeError('Failed to fetch')); return; }
      ok(new Response(text, { status, url: final, headers: { 'content-type': type }, _bytes: bytes }));
    }, extra);
  });
};
class XMLHttpRequest {
  constructor() { this.readyState = 0; this.status = 0; this.statusText = ''; this.responseText = ''; this.response = ''; this.responseType = ''; this.responseURL = ''; this._h = {}; this.timeout = 0; this.withCredentials = false; this.upload = { addEventListener() {} }; this._type = ''; }
  open(m, u) { this._m = String(m).toUpperCase(); this._u = String(u); this.readyState = 1; }
  setRequestHeader(k, v) { this._h[String(k).toLowerCase()] = String(v); }
  getResponseHeader(k) { return String(k).toLowerCase() === 'content-type' ? this._type : null; }
  getAllResponseHeaders() { return this._type ? 'content-type: ' + this._type + '\r\n' : ''; }
  overrideMimeType() {}
  abort() { this._aborted = true; }
  send(b) {
    const [body, ct0] = bodyOf(b);
    const extra = Object.keys(this._h).filter(k => k !== 'content-type').map(k => [k, this._h[k]]);
    this.readyState = 1;
    request(this._m || 'GET', this._u, body, this._h['content-type'] || ct0, (status, final, type, text, bytes) => {
      if (this._aborted) return;
      this.status = status; this.statusText = status ? 'OK' : ''; this.responseURL = final; this._type = type;
      if (text === '' && bytes && bytes.byteLength && this.responseType !== 'arraybuffer' && this.responseType !== 'blob') text = Y.utf8(bytes);
      this.responseText = text;
      if (this.responseType === 'json') { try { this.response = JSON.parse(text); } catch (e) { this.response = null; } }
      else if (this.responseType === 'arraybuffer') this.response = bytes ? bytes.slice(0) : new ArrayBuffer(0);
      else if (this.responseType === 'blob') { const b = new Blob([], { type }); b._bytes = bytes; b.size = bytes ? bytes.byteLength : 0; this.response = b; }
      else this.response = text;
      this.readyState = 4;
      const fire = n => { const h = this['on' + n]; if (typeof h === 'function') { try { h.call(this, { type: n, target: this }); } catch (e) { reportError(e); } } dispatchTo(this, new Event(n)); };
      fire('readystatechange');
      fire(status ? 'load' : 'error');
      fire('loadend');
    }, extra);
  }
}
Object.assign(XMLHttpRequest.prototype, ET);
XMLHttpRequest.UNSENT = 0; XMLHttpRequest.OPENED = 1; XMLHttpRequest.HEADERS_RECEIVED = 2; XMLHttpRequest.LOADING = 3; XMLHttpRequest.DONE = 4;
G.XMLHttpRequest = XMLHttpRequest;

// ---- хранилище ----
function makeStorage(persist) {
  let data = {};
  if (persist) { try { data = JSON.parse(Y.storeLoad()) || {}; } catch (e) { data = {}; } }
  const save = () => { if (persist) Y.storeSave(JSON.stringify(data)); };
  const api = {
    getItem: k => Object.prototype.hasOwnProperty.call(data, k) ? data[k] : null,
    setItem: (k, v) => { data[String(k)] = String(v); save(); },
    removeItem: k => { delete data[k]; save(); },
    clear: () => { data = {}; save(); },
    key: i => Object.keys(data)[i] || null,
    get length() { return Object.keys(data).length; },
  };
  return new Proxy(api, {
    get(t, p) { return p in api ? api[p] : (typeof p === 'string' && Object.prototype.hasOwnProperty.call(data, p) ? data[p] : undefined); },
    set(t, p, v) { api.setItem(p, v); return true; },
    deleteProperty(t, p) { api.removeItem(p); return true; },
  });
}
G.localStorage = makeStorage(true);
G.sessionStorage = makeStorage(false);

// ---- наблюдатели (пустые, чтобы библиотеки не падали) ----
G.MutationObserver = class { constructor() {} observe() {} disconnect() {} takeRecords() { return []; } };
G.ResizeObserver = class { constructor() {} observe() {} unobserve() {} disconnect() {} };
G.IntersectionObserver = class { constructor(cb) { this._cb = cb; } observe(el) { const cb = this._cb; setTimeout(() => cb([{ target: el, isIntersecting: true, intersectionRatio: 1, boundingClientRect: el.getBoundingClientRect() }], this), 0); } unobserve() {} disconnect() {} takeRecords() { return []; } };
G.PerformanceObserver = class { observe() {} disconnect() {} };
PerformanceObserver.supportedEntryTypes = [];
G.customElements = { define() {}, get() { return undefined; }, whenDefined: () => Promise.resolve() };
G.TextEncoder = class { encode(s) { s = unescape(encodeURIComponent(String(s))); const b = new Uint8Array(s.length); for (let i = 0; i < s.length; i++) b[i] = s.charCodeAt(i); return b; } };
G.TextDecoder = class { decode(b) { if (!b) return ''; if (b instanceof ArrayBuffer) return Y.utf8(b); if (ArrayBuffer.isView(b)) return Y.utf8(b.buffer.slice(b.byteOffset, b.byteOffset + b.byteLength)); const a = new Uint8Array(b.buffer || b); let s = ''; for (let i = 0; i < a.length; i++) s += String.fromCharCode(a[i]); try { return decodeURIComponent(escape(s)); } catch (e) { return s; } } };
G.atob = s => { const c = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/'; s = String(s).replace(/[^A-Za-z0-9+/]/g, ''); let o = '', b = 0, n = 0; for (const ch of s) { b = (b << 6) | c.indexOf(ch); n += 6; if (n >= 8) { n -= 8; o += String.fromCharCode((b >> n) & 255); } } return o; };
G.btoa = s => { const c = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/'; s = String(s); let o = ''; for (let i = 0; i < s.length; i += 3) { const a = s.charCodeAt(i), b = s.charCodeAt(i + 1), d = s.charCodeAt(i + 2); o += c[a >> 2] + c[((a & 3) << 4) | (b >> 4 || 0)] + (i + 1 < s.length ? c[((b & 15) << 2) | (d >> 6 || 0)] : '=') + (i + 2 < s.length ? c[d & 63] : '='); } return o; };
G.crypto = { getRandomValues: a => { for (let i = 0; i < a.length; i++) a[i] = Math.floor(Math.random() * 256); return a; }, randomUUID: () => 'xxxxxxxx-xxxx-4xxx-yxxx-xxxxxxxxxxxx'.replace(/[xy]/g, c => { const r = Math.random() * 16 | 0; return (c === 'x' ? r : (r & 3 | 8)).toString(16); }) };
G.Worker = undefined;
G.WebSocket = undefined;

// ---- загрузка ----
Y.loaded = function () {
  G.__ready = 'interactive';
  dispatchTo(document, Object.assign(new Event('readystatechange'), {}));
  const ev = new Event('DOMContentLoaded'); ev.bubbles = true;
  dispatchTo(document, ev);
  G.__ready = 'complete';
  dispatchTo(document, new Event('readystatechange'));
  setTimeout(() => { dispatchTo(G, new Event('load')); dispatchTo(G, new Event('pageshow')); }, 0);
};
})();
