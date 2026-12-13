// web/prelude_media.js - HTMLMediaElement (<video>, <audio>), MediaSource and
// SourceBuffer over the browser's players (web/video.c). Goes after
// prelude_net.js in web/js_prelude.c.
(function () {
  "use strict";
  var win = globalThis, media = win.__rdxMedia;
  delete win.__rdxMedia;
  if (!media || !win.document) return;
  var P = HTMLMediaElement.prototype, sources = {};
  var define = function (o, name, value) { Object.defineProperty(o, name, { value: value, writable: true, configurable: true, enumerable: false }); };
  var getter = function (o, name, get, set) { Object.defineProperty(o, name, { get: get, set: set, configurable: true, enumerable: true }); };
  var soon = function (f) { setTimeout(f, 0); };
  var failure = function (text, name) { return new DOMException(text, name); };
  var fire = function (t, name) { t.dispatchEvent(new Event(name)); };
  var fireSoon = function (t, name) { soon(function () { fire(t, name); }); };
  var handlers = function (o, names) {
    names.split(" ").forEach(function (n) {
      var key = "_on" + n;
      getter(o, "on" + n, function () { return this[key] ? this[key].f : null; }, function (f) {
        var t = this;
        if (!t[key]) {
          define(t, key, { f: null });
          t.addEventListener(n, function (e) { if (typeof t[key].f === "function") return t[key].f.call(t, e); });
        }
        t[key].f = typeof f === "function" ? f : null;
      });
    });
  };

  // ---- what can be played
  var codecOk = function (c) {
    c = c.trim().toLowerCase();
    var m = /^avc[13]\.([0-9a-f]{2})[0-9a-f]{4}$/.exec(c);
    if (m) return ["42", "4d", "58", "64"].indexOf(m[1]) >= 0;
    return /^mp4a\.40\.(2|02|5|05|29)$/.test(c) || c === "mp4a.67";
  };
  var support = function (type) { // 0 no, 1 perhaps, 2 yes
    var m = /^\s*(video|audio)\/(mp4|x-m4v|x-m4a|m4a)\s*(;|$)/i.exec(String(type));
    if (!m) return 0;
    var c = /codecs\s*=\s*("([^"]*)"|'([^']*)'|[^;\s]+)/i.exec(type), num = function (k) { var v = new RegExp("[;\\s]" + k + "\\s*=\\s*\"?([0-9.]+)", "i").exec(type); return v ? +v[1] : 0; };
    if (num("width") > 1920 || num("height") > 1088 || num("framerate") > 60 || num("channels") > 8 || /eotf\s*=\s*"?(smpte2084|arib)/i.test(type)) return 0;
    if (!c) return 1;
    return (c[2] || c[3] || c[1]).split(",").every(codecOk) ? 2 : 0;
  };

  class MediaError { constructor(code, message) { this.code = code; this.message = message || ""; } }
  ["MEDIA_ERR_ABORTED", "MEDIA_ERR_NETWORK", "MEDIA_ERR_DECODE", "MEDIA_ERR_SRC_NOT_SUPPORTED"].forEach(function (n, i) { MediaError[n] = MediaError.prototype[n] = i + 1; });
  class TimeRanges {
    constructor(list) { define(this, "_t", list || []); }
    get length() { return this._t.length / 2; }
    start(i) { if (!(i >= 0 && i < this.length)) throw failure("The index provided (" + i + ") is greater than or equal to the maximum bound (" + this.length + ").", "IndexSizeError"); return this._t[2 * i]; }
    end(i) { if (!(i >= 0 && i < this.length)) throw failure("The index provided (" + i + ") is greater than or equal to the maximum bound (" + this.length + ").", "IndexSizeError"); return this._t[2 * i + 1]; }
  }
  define(win, "MediaError", MediaError);
  define(win, "TimeRanges", TimeRanges);

  // ---- text tracks (kept, but not drawn)
  class TextTrackCue extends EventTarget { constructor(a, b, text) { super(); this.startTime = a; this.endTime = b; this.text = text; this.id = ""; this.pauseOnExit = false; this.track = null; } }
  class VTTCue extends TextTrackCue { constructor(a, b, text) { super(a, b, text); this.line = this.position = "auto"; this.size = 100; this.align = "center"; this.snapToLines = true; this.vertical = ""; this.region = null; }
    getCueAsHTML() { var f = document.createDocumentFragment(); f.textContent = this.text; return f; } }
  class TextTrack extends EventTarget {
    constructor(kind, label, language) { super(); this.kind = kind || "subtitles"; this.label = label || ""; this.language = language || ""; this.mode = "hidden"; this.id = ""; this.cues = []; this.activeCues = []; this.oncuechange = null; }
    addCue(c) { c.track = this; this.cues.push(c); }
    removeCue(c) { var i = this.cues.indexOf(c); if (i >= 0) this.cues.splice(i, 1); }
  }
  class TrackList extends EventTarget {
    constructor() { super(); this.length = 0; this.onchange = this.onaddtrack = this.onremovetrack = null; }
    getTrackById(id) { for (var i = 0; i < this.length; i++) if (this[i].id === id) return this[i]; return null; }
    [Symbol.iterator]() { return Array.prototype[Symbol.iterator].call(this); }
  }
  define(win, "TextTrackCue", TextTrackCue); define(win, "VTTCue", VTTCue); define(win, "TextTrack", TextTrack); define(win, "TextTrackList", TrackList);

  // ---- the element
  var state = function (el) {
    if (!el._media) define(el, "_media", { id: 0, ms: null, src: "", object: null, network: 0, ready: 0, paused: true, seeking: false, ended: false, error: null, volume: 1,
      muted: el.hasAttribute("muted"), rate: 1, baseRate: 1, plays: [], start: 0, duration: NaN, width: 0, height: 0, auto: true, tracks: new TrackList(), played: 0, first: false, looking: false });
    return el._media;
  };
  var ask = function (m) { // what the player says now
    var r = m.id ? media("state", m.id) : null;
    return r ? { known: r[0], width: r[1], height: r[2], sound: r[3], playing: r[4], waiting: r[5], seeking: r[6], ended: r[7], data: r[8], pictures: r[9], dropped: r[10], duration: r[11], time: r[12], error: r[13] } : null;
  };
  var settle = function (m, error) {
    var list = m.plays;
    m.plays = [];
    list.forEach(function (p) { if (error) p.reject(error); else p.resolve(); });
  };
  var loud = function (m) { if (m.id) media("volume", m.id, m.muted ? 0 : m.volume); };

  var broken = function (el, m, code, text) {
    m.error = new MediaError(code, text);
    m.network = code === 4 ? 3 : 1;
    m.paused = m.paused || code === 4;
    settle(m, failure(text || "The element has no supported sources.", code === 4 ? "NotSupportedError" : "AbortError"));
    fireSoon(el, "error");
  };
  var load = function (el) {
    var m = state(el), src = null, kind = "";
    if (m.ms) m.ms._detach();
    if (m.id) { media("close", m.id); m.id = 0; }
    if (m.network === 2 || m.network === 1) fireSoon(el, "abort");
    if (m.network !== 0) {
      fireSoon(el, "emptied");
      if (!m.paused) { m.paused = true; settle(m, failure("The play() request was interrupted by a new load request.", "AbortError")); }
    }
    m.ms = null; m.ready = 0; m.error = null; m.seeking = m.ended = m.first = false; m.duration = NaN; m.width = m.height = 0; m.src = ""; m.auto = true; m.looking = false; m.network = 0;
    if (m.object) src = m.object;
    else if (el.hasAttribute("src")) src = el.getAttribute("src");
    else for (var c = el.firstElementChild; c && src === null; c = c.nextElementSibling)
      if (c.localName === "source" && c.hasAttribute("src") && (!c.getAttribute("type") || support(c.getAttribute("type")))) src = c.getAttribute("src");
    if (src === null) {
      if (el.querySelector("source")) broken(el, m, 4, "");
      return;
    }
    m.network = 2;
    fireSoon(el, "loadstart");
    if (src === "") { broken(el, m, 4, "MEDIA_ELEMENT_ERROR: Empty src attribute"); return; }
    var ms = typeof src === "string" ? sources[src.split("#")[0]] : src;
    m.src = typeof src === "string" ? (ms ? src : String(new URL(src, document.baseURI))) : "";
    if (ms && !(ms instanceof MediaSource)) { broken(el, m, 4, "this kind of source is not supported"); return; }
    m.id = media("open", el, ms ? null : m.src);
    if (!m.id) { broken(el, m, 4, "MEDIA_ELEMENT_ERROR: the address cannot be loaded"); return; }
    loud(m);
    if (m.rate !== 1) media("rate", m.id, m.rate);
    if (m.start) { media("seek", m.id, m.start); }
    if (ms) { m.ms = ms; ms._attach(el, m.id); }
  };
  var begin = function (el, m) { // playing really starts
    if (m.id) media("play", m.id, true);
    m.ended = false;
  };
  var tick = function (el) {
    var m = state(el), s = ask(m);
    if (!s || m.error) return;
    if (s.error) { broken(el, m, m.ready ? 3 : 4, "MEDIA_ELEMENT_ERROR: " + s.error); m.ready = 0; return; }
    if (!s.known) return;
    if (s.width !== m.width || s.height !== m.height) { m.width = s.width; m.height = s.height; if (m.ready) fire(el, "resize"); }
    if (s.duration !== m.duration && !(isNaN(s.duration) && isNaN(m.duration))) { m.duration = s.duration; fire(el, "durationchange"); }
    if (m.id && !m.ready) { m.ready = 1; fire(el, "loadedmetadata"); if (m.start) { m.seeking = true; m.start = 0; } }
    var was = m.ready, now = 1 + s.data;
    if (m.seeking && !s.seeking) { m.seeking = false; m.ready = now; if (now > 1) { fire(el, "timeupdate"); fire(el, "seeked"); } else m.seeking = true; }
    m.ready = now;
    if (now >= 2 && !m.first) { m.first = true; fire(el, "loadeddata"); if (!m.ms) m.network = 1; }
    if (now >= 3 && was < 3) {
      fire(el, "canplay");
      if (!m.paused) { fire(el, "playing"); settle(m); }
    }
    if (now < 3 && was >= 3 && !m.paused && !s.ended) { fire(el, "timeupdate"); fire(el, "waiting"); }
    if (now === 4 && was < 4) {
      fire(el, "canplaythrough");
      if (m.auto && m.paused && el.autoplay) play(el);
    }
    if (s.ended && !m.ended) {
      if (el.loop) { seek(el, 0); media("play", m.id, true); return; }
      m.ended = true;
      fire(el, "timeupdate");
      if (!m.paused) { m.paused = true; fire(el, "pause"); }
      fire(el, "ended");
    } else if (!m.paused && s.playing && !s.waiting) {
      m.played = Math.max(m.played, s.time);
      fire(el, "timeupdate");
    }
  };
  var seek = function (el, t) {
    var m = state(el);
    if (!m.ready) { m.start = t; return; }
    m.seeking = true;
    m.ended = false;
    media("seek", m.id, Math.max(0, t));
    fireSoon(el, "seeking");
  };
  var play = function (el) {
    var m = state(el);
    m.auto = false;
    if (m.error && m.error.code === 4) return Promise.reject(failure("The element has no supported sources.", "NotSupportedError"));
    if (!m.id) load(el);
    var result = new Promise(function (y, n) { m.plays.push({ resolve: y, reject: n }); });
    if (m.ended || (m.ready && ask(m) && ask(m).ended)) { m.ended = false; if (!el.loop) { m.seeking = true; fireSoon(el, "seeking"); } }
    if (m.paused) {
      m.paused = false;
      fireSoon(el, "play");
      if (m.ready < 3) fireSoon(el, "waiting");
      else { fireSoon(el, "playing"); settle(m); }
    } else if (m.ready >= 3) settle(m);
    begin(el, m);
    return result;
  };
  var pause = function (el) {
    var m = state(el);
    m.auto = false;
    if (!m.id && !m.network && (el.hasAttribute("src") || m.object)) load(el);
    if (m.paused) return;
    m.paused = true;
    if (m.id) media("play", m.id, false);
    soon(function () { fire(el, "timeupdate"); fire(el, "pause"); });
    settle(m, failure("The play() request was interrupted by a call to pause().", "AbortError"));
  };
  media("handler", function (el, what) {
    if (what === "tick") tick(el);
    else if (what === "src") { var m = state(el); if (!m.id || (el.getAttribute("src") || "") !== m.given) { m.given = el.getAttribute("src") || ""; load(el); } }
    else if (what === "toggle") { if (el.paused) play(el).catch(function () {}); else pause(el); }
    else if (what.startsWith("seek ")) { var d = el.duration; if (d > 0 && isFinite(d)) seek(el, d * what.slice(5) / 10000); }
  });

  var methods = { load: function load_() { var m = state(this); m.given = this.getAttribute("src") || ""; load(this); }, play: function () { return play(this); }, pause: function () { pause(this); },
    canPlayType: function (t) { return ["", "maybe", "probably"][support(t)]; },
    fastSeek: function (t) { this.currentTime = t; },
    addTextTrack: function (kind, label, language) { var l = state(this).tracks, t = new TextTrack(kind, label, language); l[l.length++] = t; return t; },
    setSinkId: function () { return Promise.resolve(); }, setMediaKeys: function (k) { return k ? Promise.reject(failure("not supported", "NotSupportedError")) : Promise.resolve(); } };
  [["play", 0], ["pause", 0], ["load", 0], ["canPlayType", 1], ["fastSeek", 1], ["addTextTrack", 1], ["setSinkId", 1], ["setMediaKeys", 1]].forEach(function (x) {
    var f = methods[x[0]];
    Object.defineProperty(f, "name", { value: x[0] });
    define(P, x[0], f);
    ["HTMLVideoElement", "HTMLAudioElement"].forEach(function (n) { if (Object.prototype.hasOwnProperty.call(win[n].prototype, x[0])) delete win[n].prototype[x[0]]; });
  });
  var take = { paused: function (m) { return m.paused; }, ended: function (m) { return m.ended; }, seeking: function (m) { return m.seeking; }, error: function (m) { return m.error; },
    networkState: function (m) { return m.network; }, readyState: function (m) { return m.ready; }, currentSrc: function (m) { return m.src; },
    duration: function (m) { return m.ms ? m.ms.duration : m.ready ? m.duration : NaN; },
    buffered: function (m) { return new TimeRanges(m.id ? media("ranges", m.id, -1) : []); },
    seekable: function (m) { var d = m.ms ? m.ms.duration : m.duration, l = m.ms && m.ms._live; return new TimeRanges(!m.ready || isNaN(d) ? [] : isFinite(d) ? [0, d] : l ? l : media("ranges", m.id, -1).slice(-1).reduce(function (a, e) { return [0, e]; }, [])); },
    played: function (m) { return new TimeRanges(m.played ? [0, m.played] : []); },
    textTracks: function (m) { return m.tracks; }, mediaKeys: function () { return null; }, sinkId: function () { return ""; } };
  Object.keys(take).forEach(function (k) { getter(P, k, function () { return take[k](state(this)); }); });
  getter(P, "src", function () { var s = this.getAttribute("src"); return s === null ? "" : sources[s] || s === "" ? s : String(new URL(s, document.baseURI)); },
    function (v) { var m = state(this); v = String(v); this.setAttribute("src", v); m.object = null; m.given = v; load(this); });
  getter(P, "srcObject", function () { return state(this).object; }, function (v) { state(this).object = v || null; load(this); });
  getter(P, "currentTime", function () { var m = state(this), s = ask(m); return m.ready && s ? s.time : m.start; }, function (v) { v = +v; if (!isFinite(v)) throw new TypeError("Failed to set the 'currentTime' property on 'HTMLMediaElement': The provided double value is non-finite."); seek(this, v); });
  getter(P, "volume", function () { return state(this).volume; }, function (v) {
    v = +v;
    if (!(v >= 0 && v <= 1)) throw failure("Failed to set the 'volume' property on 'HTMLMediaElement': The volume provided (" + v + ") is outside the range [0, 1].", "IndexSizeError");
    var m = state(this); if (m.volume !== v) { m.volume = v; loud(m); fireSoon(this, "volumechange"); } });
  getter(P, "muted", function () { return state(this).muted; }, function (v) { var m = state(this); v = !!v; if (m.muted !== v) { m.muted = v; loud(m); fireSoon(this, "volumechange"); } });
  getter(P, "playbackRate", function () { return state(this).rate; }, function (v) { var m = state(this); v = +v; if (m.rate !== v) { m.rate = v; if (m.id) media("rate", m.id, v); fireSoon(this, "ratechange"); } });
  getter(P, "defaultPlaybackRate", function () { return state(this).baseRate; }, function (v) { state(this).baseRate = +v; });
  [["autoplay"], ["loop"], ["controls"], ["defaultMuted", "muted"], ["playsInline", "playsinline"], ["disableRemotePlayback", "disableremoteplayback"], ["disablePictureInPicture", "disablepictureinpicture"]].forEach(function (x) {
    getter(P, x[0], function () { return this.hasAttribute(x[1] || x[0]); }, function (v) { this.toggleAttribute(x[1] || x[0], !!v); });
  });
  getter(P, "preload", function () { return this.getAttribute("preload") || "auto"; }, function (v) { this.setAttribute("preload", v); });
  define(P, "preservesPitch", true);
  ["NETWORK_EMPTY", "NETWORK_IDLE", "NETWORK_LOADING", "NETWORK_NO_SOURCE"].forEach(function (n, i) { define(HTMLMediaElement, n, i); define(P, n, i); });
  ["HAVE_NOTHING", "HAVE_METADATA", "HAVE_CURRENT_DATA", "HAVE_FUTURE_DATA", "HAVE_ENOUGH_DATA"].forEach(function (n, i) { define(HTMLMediaElement, n, i); define(P, n, i); });
  handlers(P, "abort canplay canplaythrough durationchange emptied ended loadeddata loadedmetadata loadstart pause play playing progress ratechange seeked seeking stalled suspend timeupdate volumechange waiting encrypted");
  var V = HTMLVideoElement.prototype;
  getter(V, "videoWidth", function () { return state(this).width; });
  getter(V, "videoHeight", function () { return state(this).height; });
  getter(V, "poster", function () { var p = this.getAttribute("poster"); return p ? String(new URL(p, document.baseURI)) : ""; }, function (v) { this.setAttribute("poster", v); });
  define(V, "getVideoPlaybackQuality", function getVideoPlaybackQuality() { var s = ask(state(this)); return { creationTime: performance.now(), totalVideoFrames: s ? s.pictures + s.dropped : 0, droppedVideoFrames: s ? s.dropped : 0, corruptedVideoFrames: 0 }; });
  getter(V, "webkitDecodedFrameCount", function () { var s = ask(state(this)); return s ? s.pictures : 0; });
  getter(V, "webkitDroppedFrameCount", function () { var s = ask(state(this)); return s ? s.dropped : 0; });
  define(V, "requestPictureInPicture", function requestPictureInPicture() { return Promise.reject(failure("Picture-in-Picture is not available.", "NotSupportedError")); });

  // ---- MediaSource: the page itself sends the pieces
  class SourceBufferList extends EventTarget {
    constructor() { super(); this.length = 0; }
    [Symbol.iterator]() { return Array.prototype[Symbol.iterator].call(this); }
  }
  handlers(SourceBufferList.prototype, "addsourcebuffer removesourcebuffer");
  var add = function (l, b) { l[l.length++] = b; fireSoon(l, "addsourcebuffer"); };
  var drop = function (l, b) { var i = Array.prototype.indexOf.call(l, b); if (i < 0) return; for (; i + 1 < l.length; i++) l[i] = l[i + 1]; delete l[--l.length]; fireSoon(l, "removesourcebuffer"); };
  var secret = {};
  class SourceBuffer extends EventTarget {
    constructor(key, ms, type) {
      super();
      if (key !== secret) throw new TypeError("Illegal constructor");
      define(this, "_ms", ms); define(this, "_n", media("buffer", ms._id)); define(this, "_turn", 0); define(this, "_updating", false); define(this, "_offset", 0);
      this.mode = "segments"; this.appendWindowStart = 0; this.appendWindowEnd = Infinity; this.audioTracks = new TrackList(); this.videoTracks = new TrackList(); this.textTracks = new TrackList();
    }
    get updating() { return this._updating; }
    get timestampOffset() { return this._offset; }
    set timestampOffset(v) { this._ready(); this._offset = +v; }
    get buffered() {
      if (!this._ms) throw failure("Failed to read the 'buffered' property from 'SourceBuffer': This SourceBuffer has been removed from the parent media source.", "InvalidStateError");
      return new TimeRanges(this._ms._id ? media("ranges", this._ms._id, this._n) : []);
    }
    _ready() {
      if (!this._ms) throw failure("This SourceBuffer has been removed from the parent media source.", "InvalidStateError");
      if (this._updating) throw failure("This SourceBuffer is still processing an 'appendBuffer' or 'remove' operation.", "InvalidStateError");
      if (this._ms._state === "ended") this._ms._reopen();
    }
    _done(bad) {
      var b = this, turn = ++this._turn;
      this._updating = true;
      soon(function () { if (b._turn === turn) fire(b, "updatestart"); });
      soon(function () {
        if (b._turn !== turn) return;
        b._updating = false;
        fire(b, bad ? "error" : "update");
        fire(b, "updateend");
        if (bad && b._ms && b._ms._state === "open") b._ms.endOfStream("decode");
        else if (b._ms && b._ms._el) { fire(b._ms._el, "progress"); tick(b._ms._el); }
      });
    }
    appendBuffer(data) {
      this._ready();
      if (!data || (!ArrayBuffer.isView(data) && !(data instanceof ArrayBuffer))) throw new TypeError("Failed to execute 'appendBuffer' on 'SourceBuffer': The provided value is not of type '(ArrayBuffer or ArrayBufferView)'.");
      var ms = this._ms;
      if (ms._el && state(ms._el).error) throw failure("Failed to execute 'appendBuffer' on 'SourceBuffer': The HTMLMediaElement.error attribute is not null.", "InvalidStateError");
      var r = media("append", ms._id, this._n, data, this._offset, this.appendWindowStart, this.appendWindowEnd);
      if (r === -2) throw failure("Failed to execute 'appendBuffer' on 'SourceBuffer': The SourceBuffer is full, and cannot free space to append additional buffers.", "QuotaExceededError");
      if (r === 0 && Array.prototype.indexOf.call(ms.activeSourceBuffers, this) < 0) add(ms.activeSourceBuffers, this);
      this._done(r !== 0);
    }
    appendBufferAsync(data) { var b = this; return new Promise(function (y, n) { b.addEventListener("updateend", function () { y(); }, { once: true }); try { b.appendBuffer(data); } catch (e) { n(e); } }); }
    remove(from, to) {
      this._ready();
      if (!(from >= 0) || !(to > from)) throw new TypeError("Failed to execute 'remove' on 'SourceBuffer': The end value provided (" + to + ") must be greater than the start value provided (" + from + ").");
      media("remove", this._ms._id, this._n, from, to);
      this._done(false);
    }
    abort() {
      if (!this._ms) throw failure("This SourceBuffer has been removed from the parent media source.", "InvalidStateError");
      if (this._ms._state !== "open") throw failure("The parent media source is not open.", "InvalidStateError");
      media("reset", this._ms._id, this._n);
      if (this._updating) { this._turn++; this._updating = false; var b = this; soon(function () { fire(b, "abort"); fire(b, "updateend"); }); }
      this.appendWindowStart = 0; this.appendWindowEnd = Infinity;
    }
    changeType(t) { this._ready(); if (!support(t)) throw failure("The type provided ('" + t + "') is not supported.", "NotSupportedError"); media("reset", this._ms._id, this._n); }
  }
  handlers(SourceBuffer.prototype, "updatestart update updateend error abort");
  class MediaSource extends EventTarget {
    constructor() {
      super();
      define(this, "_state", "closed"); define(this, "_id", 0); define(this, "_el", null); define(this, "_live", null);
      this.sourceBuffers = new SourceBufferList(); this.activeSourceBuffers = new SourceBufferList();
    }
    static isTypeSupported(t) { return support(t) === 2; }
    static get canConstructInDedicatedWorker() { return false; }
    get readyState() { return this._state; }
    get duration() { var s = this._id ? media("state", this._id) : null; return this._state === "closed" || !s ? NaN : s[11]; }
    set duration(v) {
      v = +v;
      if (!(v >= 0)) throw new TypeError("Failed to set the 'duration' property on 'MediaSource': The value provided is negative or NaN.");
      if (this._state !== "open") throw failure("Failed to set the 'duration' property on 'MediaSource': The MediaSource's readyState is not 'open'.", "InvalidStateError");
      if (v !== this.duration) { media("duration", this._id, v); var el = this._el; soon(function () { if (el) tick(el); }); }
    }
    _attach(el, id) { this._el = el; this._id = id; this._state = "open"; fireSoon(this, "sourceopen"); }
    _detach() { this._state = "closed"; this._id = 0; this._el = null; for (var l of [this.sourceBuffers, this.activeSourceBuffers]) while (l.length) { var b = l[0]; drop(l, b); b._ms = null; } fireSoon(this, "sourceclose"); }
    _reopen() { this._state = "open"; media("complete", this._id, false); fireSoon(this, "sourceopen"); }
    addSourceBuffer(t) {
      if (String(t) === "") throw new TypeError("Failed to execute 'addSourceBuffer' on 'MediaSource': The type provided is empty.");
      if (!support(t)) throw failure("Failed to execute 'addSourceBuffer' on 'MediaSource': The type provided ('" + t + "') is unsupported.", "NotSupportedError");
      if (this._state !== "open") throw failure("Failed to execute 'addSourceBuffer' on 'MediaSource': The MediaSource's readyState is not 'open'.", "InvalidStateError");
      if (this.sourceBuffers.length >= 8) throw failure("This MediaSource has reached the limit of SourceBuffer objects it can handle.", "QuotaExceededError");
      var b = new SourceBuffer(secret, this, t);
      add(this.sourceBuffers, b);
      return b;
    }
    removeSourceBuffer(b) {
      if (Array.prototype.indexOf.call(this.sourceBuffers, b) < 0) throw failure("The SourceBuffer provided is not contained in this MediaSource.", "NotFoundError");
      media("remove", this._id, b._n, 0, Infinity);
      drop(this.activeSourceBuffers, b);
      drop(this.sourceBuffers, b);
      b._ms = null;
    }
    endOfStream(error) {
      if (this._state !== "open") throw failure("Failed to execute 'endOfStream' on 'MediaSource': The MediaSource's readyState is not 'open'.", "InvalidStateError");
      if (Array.prototype.some.call(this.sourceBuffers, function (b) { return b.updating; })) throw failure("Failed to execute 'endOfStream' on 'MediaSource': The 'updating' attribute is true on one or more of this MediaSource's SourceBuffers.", "InvalidStateError");
      this._state = "ended";
      fireSoon(this, "sourceended");
      if (error) { if (this._el) broken(this._el, state(this._el), error === "network" ? 2 : 3, "MEDIA_ELEMENT_ERROR: " + error); return; }
      media("complete", this._id, true);
      var el = this._el;
      soon(function () { if (el) tick(el); });
    }
    setLiveSeekableRange(a, b) { this._live = [a, b]; }
    clearLiveSeekableRange() { this._live = null; }
  }
  handlers(MediaSource.prototype, "sourceopen sourceended sourceclose");
  define(win, "SourceBufferList", SourceBufferList); define(win, "SourceBuffer", SourceBuffer); define(win, "MediaSource", MediaSource);
  var make = URL.createObjectURL, forget = URL.revokeObjectURL;
  define(URL, "createObjectURL", function createObjectURL(o) {
    if (!(o instanceof MediaSource)) return make.call(URL, o);
    var url = "blob:" + location.origin + "/" + crypto.randomUUID();
    sources[url] = o;
    return url;
  });
  define(URL, "revokeObjectURL", function revokeObjectURL(u) { if (sources[u]) delete sources[u]; else forget.call(URL, u); });
  define(win, "Audio", function Audio(src) { var a = document.createElement("audio"); a.preload = "auto"; if (src !== undefined) a.src = src; return a; });
  win.Audio.prototype = HTMLAudioElement.prototype;
  if (!navigator.requestMediaKeySystemAccess)
    define(Object.getPrototypeOf(navigator), "requestMediaKeySystemAccess", function requestMediaKeySystemAccess() { return Promise.reject(failure("Unsupported keySystem or supportedConfigurations.", "NotSupportedError")); });
})();
