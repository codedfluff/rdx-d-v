// web/prelude_net.js - fetch, Request, Response, Headers, XMLHttpRequest,
// AbortController and sendBeacon over the browser's background requests
// (web/net.c). Goes after prelude_dom.js in web/js_prelude.c.
(function () {
  "use strict";
  var win = globalThis, net = win.__rdxNet, netAbort = win.__rdxNetAbort, rawBytes = win.__rdxBytes, rawBuffer = win.__rdxBuffer, rawText = win.__rdxText;
  ["__rdxNet", "__rdxNetAbort", "__rdxBytes", "__rdxBuffer"].forEach(function (k) { delete win[k]; });
  var define = function (o, name, value) {
    if (o) Object.defineProperty(o, name, { value: value, writable: true, configurable: true, enumerable: false });
  };
  var failure = function (message, name) { return win.DOMException ? new DOMException(message, name) : Object.assign(new Error(message), { name: name }); };
  var absolute = function (url) { return String(new URL(String(url), win.document ? document.baseURI : location.href)); };

  // ---- aborting
  class AbortSignal extends EventTarget {
    constructor() { super(); this.aborted = false; this.reason = undefined; this.onabort = null; }
    throwIfAborted() { if (this.aborted) throw this.reason; }
    static abort(reason) { var s = new AbortSignal(); stop(s, reason); return s; }
    static timeout(ms) { var s = new AbortSignal(); setTimeout(function () { stop(s, failure("signal timed out", "TimeoutError")); }, ms); return s; }
    static any(signals) {
      var s = new AbortSignal(), list = Array.from(signals), done = list.find(function (x) { return x.aborted; });
      if (done) stop(s, done.reason);
      else list.forEach(function (x) { x.addEventListener("abort", function () { stop(s, x.reason); }, { once: true }); });
      return s;
    }
  }
  var stop = function (s, reason) {
    if (s.aborted) return;
    s.aborted = true;
    s.reason = reason === undefined ? failure("signal is aborted without reason", "AbortError") : reason;
    s.dispatchEvent(new Event("abort"));
  };
  class AbortController {
    constructor() { this.signal = new AbortSignal(); }
    abort(reason) { stop(this.signal, reason); }
  }
  define(win, "AbortSignal", AbortSignal);
  define(win, "AbortController", AbortController);

  // ---- headers
  class Headers {
    constructor(init) {
      define(this, "_h", {});
      if (init === undefined || init === null) return;
      if (init instanceof Headers) for (var k in init._h) this._h[k] = init._h[k];
      else if (typeof init[Symbol.iterator] === "function") for (var p of init) this.append(p[0], p[1]);
      else Object.keys(init).forEach(function (k) { this.append(k, init[k]); }, this);
    }
    append(k, v) { k = key(k); v = String(v).trim(); this._h[k] = has(this._h, k) ? this._h[k] + ", " + v : v; }
    set(k, v) { this._h[key(k)] = String(v).trim(); }
    get(k) { k = key(k); return has(this._h, k) ? this._h[k] : null; }
    has(k) { return has(this._h, key(k)); }
    delete(k) { delete this._h[key(k)]; }
    getSetCookie() { return []; }
    forEach(f, t) { Object.keys(this._h).sort().forEach(function (k) { f.call(t, this._h[k], k, this); }, this); }
    entries() { var h = this._h; return Object.keys(h).sort().map(function (k) { return [k, h[k]]; })[Symbol.iterator](); }
    keys() { return Object.keys(this._h).sort()[Symbol.iterator](); }
    values() { var h = this._h; return Object.keys(h).sort().map(function (k) { return h[k]; })[Symbol.iterator](); }
    [Symbol.iterator]() { return this.entries(); }
  }
  var has = function (o, k) { return Object.prototype.hasOwnProperty.call(o, k); };
  var key = function (k) {
    k = String(k);
    if (!/^[!#$%&'*+.^_`|~0-9A-Za-z-]+$/.test(k)) throw new TypeError("Invalid header name");
    return k.toLowerCase();
  };
  var flat = function (h) { var out = []; for (var k in h._h) out.push(k, h._h[k]); return out; };
  var parseHeaders = function (text, cross) {
    var h = new Headers(), expose = null;
    text.split("\r\n").slice(1).forEach(function (line) {
      var i = line.indexOf(":"), k = line.slice(0, i).trim();
      if (i > 0 && !/^set-cookie2?$/i.test(k)) h.append(k, line.slice(i + 1));
    });
    if (cross) { // (another site's reply: only the headers it lets others see)
      expose = (h.get("access-control-expose-headers") || "").toLowerCase().split(/\s*,\s*/);
      if (expose.indexOf("*") < 0)
        for (var k in h._h) if (!/^(cache-control|content-language|content-length|content-type|expires|last-modified|pragma)$/.test(k) && expose.indexOf(k) < 0) delete h._h[k];
    }
    return h;
  };
  define(win, "Headers", Headers);

  // ---- bodies: {text: the bytes as a string of them, type}
  var bytesOf = function (b) {
    if (b === null || b === undefined) return null;
    if (b instanceof URLSearchParams) return { text: b.toString(), type: "application/x-www-form-urlencoded;charset=UTF-8" };
    if (b instanceof Blob) return { text: b._text, type: b.type };
    if (b instanceof ArrayBuffer || ArrayBuffer.isView(b)) return { text: rawBytes(b), type: "" };
    if (win.FormData && b instanceof FormData) {
      var line = "----RDXFormBoundary" + Math.random().toString(36).slice(2) + Math.random().toString(36).slice(2), out = "";
      var quote = function (s) { return String(s).replace(/"/g, "%22").replace(/\r?\n/g, "%0A"); };
      b._e.forEach(function (p) {
        out += "--" + line + '\r\nContent-Disposition: form-data; name="' + quote(p[0]) + '"';
        if (p[1] instanceof Blob) out += '; filename="' + quote(p[1].name || "blob") + '"\r\nContent-Type: ' + (p[1].type || "application/octet-stream") + "\r\n\r\n" + p[1]._text + "\r\n";
        else out += "\r\n\r\n" + p[1] + "\r\n";
      });
      return { text: out + "--" + line + "--\r\n", type: "multipart/form-data; boundary=" + line };
    }
    return { text: String(b), type: "text/plain;charset=UTF-8" };
  };
  var textOf = function (buffer) { var s = rawText(buffer); return s.charCodeAt(0) === 0xFEFF ? s.slice(1) : s; };
  var empty = function () { return new ArrayBuffer(0); };
  // what Request and Response share: reading the body, once
  class Body {
    _take() {
      var me = this;
      if (this.bodyUsed) return Promise.reject(new TypeError("body stream already read"));
      if (this._stream) { // (a body made by the page's own stream, or one it started to read)
        if (this._stream.locked) return Promise.reject(new TypeError("body stream is locked"));
        var reader = this._stream.getReader(), parts = [], size = 0;
        define(this, "_read", true);
        return reader.read().then(function next(r) {
          if (r.done) {
            var all = new Uint8Array(size), at = 0;
            parts.forEach(function (p) { all.set(p, at); at += p.length; });
            return all.buffer;
          }
          var p = typeof r.value === "string" ? new Uint8Array(rawBuffer(r.value)) : r.value instanceof Uint8Array ? r.value : new Uint8Array(r.value.buffer || r.value);
          parts.push(p); size += p.length;
          return reader.read().then(next);
        });
      }
      if (this._b) define(this, "_read", true);
      return Promise.resolve(me._b || empty());
    }
    get bodyUsed() { return !!this._read; }
    get body() {
      if (this._stream) return this._stream;
      if (!this._b) return null;
      var me = this, b = this._b;
      define(this, "_stream", new ReadableStream({ pull: function (c) { define(me, "_read", true); if (b.byteLength) c.enqueue(new Uint8Array(b)); c.close(); } }, { highWaterMark: 0 }));
      return this._stream;
    }
    arrayBuffer() { return this._take(); }
    bytes() { return this._take().then(function (b) { return new Uint8Array(b); }); }
    text() { return this._take().then(textOf); }
    json() { return this._take().then(function (b) { return JSON.parse(textOf(b)); }); }
    blob() { var type = this.headers.get("content-type") || ""; return this._take().then(function (b) { return new Blob([b], { type: type }); }); }
    formData() {
      return this.text().then(function (s) { var f = new FormData(); new URLSearchParams(s).forEach(function (v, k) { f.append(k, v); }); return f; });
    }
  }
  var setBody = function (o, body) {
    define(o, "_b", null); define(o, "_stream", null); define(o, "_read", false);
    if (win.ReadableStream && body instanceof ReadableStream) { define(o, "_stream", body); return; }
    var b = bytesOf(body);
    if (!b) return;
    define(o, "_b", rawBuffer(b.text));
    if (b.type && !o.headers.has("content-type")) o.headers.set("content-type", b.type);
  };

  class Request extends Body {
    constructor(input, init) {
      super();
      var from = input instanceof Request ? input : null;
      init = init || {};
      this.url = from ? from.url : absolute(input);
      var method = String(init.method || (from ? from.method : "GET"));
      this.method = /^(get|head|post|put|delete|options)$/i.test(method) ? method.toUpperCase() : method;
      this.headers = new Headers(init.headers !== undefined ? init.headers : from ? from.headers : undefined);
      this.mode = init.mode || (from ? from.mode : "cors");
      this.credentials = init.credentials || (from ? from.credentials : "same-origin");
      this.cache = init.cache || (from ? from.cache : "default");
      this.redirect = init.redirect || (from ? from.redirect : "follow");
      this.referrer = init.referrer !== undefined ? String(init.referrer) : "about:client";
      this.referrerPolicy = init.referrerPolicy || "";
      this.integrity = init.integrity || "";
      this.keepalive = !!init.keepalive;
      this.destination = "";
      this.signal = init.signal || (from ? from.signal : new AbortSignal());
      var body = init.body !== undefined ? init.body : from && !from._stream ? from._b : from ? from._stream : null;
      if (body !== null && body !== undefined && /^(GET|HEAD)$/.test(this.method)) throw new TypeError("Failed to construct 'Request': Request with GET/HEAD method cannot have body.");
      setBody(this, body);
    }
    clone() { return new Request(this); }
  }
  class Response extends Body {
    constructor(body, init) {
      super();
      init = init || {};
      var status = init.status === undefined ? 200 : +init.status;
      if (!(status >= 200 && status <= 599)) throw new RangeError("Failed to construct 'Response': The status provided (" + init.status + ") is outside the range [200, 599].");
      this.type = "default"; this.url = ""; this.redirected = false;
      this.status = status; this.ok = status >= 200 && status < 300;
      this.statusText = init.statusText === undefined ? "" : String(init.statusText);
      this.headers = new Headers(init.headers);
      setBody(this, body);
    }
    clone() {
      if (this.bodyUsed) throw new TypeError("Failed to execute 'clone' on 'Response': Response body is already used");
      var r = Object.create(Response.prototype);
      for (var k in this) if (has(this, k)) r[k] = this[k];
      r.headers = new Headers(this.headers);
      define(r, "_b", this._b); define(r, "_stream", null); define(r, "_read", false);
      if (this._stream && !this._b) { var two = this._stream.tee(); define(this, "_stream", two[0]); define(r, "_stream", two[1]); }
      return r;
    }
    static error() { return made("error", 0, "", new Headers(), null); }
    static json(v, init) { var r = new Response(JSON.stringify(v), init); if (!init || !init.headers || !new Headers(init.headers).has("content-type")) r.headers.set("content-type", "application/json"); return r; }
    static redirect(url, status) { return made("default", status || 302, "", new Headers({ location: absolute(url) }), null); }
  }
  var made = function (type, status, url, headers, buffer) {
    var r = Object.create(Response.prototype);
    r.type = type; r.url = url; r.redirected = false; r.status = status; r.ok = status >= 200 && status < 300;
    r.statusText = words[status] || ""; r.headers = headers;
    define(r, "_b", buffer); define(r, "_stream", null); define(r, "_read", false);
    return r;
  };
  var words = { 200: "OK", 201: "Created", 202: "Accepted", 204: "No Content", 206: "Partial Content", 304: "Not Modified", 400: "Bad Request",
    401: "Unauthorized", 403: "Forbidden", 404: "Not Found", 429: "Too Many Requests", 500: "Internal Server Error", 502: "Bad Gateway", 503: "Service Unavailable" };
  define(win, "Request", Request);
  define(win, "Response", Response);

  // data: addresses
  var fromData = function (url) {
    var m = /^data:([^,]*),([\s\S]*)$/i.exec(url.split("#")[0]);
    if (!m) return null;
    var base64 = /;\s*base64\s*$/i.test(m[1]), type = m[1].replace(/;\s*base64\s*$/i, "") || "text/plain;charset=US-ASCII", text = m[2];
    if (base64) text = atob(decodeURIComponent(text));
    else text = text.replace(/%([0-9a-f]{2})/gi, "\u0001$1");
    var out = [];
    if (base64) for (var i = 0; i < text.length; i++) out.push(text.charCodeAt(i));
    else {
      var u = new Uint8Array(rawBuffer(text));
      for (var j = 0; j < u.length; j++) if (u[j] === 1) { out.push(parseInt(String.fromCharCode(u[j + 1], u[j + 2]), 16)); j += 2; } else out.push(u[j]);
    }
    return { type: type, buffer: new Uint8Array(out).buffer };
  };
  var modes = { cors: 0, "no-cors": 1, "same-origin": 2 };
  var copies = ["default", "no-store", "reload", "no-cache", "force-cache", "only-if-cached"];

  define(win, "fetch", function fetch(input, init) {
    return new Promise(function (done, fail) {
      var q = new Request(input, init), signal = q.signal, id = 0;
      if (signal.aborted) throw signal.reason;
      var data = /^data:/i.test(q.url) && fromData(q.url);
      if (data) return done(made("basic", 200, q.url, new Headers({ "content-type": data.type }), data.buffer));
      var go = function (text) {
        id = net(q.url, q.method, flat(q.headers), text, (modes[q.mode] || 0) + 16 * Math.min(4, Math.max(0, copies.indexOf(q.cache))), q.credentials === "include" || q.mode === "no-cors", function (r) {
          signal.removeEventListener("abort", onabort);
          if (typeof r === "string") return fail(new TypeError("Failed to fetch"));
          if (r[4] && q.mode === "no-cors") return done(made("opaque", 0, "", new Headers(), null));
          var a = made(r[4] ? "cors" : "basic", r[0], r[1], parseHeaders(r[2], r[4]), r[0] === 204 || r[0] === 304 ? null : r[3]);
          a.redirected = r[1].split("#")[0] !== q.url.split("#")[0];
          done(a);
        });
        if (!id) fail(new TypeError("Failed to fetch"));
      };
      var onabort = function () { if (id) netAbort(id); fail(signal.reason); };
      signal.addEventListener("abort", onabort, { once: true });
      if (q._stream) q.arrayBuffer().then(function (b) { if (!signal.aborted) go(rawBytes(b)); }, fail);
      else go(q._b ? rawBytes(q._b) : null);
    });
  });

  // ---- XMLHttpRequest
  class XMLHttpRequestEventTarget extends EventTarget {
    constructor() { super(); this.onloadstart = this.onprogress = this.onabort = this.onerror = this.onload = this.ontimeout = this.onloadend = null; }
  }
  class XMLHttpRequestUpload extends XMLHttpRequestEventTarget {}
  class XMLHttpRequest extends XMLHttpRequestEventTarget {
    constructor() {
      super();
      define(this, "_s", { state: 0, type: "", headers: new Headers(), reply: null, id: 0, timer: 0, async: true, credentials: false, timeout: 0 });
      define(this, "_upload", new XMLHttpRequestUpload());
      this.onreadystatechange = null;
    }
    get upload() { return this._upload; }
    get readyState() { return this._s.state; }
    get withCredentials() { return this._s.credentials; }
    set withCredentials(v) { this._s.credentials = !!v; }
    get timeout() { return this._s.timeout; }
    set timeout(v) { this._s.timeout = +v || 0; }
    get responseType() { return this._s.type; }
    set responseType(v) { v = String(v); if (/^(|text|json|blob|arraybuffer|document)$/.test(v)) this._s.type = v; }
    get status() { var r = this._s.reply; return r ? r.status : 0; }
    get statusText() { var r = this._s.reply; return r ? words[r.status] || "" : ""; }
    get responseURL() { var r = this._s.reply; return r ? r.url.split("#")[0] : ""; }
    get responseXML() { return null; }
    get responseText() {
      var s = this._s;
      if (s.type && s.type !== "text") throw failure("Failed to read the 'responseText' property from 'XMLHttpRequest': The value is only accessible if the object's 'responseType' is '' or 'text'", "InvalidStateError");
      if (!s.reply || s.state < 3) return "";
      return s.text === undefined ? s.text = textOf(s.reply.buffer) : s.text;
    }
    get response() {
      var s = this._s;
      if (!s.type || s.type === "text") return this.responseText;
      if (s.state !== 4 || !s.reply) return null;
      if (s.made === undefined) {
        s.made = null;
        if (s.type === "arraybuffer") s.made = s.reply.buffer;
        else if (s.type === "blob") s.made = new Blob([s.reply.buffer], { type: s.mime || s.reply.headers.get("content-type") || "" });
        else if (s.type === "json") try { s.made = JSON.parse(textOf(s.reply.buffer)); } catch (e) {}
      }
      return s.made;
    }
    open(method, url, async) {
      var s = this._s;
      this.abort();
      s.method = /^(get|head|post|put|delete|options)$/i.test(method) ? String(method).toUpperCase() : String(method);
      s.url = absolute(url); s.headers = new Headers(); s.reply = null; s.text = s.made = undefined; s.async = async === undefined || !!async; s.sent = false;
      s.state = 1;
      this.dispatchEvent(new Event("readystatechange"));
    }
    setRequestHeader(k, v) {
      if (this._s.state !== 1 || this._s.sent) throw failure("Failed to execute 'setRequestHeader' on 'XMLHttpRequest': The object's state must be OPENED.", "InvalidStateError");
      this._s.headers.append(k, v);
    }
    overrideMimeType(m) { this._s.mime = String(m); }
    getResponseHeader(k) { var r = this._s.reply; return r && this._s.state > 1 ? r.headers.get(k) : null; }
    getAllResponseHeaders() { var r = this._s.reply, out = ""; if (r) r.headers.forEach(function (v, k) { out += k + ": " + v + "\r\n"; }); return out; }
    send(body) {
      var me = this, s = this._s;
      if (s.state !== 1 || s.sent) throw failure("Failed to execute 'send' on 'XMLHttpRequest': The object's state must be OPENED.", "InvalidStateError");
      var b = /^(GET|HEAD)$/.test(s.method) ? null : bytesOf(body);
      if (b && b.type && !s.headers.has("content-type")) s.headers.set("content-type", b.type);
      s.sent = true;
      var data = /^data:/i.test(s.url) && fromData(s.url);
      var finish = function (r) {
        clearTimeout(s.timer);
        s.id = 0;
        if (typeof r === "string" || !r) return me._fail("error");
        s.reply = { status: r[0], url: r[1], headers: parseHeaders(r[2], r[4]), buffer: r[3] };
        var size = r[3].byteLength, steps = { lengthComputable: true, loaded: size, total: size };
        if (b) { me._upload.dispatchEvent(new ProgressEvent("progress", steps)); me._upload.dispatchEvent(new ProgressEvent("load", steps)); me._upload.dispatchEvent(new ProgressEvent("loadend", steps)); }
        var current = s.reply;
        for (var state = s.async ? 2 : 4; state <= 4; state++) {
          if (state === 3 && !size) continue;
          s.state = state;
          if (state === 4 && s.async) me.dispatchEvent(new ProgressEvent("progress", steps));
          me.dispatchEvent(new Event("readystatechange"));
          if (s.reply !== current) return; // (a handler started it again)
        }
        me.dispatchEvent(new ProgressEvent("load", steps));
        if (s.reply === current) me.dispatchEvent(new ProgressEvent("loadend", steps));
      };
      var args = [s.url, s.method, flat(s.headers), b ? b.text : null, 0, s.credentials];
      if (!s.async) {
        var r = data ? [200, s.url, "\r\ncontent-type: " + data.type, data.buffer, false] : net.apply(null, args);
        if (typeof r === "string" || !r) { s.state = 4; throw failure("Failed to execute 'send' on 'XMLHttpRequest': Failed to load '" + s.url + "'.", "NetworkError"); }
        return finish(r);
      }
      this.dispatchEvent(new ProgressEvent("loadstart", { loaded: 0, total: 0 }));
      if (b) this._upload.dispatchEvent(new ProgressEvent("loadstart", { loaded: 0, total: b.text.length }));
      if (s.state !== 1 || !s.sent) return;
      if (data) { setTimeout(function () { finish([200, s.url, "\r\ncontent-type: " + data.type, data.buffer, false]); }, 0); return; }
      args.push(finish);
      s.id = net.apply(null, args);
      if (!s.id) setTimeout(function () { finish(""); }, 0);
      else if (s.timeout) s.timer = setTimeout(function () { if (s.id) { netAbort(s.id); me._fail("timeout"); } }, s.timeout);
    }
    _fail(kind) {
      var s = this._s;
      s.id = 0; s.sent = false; s.reply = null; s.state = 4;
      this.dispatchEvent(new Event("readystatechange"));
      this.dispatchEvent(new ProgressEvent(kind, { loaded: 0, total: 0 }));
      this.dispatchEvent(new ProgressEvent("loadend", { loaded: 0, total: 0 }));
    }
    abort() {
      var s = this._s, busy = s.id;
      clearTimeout(s.timer);
      if (busy) { netAbort(busy); this._fail("abort"); }
      if (s.state === 4) { s.state = 0; s.reply = null; }
    }
  }
  ["UNSENT", "OPENED", "HEADERS_RECEIVED", "LOADING", "DONE"].forEach(function (n, i) { define(XMLHttpRequest, n, i); define(XMLHttpRequest.prototype, n, i); });
  Object.defineProperty(XMLHttpRequest.prototype, Symbol.toStringTag, { value: "XMLHttpRequest", configurable: true });
  define(win, "XMLHttpRequestEventTarget", XMLHttpRequestEventTarget);
  define(win, "XMLHttpRequestUpload", XMLHttpRequestUpload);
  define(win, "XMLHttpRequest", XMLHttpRequest);

  // ---- WebSocket and EventSource (web/socket.c)
  var socket = win.__rdxSocket, socketSend = win.__rdxSocketSend, textBytes = new TextEncoder();
  delete win.__rdxSocket; delete win.__rdxSocketSend;
  var named = function (c, names) { names.forEach(function (n, i) { [c, c.prototype].forEach(function (o) { Object.defineProperty(o, n, { value: i, enumerable: true }); }); }); };
  class WebSocket extends EventTarget {
    constructor(url, protocols) {
      if (!arguments.length) throw new TypeError("Failed to construct 'WebSocket': 1 argument required, but only 0 present.");
      super();
      var at, list = protocols === undefined ? [] : typeof protocols === "string" ? [protocols] : Array.from(protocols, String), said = "Failed to construct 'WebSocket': ", me = this;
      try { at = new URL(String(url), win.document ? document.baseURI : location.href); } catch (e) { throw failure(said + "The URL '" + url + "' is invalid.", "SyntaxError"); }
      if (at.protocol === "http:") at = new URL("ws:" + at.href.slice(5));
      else if (at.protocol === "https:") at = new URL("wss:" + at.href.slice(6));
      if (at.protocol !== "ws:" && at.protocol !== "wss:") throw failure(said + "The URL's scheme must be either 'http', 'https', 'ws', or 'wss'. '" + at.protocol.slice(0, -1) + "' is not allowed.", "SyntaxError");
      if (at.hash || /#$/.test(at.href)) throw failure(said + "The URL contains a fragment identifier ('" + at.hash.slice(1) + "'). Fragment identifiers are not allowed in WebSocket URLs.", "SyntaxError");
      list.forEach(function (p, i) { if (!/^[!#$%&'*+\-.^_`|~0-9A-Za-z]+$/.test(p) || list.indexOf(p) !== i) throw failure(said + "The subprotocol '" + p + "' is " + (list.indexOf(p) !== i ? "duplicated." : "invalid."), "SyntaxError"); });
      if (at.protocol === "ws:" && location.protocol === "https:" && !/^(localhost|127\.\d+\.\d+\.\d+)$/.test(at.hostname)) throw failure(said + "An insecure WebSocket connection may not be initiated from a page loaded over HTTPS.", "SecurityError");
      define(this, "_s", { url: at.href, state: 0, protocol: "", binary: "blob", id: 0, waiting: 0, asked: list });
      this.onopen = this.onmessage = this.onerror = this.onclose = null;
      this._s.id = socket(at.href, list.length ? "Sec-WebSocket-Protocol: " + list.join(", ") + "\r\n" : "", false, true, function (kind, data, code) { me._came(kind, data, code); });
      if (!this._s.id) setTimeout(function () { me._came(3, "0", 1006); }, 0);
    }
    get url() { return this._s.url; }
    get readyState() { return this._s.state; }
    get protocol() { return this._s.protocol; }
    get extensions() { return ""; }
    get bufferedAmount() { var s = this._s; return s.state === 1 ? socketSend(s.id, "", 0) : s.waiting; }
    get binaryType() { return this._s.binary; }
    set binaryType(v) { if (v === "blob" || v === "arraybuffer") this._s.binary = v; }
    send(data) {
      var s = this._s;
      if (!arguments.length) throw new TypeError("Failed to execute 'send' on 'WebSocket': 1 argument required, but only 0 present.");
      if (s.state === 0) throw failure("Failed to execute 'send' on 'WebSocket': Still in CONNECTING state.", "InvalidStateError");
      var bytes = data instanceof Blob ? data._text : data instanceof ArrayBuffer || ArrayBuffer.isView(data) ? rawBytes(data) : null;
      if (bytes === null) data = String(data);
      if (s.state === 1) socketSend(s.id, bytes === null ? data : bytes, bytes === null ? 1 : 2);
      else s.waiting += bytes === null ? textBytes.encode(data).length : bytes.length;
    }
    close(code, reason) {
      var s = this._s, why = reason === undefined ? "" : String(reason);
      if (code !== undefined) {
        code = Math.min(Math.max(Math.round(+code) || 0, 0), 65535);
        if (code !== 1000 && !(code >= 3000 && code <= 4999)) throw failure("Failed to execute 'close' on 'WebSocket': The close code must be either 1000, or between 3000 and 4999. " + code + " is neither.", "InvalidAccessError");
      }
      why = textBytes.encode(why);
      if (why.length > 123) throw failure("Failed to execute 'close' on 'WebSocket': The close reason must not be greater than 123 UTF-8 bytes.", "SyntaxError");
      if (s.state >= 2) return;
      if (s.state === 0) { var me = this; s.state = 2; if (s.id) socketSend(s.id, "", -1); setTimeout(function () { me._came(3, "0", 1006); }, 0); return; }
      s.waiting = this.bufferedAmount;
      s.state = 2;
      if (code === undefined && why.length) code = 1000;
      var b = new Uint8Array(code === undefined ? 0 : 2 + why.length);
      if (code !== undefined) { b[0] = code >> 8; b[1] = code; b.set(why, 2); }
      socketSend(s.id, b, 8);
    }
    _came(kind, data, code) {
      var s = this._s;
      if (s.state === 3) return;
      if (kind === 0) {
        if (data ? s.asked.indexOf(data) < 0 : s.asked.length && data) { socketSend(s.id, "", -1); return this._came(3, "0", 1006); }
        s.state = 1; s.protocol = data;
        this.dispatchEvent(new Event("open"));
      } else if (kind === 3) {
        var broke = data[0] === "0", clean = data[0] === "1";
        if (broke && s.state < 2) console.log("WebSocket connection to '" + s.url + "' failed: " + (data.slice(1) || "the connection was lost"));
        s.state = 3;
        if (broke) this.dispatchEvent(new Event("error"));
        this.dispatchEvent(new CloseEvent("close", { wasClean: clean, code: code, reason: clean ? data.slice(1) : "" }));
      } else if (s.state === 1) this.dispatchEvent(new MessageEvent("message", { data: kind === 1 ? data : s.binary === "blob" ? new Blob([data]) : data, origin: s.url.split("/").slice(0, 3).join("/") }));
    }
  }
  named(WebSocket, ["CONNECTING", "OPEN", "CLOSING", "CLOSED"]);
  Object.defineProperty(WebSocket.prototype, Symbol.toStringTag, { value: "WebSocket", configurable: true });
  define(win, "WebSocket", WebSocket);

  class EventSource extends EventTarget {
    constructor(url, options) {
      if (!arguments.length) throw new TypeError("Failed to construct 'EventSource': 1 argument required, but only 0 present.");
      super();
      var at;
      try { at = absolute(url); } catch (e) { throw failure("Failed to construct 'EventSource': Cannot open an EventSource to '" + url + "'. The URL is invalid.", "SyntaxError"); }
      define(this, "_s", { url: at, state: 0, cookies: !!(options && options.withCredentials), id: 0, last: "", retry: 3000, timer: 0 });
      this.onopen = this.onmessage = this.onerror = null;
      this._ask();
    }
    get url() { return this._s.url; }
    get readyState() { return this._s.state; }
    get withCredentials() { return this._s.cookies; }
    close() { var s = this._s; clearTimeout(s.timer); s.state = 2; if (s.id) socketSend(s.id, "", -1); s.id = 0; }
    _ask() {
      var s = this._s, me = this, decode = new TextDecoder(), rest = "", data = "", type = "", id = s.last, origin = "", first = true, cut = false;
      var line = function (l) {
        if (!l) {
          s.last = id;
          var d = data, t = type;
          data = type = "";
          if (d && s.state === 1) me.dispatchEvent(new MessageEvent(t || "message", { data: d.slice(0, -1), origin: origin, lastEventId: id }));
          return;
        }
        var c = l.indexOf(":"), k = c < 0 ? l : l.slice(0, c), v = c < 0 ? "" : l.slice(l[c + 1] === " " ? c + 2 : c + 1);
        if (k === "data") data += v + "\n";
        else if (k === "event") type = v;
        else if (k === "id") { if (v.indexOf("\0") < 0) id = v; }
        else if (k === "retry" && /^\d+$/.test(v)) s.retry = +v;
      };
      s.state = 0;
      s.id = socket(s.url, s.last ? "Last-Event-ID: " + s.last + "\r\n" : "", true, s.cookies, function (kind, got, code) {
        if (kind === 0) { origin = new URL(got).origin; s.state = 1; me.dispatchEvent(new Event("open")); }
        else if (kind === 2) {
          got = decode.decode(got, { stream: true });
          if (first && got) { first = false; if (got[0] === "\ufeff") got = got.slice(1); }
          if (cut && got[0] === "\n") got = got.slice(1);
          if (got) cut = got[got.length - 1] === "\r";
          var lines = (rest + got).split(/\r\n|\r|\n/);
          rest = lines.pop();
          for (var i = 0; i < lines.length && s.state !== 2; i++) line(lines[i]);
        } else if (kind === 3 && s.state !== 2) {
          s.id = 0;
          s.state = code === 1000 ? 2 : 0;
          if (!s.state) s.timer = setTimeout(function () { me._ask(); }, s.retry);
          me.dispatchEvent(new Event("error"));
        }
      });
      if (!s.id) { s.state = 2; setTimeout(function () { me.dispatchEvent(new Event("error")); }, 0); }
    }
  }
  named(EventSource, ["CONNECTING", "OPEN", "CLOSED"]);
  Object.defineProperty(EventSource.prototype, Symbol.toStringTag, { value: "EventSource", configurable: true });
  define(win, "EventSource", EventSource);

  if (win.navigator) define(navigator, "sendBeacon", function sendBeacon(url, data) {
    var b = bytesOf(data);
    return net(absolute(url), "POST", b && b.type ? ["content-type", b.type] : [], b ? b.text : null, 1, true, function () {}) > 0;
  });
})();
