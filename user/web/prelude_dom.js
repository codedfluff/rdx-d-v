// web/prelude_dom.js - more of the web platform written in JavaScript: DOM
// odds and ends, ranges, observers, reflected attributes, errors.
// Goes after prelude.js in web/js_prelude.c (tools/genprelude.py).
(function () {
  "use strict";
  var win = window, doc = document, copy = window.__copy;
  delete window.__copy;
  var has = Object.prototype.hasOwnProperty;
  var define = function (o, name, value) {
    if (o && !has.call(o, name)) Object.defineProperty(o, name, { value: value, writable: true, configurable: true, enumerable: false });
  };
  var methods = function (proto, list) { for (var k in list) define(proto, k, list[k]); };
  var getter = function (proto, name, get, set) {
    if (proto && !has.call(proto, name)) Object.defineProperty(proto, name, { get: get, set: set, configurable: true, enumerable: true });
  };
  var iface = function (name, parent, members) { // an interface pages only test for
    if (win[name]) { if (members) methods(win[name].prototype, members); return win[name]; }
    var C = { [name]: function () { throw new TypeError("Illegal constructor"); } }[name];
    C.prototype = Object.create(parent ? parent.prototype : Object.prototype);
    Object.defineProperty(C.prototype, "constructor", { value: C, writable: true, configurable: true });
    Object.defineProperty(C.prototype, Symbol.toStringTag, { value: name, configurable: true });
    if (parent) Object.setPrototypeOf(C, parent);
    if (members) methods(C.prototype, members);
    define(win, name, C);
    return C;
  };

  // ---- errors
  var codes = { IndexSizeError: 1, HierarchyRequestError: 3, WrongDocumentError: 4, InvalidCharacterError: 5, NoModificationAllowedError: 7,
    NotFoundError: 8, NotSupportedError: 9, InUseAttributeError: 10, InvalidStateError: 11, SyntaxError: 12, InvalidModificationError: 13,
    NamespaceError: 14, InvalidAccessError: 15, SecurityError: 18, NetworkError: 19, AbortError: 20, URLMismatchError: 21,
    QuotaExceededError: 22, TimeoutError: 23, InvalidNodeTypeError: 24, DataCloneError: 25 };
  var DOMException = function DOMException(message, name) {
    var e = Object.create((new.target || DOMException).prototype);
    define(e, "message", message === undefined ? "" : String(message));
    define(e, "name", name === undefined ? "Error" : typeof name === "object" ? String(name.name || "Error") : String(name));
    define(e, "stack", new Error(e.message).stack);
    return e;
  };
  DOMException.prototype = Object.create(Error.prototype);
  Object.defineProperty(DOMException.prototype, "constructor", { value: DOMException, writable: true, configurable: true });
  Object.defineProperty(DOMException.prototype, "code", { get: function () { return codes[this.name] || 0; }, configurable: true });
  Object.keys(codes).forEach(function (k) {
    var c = k.replace(/Error$/, "").replace(/([a-z])([A-Z])/g, "$1_$2").toUpperCase() + "_ERR";
    define(DOMException, c, codes[k]);
    define(DOMException.prototype, c, codes[k]);
  });
  define(win, "DOMException", DOMException);
  define(win, "AggregateError", class AggregateError extends Error {
    constructor(errors, message) { super(message); define(this, "errors", Array.from(errors)); }
  });
  define(AggregateError.prototype, "name", "AggregateError");
  define(win, "SuppressedError", class SuppressedError extends Error {
    constructor(error, suppressed, message) { super(message); define(this, "error", error); define(this, "suppressed", suppressed); }
  });
  define(SuppressedError.prototype, "name", "SuppressedError");
  define(Error, "captureStackTrace", function captureStackTrace(o) { define(o, "stack", new Error(o.message).stack); });
  define(Error, "stackTraceLimit", 10);
  define(win, "reportError", function reportError(e) { setTimeout(function () { throw e; }, 0); });

  // ---- the language
  define(Symbol, "dispose", Symbol("Symbol.dispose"));
  define(Symbol, "asyncDispose", Symbol("Symbol.asyncDispose"));
  define(Promise, "withResolvers", function withResolvers() {
    var o = {};
    o.promise = new this(function (a, b) { o.resolve = a; o.reject = b; });
    return o;
  });
  define(Promise, "try", function (f) {
    var args = Array.prototype.slice.call(arguments, 1);
    return new this(function (done) { done(f.apply(undefined, args)); });
  });
  var each = function (o, f) { for (var i = o.keys(), s = i.next(); !s.done; s = i.next()) f(s.value); };
  methods(Set.prototype, {
    union: function union(o) { var r = new Set(this); each(o, function (x) { r.add(x); }); return r; },
    intersection: function intersection(o) { var r = new Set(); this.forEach(function (x) { if (o.has(x)) r.add(x); }); return r; },
    difference: function difference(o) { var r = new Set(); this.forEach(function (x) { if (!o.has(x)) r.add(x); }); return r; },
    symmetricDifference: function symmetricDifference(o) { var r = this.difference(o), me = this; each(o, function (x) { if (!me.has(x)) r.add(x); }); return r; },
    isSubsetOf: function isSubsetOf(o) { var ok = true; this.forEach(function (x) { if (!o.has(x)) ok = false; }); return ok; },
    isSupersetOf: function isSupersetOf(o) { var ok = true, me = this; each(o, function (x) { if (!me.has(x)) ok = false; }); return ok; },
    isDisjointFrom: function isDisjointFrom(o) { var ok = true; this.forEach(function (x) { if (o.has(x)) ok = false; }); return ok; }
  });
  // Iterator and its helpers (map, filter, take...)
  var IterProto = Object.getPrototypeOf([][Symbol.iterator]());
  if (!win.Iterator) {
    var Iterator = function Iterator() { if (!new.target || new.target === Iterator) throw new TypeError("Iterator is abstract"); };
    Iterator.prototype = IterProto;
    define(IterProto, "constructor", Iterator);
    var wrapIter = function (next, close) {
      var o = Object.create(IterProto);
      o.next = next;
      o["return"] = function (v) { if (close) close(); return { done: true, value: v }; };
      return o;
    };
    var closing = function (it) { return function () { if (it["return"]) it["return"](); }; };
    Iterator.from = function (o) {
      var f = o[Symbol.iterator], it = f ? f.call(o) : o;
      return it instanceof Iterator ? it : wrapIter(function () { return it.next(); }, closing(it));
    };
    methods(IterProto, {
      map: function map(f) { var it = this, i = 0; return wrapIter(function () { var s = it.next(); return s.done ? s : { done: false, value: f(s.value, i++) }; }, closing(it)); },
      filter: function filter(f) { var it = this, i = 0; return wrapIter(function () { for (;;) { var s = it.next(); if (s.done || f(s.value, i++)) return s; } }, closing(it)); },
      take: function take(n) { var it = this; return wrapIter(function () { if (n-- > 0) return it.next(); closing(it)(); return { done: true, value: undefined }; }, closing(it)); },
      drop: function drop(n) { var it = this; return wrapIter(function () { while (n > 0) { n--; var s = it.next(); if (s.done) return s; } return it.next(); }, closing(it)); },
      flatMap: function flatMap(f) {
        var it = this, inner = null, i = 0;
        return wrapIter(function () {
          for (;;) {
            if (inner) { var t = inner.next(); if (!t.done) return t; inner = null; }
            var s = it.next();
            if (s.done) return s;
            inner = f(s.value, i++)[Symbol.iterator]();
          }
        }, closing(it));
      },
      forEach: function forEach(f) { for (var i = 0, s = this.next(); !s.done; s = this.next()) f(s.value, i++); },
      toArray: function toArray() { var a = []; for (var s = this.next(); !s.done; s = this.next()) a.push(s.value); return a; },
      reduce: function reduce(f, a) {
        var i = 0;
        if (arguments.length < 2) { var s0 = this.next(); if (s0.done) throw new TypeError("Reduce of empty iterator with no initial value"); a = s0.value; i = 1; }
        for (var s = this.next(); !s.done; s = this.next()) a = f(a, s.value, i++);
        return a;
      },
      some: function some(f) { for (var i = 0, s = this.next(); !s.done; s = this.next()) if (f(s.value, i++)) { closing(this)(); return true; } return false; },
      every: function every(f) { for (var i = 0, s = this.next(); !s.done; s = this.next()) if (!f(s.value, i++)) { closing(this)(); return false; } return true; },
      find: function find(f) { for (var i = 0, s = this.next(); !s.done; s = this.next()) if (f(s.value, i++)) { closing(this)(); return s.value; } }
    });
    define(win, "Iterator", Iterator);
  }

  if (typeof Node !== "function" || !doc || !doc.documentElement) return; // (a worker: no page)

  // ---- nodes
  ["CDATASection", "ProcessingInstruction"].forEach(function (n) { iface(n, n === "CDATASection" ? Text : CharacterData); });
  iface("Attr", Node); iface("DocumentType", Node); iface("HTMLUnknownElement", HTMLElement); iface("HTMLMediaElement", HTMLElement);
  iface("MathMLElement", Element); iface("XMLDocument", Document);
  ["HTMLVideoElement", "HTMLAudioElement"].forEach(function (n) { Object.setPrototypeOf(win[n].prototype, HTMLMediaElement.prototype); });
  iface("SVGGraphicsElement", SVGElement);
  ["SVGPathElement", "SVGGElement", "SVGUseElement", "SVGTextElement", "SVGImageElement"].forEach(function (n) { iface(n, SVGGraphicsElement); });
  methods(Node.prototype, {
    getRootNode: function getRootNode() { var n = this; while (n.parentNode) n = n.parentNode; return n; },
    isSameNode: function isSameNode(n) { return this === n; },
    isEqualNode: function isEqualNode(n) {
      if (!n || n.nodeType !== this.nodeType || n.nodeName !== this.nodeName) return false;
      if (this.nodeType === 1) return this.outerHTML === n.outerHTML;
      return this.nodeType === 3 || this.nodeType === 8 ? this.data === n.data : this.textContent === n.textContent;
    },
    normalize: function normalize() {
      for (var c = this.firstChild; c;) {
        var next = c.nextSibling;
        if (c.nodeType === 3) {
          if (!c.data) c.remove();
          else while (next && next.nodeType === 3) { c.data += next.data; var gone = next; next = next.nextSibling; gone.remove(); }
        } else c.normalize();
        c = next;
      }
    },
    lookupNamespaceURI: function () { return null; }, lookupPrefix: function () { return null; }, isDefaultNamespace: function () { return true; }
  });
  methods(CharacterData.prototype, {
    appendData: function (s) { this.data += s; },
    insertData: function (i, s) { this.data = this.data.slice(0, i) + s + this.data.slice(i); },
    deleteData: function (i, n) { this.data = this.data.slice(0, i) + this.data.slice(i + n); },
    replaceData: function (i, n, s) { this.data = this.data.slice(0, i) + s + this.data.slice(i + n); },
    substringData: function (i, n) { return this.data.substr(i, n); }
  });
  define(Text.prototype, "splitText", function splitText(i) {
    var t = doc.createTextNode(this.data.slice(i));
    this.data = this.data.slice(0, i);
    if (this.parentNode) this.parentNode.insertBefore(t, this.nextSibling);
    return t;
  });
  var attrNode = function (el, name) {
    if (!el.hasAttribute(name)) return null;
    var a = Object.create(Attr.prototype);
    ["name", "nodeName", "localName"].forEach(function (k) { Object.defineProperty(a, k, { value: name }); });
    Object.defineProperty(a, "value", { get: function () { return el.getAttribute(name); }, set: function (v) { el.setAttribute(name, v); } });
    Object.defineProperty(a, "ownerElement", { value: el });
    Object.defineProperty(a, "nodeType", { value: 2 });
    Object.defineProperty(a, "specified", { value: true });
    return a;
  };
  methods(Element.prototype, {
    getAttributeNS: function getAttributeNS(ns, n) { return this.getAttribute(n); },
    setAttributeNS: function setAttributeNS(ns, n, v) { this.setAttribute(n, v); },
    removeAttributeNS: function removeAttributeNS(ns, n) { this.removeAttribute(n); },
    hasAttributeNS: function hasAttributeNS(ns, n) { return this.hasAttribute(n); },
    hasAttributes: function hasAttributes() { return this.getAttributeNames().length > 0; },
    getAttributeNode: function getAttributeNode(n) { return attrNode(this, String(n).toLowerCase()); },
    setAttributeNode: function setAttributeNode(a) { var old = attrNode(this, a.name); this.setAttribute(a.name, a.value); return old; },
    removeAttributeNode: function removeAttributeNode(a) { this.removeAttribute(a.name); return a; },
    getElementsByTagNameNS: function (ns, n) { return this.getElementsByTagName(n); },
    requestFullscreen: function () { return Promise.reject(new TypeError("fullscreen is not available")); },
    requestPointerLock: function () {}, setPointerCapture: function () {}, releasePointerCapture: function () {}, hasPointerCapture: function () { return false; },
    scroll: function (x, y) { var o = typeof x === "object" && x ? x : { left: x, top: y }; if (o.top !== undefined) this.scrollTop = o.top; if (o.left !== undefined) this.scrollLeft = o.left; },
    scrollTo: function (x, y) { var o = typeof x === "object" && x ? x : { left: x, top: y }; if (o.top !== undefined) this.scrollTop = o.top; if (o.left !== undefined) this.scrollLeft = o.left; },
    scrollBy: function (x, y) { var o = typeof x === "object" && x ? x : { left: x, top: y }; if (o.top) this.scrollTop += o.top; if (o.left) this.scrollLeft += o.left; },
    scrollIntoViewIfNeeded: function () { this.scrollIntoView(); },
    checkVisibility: function checkVisibility() { for (var e = this; e && e.nodeType === 1; e = e.parentNode) if (getComputedStyle(e).display === "none") return false; return this.isConnected; },
    getAnimations: function () { return []; },
    // (no tweening: what it ends at is shown when it would be over, and the events come then)
    animate: function animate(frames, options) {
      var el = this, ms = typeof options === "number" ? options : options && +options.duration || 0, n = options && +options.iterations;
      var fill = options && options.fill, last = Array.isArray(frames) ? frames[frames.length - 1] : frames;
      var a = new EventTarget(), done, gone, timer;
      ms = ms * (n === Infinity ? 1e9 : n || 1) + (options && +options.delay || 0);
      Object.setPrototypeOf(a, Animation.prototype);
      a.playState = "running"; a.currentTime = 0; a.startTime = 0; a.playbackRate = 1; a.onfinish = a.oncancel = null;
      a.effect = { target: el, getKeyframes: function () { return frames; }, getTiming: function () { return options || {}; } };
      a.finished = new Promise(function (y, no) { done = y; gone = no; });
      a.finished["catch"](function () {});
      a.ready = Promise.resolve(a);
      a.finish = function () {
        if (a.playState === "finished" || a.playState === "idle") return;
        clearTimeout(timer);
        a.playState = "finished"; a.currentTime = ms;
        if (last && (fill === "forwards" || fill === "both"))
          for (var k in last) if (!/^(offset|easing|composite)$/.test(k)) el.style[k] = Array.isArray(last[k]) ? last[k][last[k].length - 1] : last[k];
        done(a);
        a.dispatchEvent(new Event("finish"));
      };
      a.cancel = function () { clearTimeout(timer); if (a.playState === "idle") return; a.playState = "idle"; gone(new DOMException("The user aborted a request.", "AbortError")); a.dispatchEvent(new Event("cancel")); };
      a.pause = function () { clearTimeout(timer); a.playState = "paused"; };
      a.play = function () { a.playState = "running"; clearTimeout(timer); if (ms < 2e9) timer = setTimeout(a.finish, ms); };
      a.reverse = a.play; a.persist = a.commitStyles = a.updatePlaybackRate = function () {};
      a.play();
      return a;
    }
  });
  iface("Animation", EventTarget);
  getter(Element.prototype, "slot", function () { return this.getAttribute("slot") || ""; }, function (v) { this.setAttribute("slot", v); });
  getter(Element.prototype, "assignedSlot", function () { return null; });

  // ---- attributes seen as properties
  var texts = function (proto, list) {
    list.split(" ").forEach(function (p) {
      var i = p.indexOf("="), prop = i < 0 ? p : p.slice(0, i), attr = i < 0 ? p.toLowerCase() : p.slice(i + 1);
      getter(proto, prop, function () { return this.getAttribute(attr) || ""; }, function (v) { this.setAttribute(attr, v); });
    });
  };
  var flags = function (proto, list) {
    list.split(" ").forEach(function (p) {
      getter(proto, p, function () { return this.hasAttribute(p.toLowerCase()); }, function (v) { this.toggleAttribute(p.toLowerCase(), !!v); });
    });
  };
  ("Label LabelledBy DescribedBy Hidden Expanded Checked Selected Disabled Pressed Live Busy Current Level Modal HasPopup ValueNow ValueMin " +
   "ValueMax ValueText Controls Description RoleDescription").split(" ").forEach(function (p) {
    var attr = "aria-" + p.toLowerCase();
    getter(Element.prototype, "aria" + p, function () { return this.getAttribute(attr); }, function (v) { if (v === null) this.removeAttribute(attr); else this.setAttribute(attr, v); });
  });
  texts(HTMLElement.prototype, "accessKey inputMode enterKeyHint autocapitalize nonce popover");
  texts(SVGElement.prototype, "nonce");
  flags(HTMLElement.prototype, "inert autofocus");
  getter(HTMLElement.prototype, "draggable", function () { return this.getAttribute("draggable") === "true"; }, function (v) { this.setAttribute("draggable", v); });
  getter(HTMLElement.prototype, "spellcheck", function () { return this.getAttribute("spellcheck") !== "false"; }, function (v) { this.setAttribute("spellcheck", v); });
  getter(HTMLElement.prototype, "translate", function () { return this.getAttribute("translate") !== "no"; }, function (v) { this.setAttribute("translate", v ? "yes" : "no"); });
  getter(HTMLElement.prototype, "contentEditable", function () { return this.getAttribute("contenteditable") || "inherit"; }, function (v) { this.setAttribute("contenteditable", v); });
  getter(HTMLElement.prototype, "isContentEditable", function () { return !!this.closest("[contenteditable]:not([contenteditable=false])"); });
  texts(HTMLInputElement.prototype, "min max step pattern autocomplete accept dirName");
  texts(HTMLAnchorElement.prototype, "download hreflang referrerPolicy ping");
  texts(HTMLImageElement.prototype, "srcset sizes loading useMap referrerPolicy fetchPriority decoding");
  flags(HTMLImageElement.prototype, "isMap");
  texts(HTMLScriptElement.prototype, "integrity charset referrerPolicy");
  flags(HTMLScriptElement.prototype, "defer noModule");
  // (a script made by a script is async until told otherwise: web/net.c asks __async)
  getter(HTMLScriptElement.prototype, "async", function () { return this.hasAttribute("async") || (this.__async !== undefined ? this.__async : !this.isConnected); },
    function (v) { Object.defineProperty(this, "__async", { value: !!v, configurable: true }); this.toggleAttribute("async", !!v); });
  texts(HTMLLinkElement.prototype, "as media integrity hreflang referrerPolicy");
  texts(HTMLStyleElement.prototype, "media");
  texts(HTMLIFrameElement.prototype, "allow srcdoc loading referrerPolicy");
  flags(HTMLIFrameElement.prototype, "allowFullscreen");
  texts(HTMLFormElement.prototype, "enctype encoding=enctype autocomplete acceptCharset=accept-charset");
  flags(HTMLFormElement.prototype, "noValidate");
  texts(HTMLMetaElement.prototype, "httpEquiv=http-equiv media");
  texts(HTMLSourceElement.prototype, "srcset sizes media");
  flags(HTMLDetailsElement.prototype, "open");
  [HTMLImageElement, HTMLScriptElement, HTMLLinkElement, HTMLMediaElement].forEach(function (C) {
    getter(C.prototype, "crossOrigin", function () { return this.getAttribute("crossorigin"); }, function (v) { if (v === null) this.removeAttribute("crossorigin"); else this.setAttribute("crossorigin", v); });
  });
  var tokenList = function (attr) {
    return function () {
      var el = this, words = function () { return (el.getAttribute(attr) || "").split(/\s+/).filter(Boolean); }, put = function (w) { el.setAttribute(attr, w.join(" ")); };
      return { get length() { return words().length; }, get value() { return el.getAttribute(attr) || ""; }, item: function (i) { return words()[i] || null; },
        contains: function (w) { return words().indexOf(w) >= 0; },
        add: function () { var w = words(); Array.from(arguments).forEach(function (x) { if (w.indexOf(x) < 0) w.push(x); }); put(w); },
        remove: function () { var r = Array.from(arguments); put(words().filter(function (x) { return r.indexOf(x) < 0; })); },
        toggle: function (x) { var there = this.contains(x); if (there) this.remove(x); else this.add(x); return !there; },
        supports: function (x) { return /^(preload|prefetch|preconnect|dns-prefetch|stylesheet|icon|allow-\S+)$/.test(x); },
        toString: function () { return this.value; } };
    };
  };
  var putTokens = function (attr) { return function (v) { this.setAttribute(attr, String(v)); }; }; // (el.sandbox = "..." sets the attribute)
  getter(HTMLAnchorElement.prototype, "relList", tokenList("rel"), putTokens("rel"));
  getter(HTMLLinkElement.prototype, "relList", tokenList("rel"), putTokens("rel"));
  getter(HTMLIFrameElement.prototype, "sandbox", tokenList("sandbox"), putTokens("sandbox"));
  getter(HTMLLinkElement.prototype, "sizes", tokenList("sizes"), putTokens("sizes"));
  getter(HTMLImageElement.prototype, "currentSrc", function () { return this.src; });
  define(HTMLImageElement.prototype, "decode", function decode() {
    var img = this;
    return img.complete ? Promise.resolve() : new Promise(function (y, n) {
      img.addEventListener("load", function () { y(); });
      img.addEventListener("error", function () { n(new DOMException("The source image cannot be decoded.", "EncodingError")); });
    });
  });

  // ---- forms: checking fields
  var validity = function (el) {
    var v = el.value === undefined ? "" : String(el.value), miss = el.required && !(el.type === "checkbox" || el.type === "radio" ? el.checked : v);
    var r = { valueMissing: !!miss, typeMismatch: false, patternMismatch: false, tooLong: false, tooShort: false, rangeUnderflow: false, rangeOverflow: false, stepMismatch: false, badInput: false, customError: !!el._custom };
    if (v) {
      if (el.type === "email") r.typeMismatch = !/^[^\s@]+@[^\s@]+$/.test(v);
      if (el.type === "url") r.typeMismatch = !/^[a-z][a-z0-9+.-]*:/i.test(v);
      if (el.pattern) try { r.patternMismatch = !new RegExp("^(?:" + el.pattern + ")$").test(v); } catch (e) {}
    }
    r.valid = !Object.keys(r).some(function (k) { return r[k]; });
    return r;
  };
  var hold = function (o, name, value) { Object.defineProperty(o, name, { value: value, configurable: true }); };
  [HTMLInputElement, HTMLTextAreaElement, HTMLSelectElement, HTMLButtonElement].forEach(function (C) {
    var p = C.prototype;
    getter(p, "validity", function () { return validity(this); });
    getter(p, "willValidate", function () { return !this.disabled; });
    getter(p, "validationMessage", function () { var v = validity(this); return v.valid ? "" : this._custom || (v.valueMissing ? "Please fill out this field." : "Please match the requested format."); });
    getter(p, "labels", function () { return this.id ? Array.from(doc.querySelectorAll("label")).filter(function (l) { return l.htmlFor === this.id; }, this) : []; });
    methods(p, {
      setCustomValidity: function (m) { hold(this, "_custom", String(m)); },
      checkValidity: function () { var ok = validity(this).valid; if (!ok) this.dispatchEvent(new Event("invalid", { cancelable: true })); return ok; },
      reportValidity: function () { return this.checkValidity(); }
    });
  });
  [HTMLInputElement, HTMLTextAreaElement].forEach(function (C) {
    var p = C.prototype, sel = function (i) { return function () { return this._sel && this._sel[i] <= this.value.length ? this._sel[i] : this.value.length; }; };
    getter(p, "selectionStart", sel(0), function (v) { this.setSelectionRange(v, this.selectionEnd); });
    getter(p, "selectionEnd", sel(1), function (v) { this.setSelectionRange(this.selectionStart, v); });
    getter(p, "selectionDirection", function () { return "none"; }, function () {});
    methods(p, {
      setSelectionRange: function (a, b) { hold(this, "_sel", [a, b]); },
      setRangeText: function (t, a, b) { var v = this.value; if (a === undefined) { a = this.selectionStart; b = this.selectionEnd; } this.value = v.slice(0, a) + t + v.slice(b); }
    });
  });
  getter(HTMLInputElement.prototype, "files", function () { return this.type === "file" ? [] : null; }, function () {});
  getter(HTMLInputElement.prototype, "valueAsNumber", function () { return this.value === "" ? NaN : +this.value; }, function (v) { this.value = String(v); });
  getter(HTMLInputElement.prototype, "size", function () { return +this.getAttribute("size") || 20; }, function (v) { this.setAttribute("size", v); });
  getter(HTMLInputElement.prototype, "indeterminate", function () { return !!this._some; }, function (v) { hold(this, "_some", !!v); });
  getter(HTMLFormElement.prototype, "length", function () { return this.elements.length; });
  methods(HTMLFormElement.prototype, {
    checkValidity: function () { var ok = true; this.elements.forEach(function (e) { if (e.checkValidity && !e.checkValidity()) ok = false; }); return ok; },
    reportValidity: function () { return this.checkValidity(); },
    requestSubmit: function () { if (this.dispatchEvent(new SubmitEvent("submit", { bubbles: true, cancelable: true }))) this.submit(); }
  });

  // ---- rectangles
  class DOMRectReadOnly {
    constructor(x, y, w, h) { this.x = +x || 0; this.y = +y || 0; this.width = +w || 0; this.height = +h || 0; }
    get left() { return Math.min(this.x, this.x + this.width); }
    get right() { return Math.max(this.x, this.x + this.width); }
    get top() { return Math.min(this.y, this.y + this.height); }
    get bottom() { return Math.max(this.y, this.y + this.height); }
    toJSON() { return { x: this.x, y: this.y, width: this.width, height: this.height, top: this.top, right: this.right, bottom: this.bottom, left: this.left }; }
    static fromRect(r) { return new this(r && r.x, r && r.y, r && r.width, r && r.height); }
  }
  define(win, "DOMRectReadOnly", DOMRectReadOnly);
  define(win, "DOMRect", class DOMRect extends DOMRectReadOnly {});
  define(win, "DOMPoint", function DOMPoint(x, y, z, w) { this.x = x || 0; this.y = y || 0; this.z = z || 0; this.w = w === undefined ? 1 : w; });
  define(win, "DOMMatrix", function DOMMatrix(init) {
    var m = [1, 0, 0, 1, 0, 0];
    if (Array.isArray(init)) m = init.length === 16 ? [init[0], init[1], init[4], init[5], init[12], init[13]] : init.slice(0, 6);
    else if (typeof init === "string") { var t = /matrix\(([^)]*)\)/.exec(init); if (t) m = t[1].split(",").map(Number); }
    this.a = this.m11 = m[0]; this.b = this.m12 = m[1]; this.c = this.m21 = m[2]; this.d = this.m22 = m[3]; this.e = this.m41 = m[4]; this.f = this.m42 = m[5];
    this.is2D = true;
  });
  define(win, "WebKitCSSMatrix", win.DOMMatrix);

  // ---- observers of size and visibility: looked at after each layout and scroll
  var watchers = new Set(), soon = win.__rdxRenderSoon || function () {};
  delete win.__rdxRenderSoon;
  soon(function () { Array.from(watchers).forEach(function (w) { w._check(); }); });
  var report = function (w, entries) { if (entries.length) try { w._cb.call(w, entries, w); } catch (e) { reportError(e); } };
  var SizeEntry = iface("ResizeObserverEntry"), SeenEntry = iface("IntersectionObserverEntry");
  ["isIntersecting", "intersectionRatio", "target"].forEach(function (k) {
    getter(SeenEntry.prototype, k, function () { return undefined; }, function (v) { Object.defineProperty(this, k, { value: v, enumerable: true, configurable: true }); });
  });
  class ResizeObserver {
    constructor(cb) {
      if (typeof cb !== "function") throw new TypeError("Failed to construct 'ResizeObserver': parameter 1 is not of type 'Function'");
      define(this, "_cb", cb); define(this, "_on", new Map());
    }
    observe(el) {
      if (!(el instanceof Element)) throw new TypeError("Failed to execute 'observe' on 'ResizeObserver': parameter 1 is not of type 'Element'");
      this._on.set(el, ""); watchers.add(this); soon();
    }
    unobserve(el) { this._on["delete"](el); if (!this._on.size) watchers["delete"](this); }
    disconnect() { this._on.clear(); watchers["delete"](this); }
    _check() {
      var out = [], on = this._on;
      on.forEach(function (was, el) {
        var w = el.clientWidth, h = el.clientHeight, key = w + "x" + h;
        if (key === was || (!was && !el.isConnected)) return;
        on.set(el, key);
        var e = Object.create(SizeEntry.prototype), box = [{ inlineSize: w, blockSize: h }];
        e.target = el; e.contentRect = new DOMRect(0, 0, w, h); e.contentBoxSize = e.borderBoxSize = e.devicePixelContentBoxSize = box;
        out.push(e);
      });
      report(this, out);
    }
  }
  define(win, "ResizeObserver", ResizeObserver);
  class IntersectionObserver {
    constructor(cb, o) {
      if (typeof cb !== "function") throw new TypeError("Failed to construct 'IntersectionObserver': parameter 1 is not of type 'Function'");
      o = o || {};
      define(this, "_cb", cb); define(this, "_on", new Map());
      this.root = o.root || null;
      this.rootMargin = o.rootMargin ? String(o.rootMargin) : "0px 0px 0px 0px";
      this.thresholds = (Array.isArray(o.threshold) ? o.threshold.slice() : [o.threshold === undefined ? 0 : +o.threshold]).sort(function (a, b) { return a - b; });
      var m = this.rootMargin.trim().split(/\s+/);
      define(this, "_m", [m[0], m[1] || m[0], m[2] || m[0], m[3] || m[1] || m[0]]);
    }
    observe(el) {
      if (!(el instanceof Element)) throw new TypeError("Failed to execute 'observe' on 'IntersectionObserver': parameter 1 is not of type 'Element'");
      if (!this._on.has(el)) this._on.set(el, -2);
      watchers.add(this); soon();
    }
    unobserve(el) { this._on["delete"](el); if (!this._on.size) watchers["delete"](this); }
    disconnect() { this._on.clear(); watchers["delete"](this); }
    takeRecords() { return []; }
    _check() {
      var out = [], on = this._on, me = this, m = this._m;
      var root = this.root && this.root.nodeType === 1 ? this.root.getBoundingClientRect() : { left: 0, top: 0, right: innerWidth, bottom: innerHeight };
      var px = function (s, size) { var n = parseFloat(s) || 0; return /%$/.test(s) ? n * size / 100 : n; };
      var rw = root.right - root.left, rh = root.bottom - root.top;
      var L = root.left - px(m[3], rw), R = root.right + px(m[1], rw), T = root.top - px(m[0], rh), B = root.bottom + px(m[2], rh);
      on.forEach(function (was, el) {
        var r = el.getBoundingClientRect(), shown = el.isConnected && (r.width > 0 || r.height > 0 || getComputedStyle(el).display !== "none");
        var x0 = Math.max(L, r.left), x1 = Math.min(R, r.right), y0 = Math.max(T, r.top), y1 = Math.min(B, r.bottom);
        var hit = shown && x1 >= x0 && y1 >= y0, area = r.width * r.height, ratio = hit ? area ? (x1 - x0) * (y1 - y0) / area : 1 : 0, step = -1;
        if (hit) { step = 0; for (var i = 0; i < me.thresholds.length; i++) if (ratio >= me.thresholds[i]) step = i + 1; }
        if (step === was) return;
        on.set(el, step);
        var e = Object.create(SeenEntry.prototype);
        e.target = el; e.isIntersecting = hit && step > 0; e.intersectionRatio = ratio; e.time = performance.now();
        e.boundingClientRect = r; e.rootBounds = new DOMRect(L, T, R - L, B - T);
        e.intersectionRect = hit ? new DOMRect(x0, y0, x1 - x0, y1 - y0) : new DOMRect(0, 0, 0, 0);
        out.push(e);
      });
      report(this, out);
    }
  }
  define(win, "IntersectionObserver", IntersectionObserver);

  // ---- ranges and the selection
  var place = function (n) { return Array.prototype.indexOf.call(n.parentNode.childNodes, n); };
  class Range {
    constructor() { this.startContainer = this.endContainer = this.commonAncestorContainer = doc; this.startOffset = this.endOffset = 0; }
    get collapsed() { return this.startContainer === this.endContainer && this.startOffset === this.endOffset; }
    _set(a, i, b, j) {
      this.startContainer = a; this.startOffset = i; this.endContainer = b; this.endOffset = j;
      var n = a;
      while (n && !n.contains(b)) n = n.parentNode;
      this.commonAncestorContainer = n || a;
    }
    setStart(n, i) { var none = this.endContainer === doc; this._set(n, i, none ? n : this.endContainer, none ? i : this.endOffset); }
    setEnd(n, i) { var none = this.startContainer === doc; this._set(none ? n : this.startContainer, none ? i : this.startOffset, n, i); }
    setStartBefore(n) { this.setStart(n.parentNode, place(n)); }
    setStartAfter(n) { this.setStart(n.parentNode, place(n) + 1); }
    setEndBefore(n) { this.setEnd(n.parentNode, place(n)); }
    setEndAfter(n) { this.setEnd(n.parentNode, place(n) + 1); }
    selectNode(n) { this._set(n.parentNode, place(n), n.parentNode, place(n) + 1); }
    selectNodeContents(n) { this._set(n, 0, n, n.nodeType === 3 ? n.length : n.childNodes.length); }
    collapse(start) { if (start) this._set(this.startContainer, this.startOffset, this.startContainer, this.startOffset); else this._set(this.endContainer, this.endOffset, this.endContainer, this.endOffset); }
    cloneRange() { var r = new Range(); r._set(this.startContainer, this.startOffset, this.endContainer, this.endOffset); return r; }
    detach() {}
    _nodes() { return this.startContainer === this.endContainer && this.startContainer.nodeType !== 3 ? Array.prototype.slice.call(this.startContainer.childNodes, this.startOffset, this.endOffset) : []; }
    deleteContents() {
      var a = this.startContainer;
      if (a === this.endContainer && a.nodeType === 3) a.data = a.data.slice(0, this.startOffset) + a.data.slice(this.endOffset);
      else this._nodes().forEach(function (n) { n.remove(); });
      this.collapse(true);
    }
    cloneContents() {
      var f = doc.createDocumentFragment(), a = this.startContainer;
      if (a === this.endContainer && a.nodeType === 3) f.appendChild(doc.createTextNode(a.data.slice(this.startOffset, this.endOffset)));
      else this._nodes().forEach(function (n) { f.appendChild(n.cloneNode(true)); });
      return f;
    }
    extractContents() { var f = this.cloneContents(); this.deleteContents(); return f; }
    insertNode(n) {
      var a = this.startContainer;
      if (a.nodeType === 3) a.parentNode.insertBefore(n, a.splitText(this.startOffset));
      else a.insertBefore(n, a.childNodes[this.startOffset] || null);
    }
    surroundContents(n) { n.appendChild(this.extractContents()); this.insertNode(n); }
    createContextualFragment(html) { var t = doc.createElement("template"); t.innerHTML = html; return doc.importNode(t.content, true); }
    getBoundingClientRect() { var n = this.startContainer; n = n.nodeType === 1 ? n : n.parentElement; return n ? n.getBoundingClientRect() : new DOMRect(); }
    getClientRects() { return [this.getBoundingClientRect()]; }
    toString() { return this.cloneContents().textContent; }
    intersectsNode(n) { return this.commonAncestorContainer.contains(n); }
    isPointInRange() { return false; }
    compareBoundaryPoints() { return 0; }
  }
  define(win, "Range", Range);
  class Selection {
    constructor() { define(this, "_r", []); }
    get rangeCount() { return this._r.length; }
    get isCollapsed() { return !this._r.length || this._r[0].collapsed; }
    get type() { return this._r.length ? this.isCollapsed ? "Caret" : "Range" : "None"; }
    get anchorNode() { return this._r.length ? this._r[0].startContainer : null; }
    get focusNode() { return this._r.length ? this._r[0].endContainer : null; }
    get anchorOffset() { return this._r.length ? this._r[0].startOffset : 0; }
    get focusOffset() { return this._r.length ? this._r[0].endOffset : 0; }
    getRangeAt(i) { if (!this._r[i]) throw new DOMException("0 is not a valid index.", "IndexSizeError"); return this._r[i]; }
    addRange(r) { if (!this._r.length) this._r.push(r); }
    removeRange(r) { if (this._r[0] === r) this._r.length = 0; }
    removeAllRanges() { this._r.length = 0; }
    empty() { this._r.length = 0; }
    collapse(n, i) { this._r.length = 0; if (n) { var r = new Range(); r._set(n, i || 0, n, i || 0); this._r.push(r); } }
    collapseToStart() { if (this._r[0]) this._r[0].collapse(true); }
    collapseToEnd() { if (this._r[0]) this._r[0].collapse(false); }
    extend(n, i) { if (this._r[0]) this._r[0].setEnd(n, i || 0); }
    setBaseAndExtent(a, i, b, j) { var r = new Range(); r._set(a, i, b, j); this._r.length = 0; this._r.push(r); }
    selectAllChildren(n) { var r = new Range(); r.selectNodeContents(n); this._r.length = 0; this._r.push(r); }
    containsNode() { return false; }
    modify() {}
    deleteFromDocument() { if (this._r[0]) this._r[0].deleteContents(); }
    toString() { return this._r.length ? this._r[0].toString() : ""; }
  }
  define(win, "Selection", Selection);
  var selection = new Selection();
  define(win, "getSelection", function getSelection() { return selection; });

  // ---- the document
  var D = Document.prototype;
  methods(D, {
    createRange: function createRange() { return new Range(); },
    getSelection: function () { return selection; },
    adoptNode: function adoptNode(n) { if (n.parentNode) n.parentNode.removeChild(n); return n; },
    createAttribute: function createAttribute(n) { return { name: String(n), value: "", nodeType: 2 }; },
    createProcessingInstruction: function () { return doc.createComment(""); },
    createCDATASection: function (s) { return doc.createTextNode(s); },
    execCommand: function execCommand(what) { // (only "copy": of the selection, or of what is chosen in the field)
      if (String(what).toLowerCase() !== "copy") return false;
      var e = doc.activeElement, t = selection.toString();
      if (!t && e && typeof e.value === "string") t = e.selectionEnd > e.selectionStart ? e.value.slice(e.selectionStart, e.selectionEnd) : e.value;
      return !!t && copy(t);
    },
    queryCommandSupported: function (what) { return String(what).toLowerCase() === "copy"; }, queryCommandEnabled: function (what) { return String(what).toLowerCase() === "copy"; },
    exitFullscreen: function () { return Promise.reject(new TypeError("Document not active")); },
    getAnimations: function () { return []; }, open: function () { return this; }, close: function () {},
    elementsFromPoint: function (x, y) { var e = this.elementFromPoint(x, y), out = []; for (; e; e = e.parentElement) out.push(e); return out; },
  });
  getter(D, "fullscreenEnabled", function () { return false; });
  getter(D, "pictureInPictureEnabled", function () { return false; });
  getter(D, "scrollingElement", function () { return doc.documentElement; });
  // document.all: there, but passes for undefined (js_eval.c's html_all)
  var all = Object.create(iface("HTMLAllCollection", null, {
    item: function (i) { return doc.getElementsByTagName("*")[i] || null; }, namedItem: function (n) { return doc.getElementById(n); }
  }).prototype);
  Object.defineProperty(all, "length", { get: function () { return doc.getElementsByTagName("*").length; } });
  win.__rdxAll(all);
  getter(D, "all", function () { return all; });
  var doctype = Object.create(DocumentType.prototype);
  [["name", "html"], ["publicId", ""], ["systemId", ""], ["nodeType", 10], ["nodeName", "html"]].forEach(function (p) { Object.defineProperty(doctype, p[0], { value: p[1] }); });
  getter(D, "doctype", function () { return doctype; });
  getter(D, "designMode", function () { return "off"; }, function () {});
  getter(D, "anchors", function () { return this.querySelectorAll("a[name]"); });
  getter(D, "embeds", function () { return this.querySelectorAll("embed"); });
  getter(D, "plugins", function () { return this.querySelectorAll("embed"); });
  define(D, "onvisibilitychange", null);
  define(D, "onreadystatechange", null);
  var fonts = new EventTarget();
  Object.assign(fonts, { status: "loaded", size: 0, check: function () { return true; }, load: function () { return Promise.resolve([]); },
    add: function () { return fonts; }, "delete": function () { return false; }, clear: function () {}, has: function () { return false; }, forEach: function () {} });
  fonts.ready = Promise.resolve(fonts);
  getter(D, "fonts", function () { return fonts; });
  define(win, "FontFace", function FontFace(family, source, o) {
    var f = this;
    this.family = family; this.status = "unloaded"; this.style = o && o.style || "normal"; this.weight = o && o.weight || "normal";
    this.loaded = Promise.resolve(this); this.load = function () { f.status = "loaded"; return Promise.resolve(f); };
  });
  var supports = win.__rdxSupports;
  delete win.__rdxSupports;
  define(win, "CSS", {
    supports: function (a, b) { return supports ? supports(arguments.length > 1 ? "(" + a + ":" + b + ")" : /^\s*(\(|not|selector)/.test(a) ? String(a) : "(" + a + ")") : false; },
    escape: function (s) { return String(s).replace(/[^\w\u0080-\uffff-]/g, "\\$&").replace(/^(-?)(\d)/, function (m, d, n) { return d + "\\3" + n + " "; }); },
    px: function (v) { return { value: v, unit: "px", toString: function () { return v + "px"; } }; }
  });

  // ---- lists, and interfaces pages test for
  iface("NodeList", Array, { item: function (i) { return this[i] || null; } });
  iface("HTMLCollection", Array, { item: function (i) { return this[i] || null; },
    namedItem: function (n) { for (var i = 0; i < this.length; i++) if (this[i].id === n || this[i].getAttribute("name") === n) return this[i]; return null; } });
  ["HTMLFormControlsCollection", "HTMLOptionsCollection", "RadioNodeList"].forEach(function (n) { iface(n, HTMLCollection); });
  ("NamedNodeMap StyleSheetList FileList DataTransfer DOMImplementation CSSRule MediaError TimeRanges TextTrack Crypto SubtleCrypto " +
   "MediaQueryList Plugin PluginArray MimeType MimeTypeArray VisualViewport").split(" ").forEach(function (n) { iface(n); });
  ["CSSStyleRule", "CSSKeyframesRule", "CSSMediaRule", "CSSImportRule", "CSSFontFaceRule"].forEach(function (n) { iface(n, CSSRule); });
  var named = function (name, object) { // the interface of an object that exists
    if (!object || win[name]) return;
    var C = { [name]: function () { throw new TypeError("Illegal constructor"); } }[name];
    var p = Object.getPrototypeOf(object);
    if (p === Object.prototype || !p) Object.setPrototypeOf(object, C.prototype);
    else C.prototype = p;
    Object.defineProperty(C.prototype, "constructor", { value: C, writable: true, configurable: true });
    define(win, name, C);
  };
  named("Navigator", navigator); named("Screen", screen); named("History", history); named("Location", location); named("Performance", performance);
  named("Storage", win.localStorage); named("CSSStyleDeclaration", doc.documentElement.style); named("DOMTokenList", doc.documentElement.classList);
  named("DOMStringMap", doc.documentElement.dataset);

  // ---- reading files
  class FileReader extends EventTarget {
    constructor() { super(); this.readyState = 0; this.result = this.error = null; this.onload = this.onerror = this.onloadend = this.onloadstart = this.onprogress = this.onabort = null; }
    _read(blob, how) {
      var r = this;
      if (!(blob instanceof Blob)) throw new TypeError("Failed to execute 'readAsText' on 'FileReader': parameter 1 is not of type 'Blob'");
      r.readyState = 1;
      blob.arrayBuffer().then(function (b) { return how === "text" ? blob.text() : b; }).then(function (v) {
        if (how === "url") {
          var s = "", u = new Uint8Array(v);
          for (var i = 0; i < u.length; i++) s += String.fromCharCode(u[i]);
          v = "data:" + (blob.type || "application/octet-stream") + ";base64," + btoa(s);
        }
        r.readyState = 2; r.result = v;
        r.dispatchEvent(new ProgressEvent("load", { loaded: blob.size, total: blob.size }));
        r.dispatchEvent(new ProgressEvent("loadend", { loaded: blob.size, total: blob.size }));
      });
    }
    readAsText(b) { this._read(b, "text"); }
    readAsArrayBuffer(b) { this._read(b, "buffer"); }
    readAsDataURL(b) { this._read(b, "url"); }
    abort() { this.readyState = 2; }
  }
  [["EMPTY", 0], ["LOADING", 1], ["DONE", 2]].forEach(function (p) { define(FileReader, p[0], p[1]); define(FileReader.prototype, p[0], p[1]); });
  define(win, "FileReader", FileReader);
  define(win, "XMLSerializer", function XMLSerializer() {
    this.serializeToString = function (n) { return n.outerHTML !== undefined ? n.outerHTML : n.documentElement ? n.documentElement.outerHTML : n.textContent; };
  });

  // ---- the window
  var vv = new EventTarget();
  Object.assign(vv, { offsetLeft: 0, offsetTop: 0, pageLeft: 0, scale: 1 });
  Object.defineProperty(vv, "width", { get: function () { return innerWidth; } });
  Object.defineProperty(vv, "height", { get: function () { return innerHeight; } });
  define(win, "visualViewport", vv);
  // (a value a page sets stays: these are replaceable)
  var live = function (name, get) {
    Object.defineProperty(win, name, { get: get, configurable: true, enumerable: true,
      set: function (v) { Object.defineProperty(win, name, { value: v, writable: true, configurable: true, enumerable: true }); } });
  };
  live("innerWidth", function () { return doc.documentElement ? doc.documentElement.clientWidth : 0; });
  live("innerHeight", function () { return doc.documentElement ? doc.documentElement.clientHeight : 0; });
  live("outerWidth", function () { return win.innerWidth; });
  live("outerHeight", function () { return win.innerHeight + 54; });
  ["scrollY", "pageYOffset"].forEach(function (k) { live(k, function () { return doc.documentElement ? doc.documentElement.scrollTop : 0; }); });
  ["scrollX", "pageXOffset"].forEach(function (k) { live(k, function () { return 0; }); });
  ["screenX", "screenY", "screenLeft", "screenTop"].forEach(function (k) { define(win, k, 0); });
  ["locationbar", "menubar", "toolbar", "personalbar", "scrollbars", "statusbar"].forEach(function (k) { define(win, k, { visible: true }); });
  define(win, "Option", function Option(text, value, d, selected) {
    var o = doc.createElement("option");
    if (text !== undefined) o.textContent = text;
    if (value !== undefined) o.value = value;
    if (selected) o.setAttribute("selected", "");
    return o;
  });
  var registry = CustomElementRegistry.prototype, rawDefine = registry.define, waiting = {};
  registry.define = function define(name, ctor, options) {
    rawDefine.call(this, name, ctor, options);
    if (waiting[name]) { waiting[name].resolve(ctor); delete waiting[name]; }
  };
  registry.whenDefined = function whenDefined(name) {
    var c = this.get(name);
    if (c) return Promise.resolve(c);
    return (waiting[name] || (waiting[name] = Promise.withResolvers())).promise;
  };
  var no = function (name, text) { return function () { return Promise.reject(new DOMException(text, name)); }; };
  methods(navigator, {
    product: "Gecko", productSub: "20030107", appCodeName: "Mozilla", vendorSub: "", doNotTrack: null, pdfViewerEnabled: false, plugins: [], mimeTypes: [],
    userActivation: { hasBeenActive: true, isActive: false }, deviceMemory: 4,
    javaEnabled: function () { return false; },
    mediaCapabilities: { decodingInfo: function (c) {
      var t = c && (c.video || c.audio), ok = !!t && win.MediaSource ? MediaSource.isTypeSupported(t.contentType) : false;
      return Promise.resolve({ supported: ok, smooth: ok, powerEfficient: false, configuration: c });
    } },
    permissions: { query: function (d) { return Promise.resolve({ name: d && d.name, state: "denied", onchange: null, addEventListener: function () {}, removeEventListener: function () {} }); } },
    storage: { estimate: function () { return Promise.resolve({ quota: 1e8, usage: 0 }); }, persist: function () { return Promise.resolve(false); }, persisted: function () { return Promise.resolve(false); } },
    clipboard: { writeText: function writeText(t) { return copy(String(t)) ? Promise.resolve() : Promise.reject(new DOMException("Write permission denied.", "NotAllowedError")); }, readText: no("NotAllowedError", "Read permission denied.") }
  });
  methods(screen, { availLeft: 0, availTop: 0, pixelDepth: 24,
    orientation: Object.assign(new EventTarget(), { type: "landscape-primary", angle: 0, lock: no("NotSupportedError", "not supported"), unlock: function () {} }) });
  define(history, "scrollRestoration", "auto");
})();
