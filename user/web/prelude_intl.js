// web/prelude_intl.js - Intl, in English only: numbers, dates, plurals,
// lists and the rest, and the toLocaleString methods that use them.
// Goes after prelude_dom.js in web/js_prelude.c (tools/genprelude.py).
(function () {
  "use strict";
  var win = window;
  if (win.Intl && win.Intl.NumberFormat) return;
  var group = function (s) { return s.replace(/\B(?=(\d{3})+(?!\d))/g, ","); };
  var symbols = { USD: "$", EUR: "€", GBP: "£", JPY: "¥", INR: "₹", KRW: "₩", BRL: "R$", CAD: "CA$", AUD: "A$" };
  var locales = function (l) { return l === undefined || l === null ? [] : (Array.isArray(l) ? l : [l]).map(String); };
  var base = function (name, proto, defaults) {
    var C = { [name]: function (l, o) {
      if (!(this instanceof C)) return new C(l, o);
      Object.defineProperty(this, "_o", { value: Object.assign({ locale: locales(l)[0] || "en-US" }, defaults, o) });
      if (proto.setup) proto.setup.call(this, this._o);
    } }[name];
    C.supportedLocalesOf = function (l) { return locales(l).filter(function (x) { return /^en/i.test(x); }); };
    C.prototype.resolvedOptions = function () { return Object.assign({}, this._o); };
    Object.defineProperty(C.prototype, Symbol.toStringTag, { value: "Intl." + name, configurable: true });
    for (var k in proto) if (k !== "setup") C.prototype[k] = proto[k];
    return C;
  };
  var join = function (parts) { return parts.map(function (p) { return p.value; }).join(""); };
  var bound = function (me, name, f) { Object.defineProperty(me, name, { value: f, configurable: true, writable: true }); };

  // ---- numbers
  var small = { kilobyte: "kB", megabyte: "MB", gigabyte: "GB", second: "sec", minute: "min", hour: "hr", kilometer: "km", meter: "m", celsius: "°C" };
  var NumberFormat = base("NumberFormat", {
    setup: function (o) {
      var cur = o.style === "currency", digits = cur ? (o.currency === "JPY" || o.currency === "KRW" ? 0 : 2) : 0, me = this;
      if (o.maximumFractionDigits === undefined) o.maximumFractionDigits = Math.max(o.minimumFractionDigits || 0, cur ? digits : o.style === "percent" || o.notation === "compact" ? 0 : 3);
      if (o.minimumFractionDigits === undefined) o.minimumFractionDigits = cur ? Math.min(digits, o.maximumFractionDigits) : 0;
      bound(this, "format", function (n) { return join(me.formatToParts(n)); });
    },
    formatToParts: function (n) {
      var o = this._o, parts = [], suffix = "", big = typeof n === "bigint";
      if (!big) n = +n;
      if (n !== n) return [{ type: "nan", value: "NaN" }];
      var neg = n < 0, a = neg ? -n : n, max = o.maximumFractionDigits, min = o.minimumFractionDigits, text;
      if (o.style === "percent") a *= 100;
      if (o.notation === "compact") {
        var units = o.compactDisplay === "long" ? [[1e12, " trillion"], [1e9, " billion"], [1e6, " million"], [1e3, " thousand"]] : [[1e12, "T"], [1e9, "B"], [1e6, "M"], [1e3, "K"]];
        a = Number(a);
        for (var i = 0; i < 4; i++) if (a >= units[i][0] * 0.9995) { a /= units[i][0]; suffix = units[i][1]; break; }
        if (!o.maximumSignificantDigits) max = Math.max(max, a < 99.5 && suffix && a < 10 ? 1 : 0);
      }
      if (big) text = String(a);
      else if (a === Infinity) text = "∞";
      else if (o.maximumSignificantDigits) {
        text = String(+a.toPrecision(Math.min(21, o.maximumSignificantDigits)));
        if (/e/.test(text)) text = a.toFixed(0);
      } else {
        text = a.toFixed(Math.min(max, 20));
        if (text.indexOf(".") >= 0) {
          while (text.length - text.indexOf(".") - 1 > min && /0$/.test(text)) text = text.slice(0, -1);
          text = text.replace(/\.$/, "");
        }
      }
      var ip = text.split(".")[0], fp = text.split(".")[1];
      while (ip.length < (o.minimumIntegerDigits || 1)) ip = "0" + ip;
      if (neg && Number(text) !== 0) parts.push({ type: "minusSign", value: "-" });
      else if (o.signDisplay === "always" || (o.signDisplay === "exceptZero" && Number(text))) parts.push({ type: "plusSign", value: "+" });
      if (o.style === "currency") parts.push({ type: "currency", value: o.currencyDisplay === "code" ? o.currency + " " : symbols[o.currency] || o.currency + " " });
      (o.useGrouping === false ? ip : group(ip)).split(",").forEach(function (g, i) {
        if (i) parts.push({ type: "group", value: "," });
        parts.push({ type: "integer", value: g });
      });
      if (fp) { parts.push({ type: "decimal", value: "." }); parts.push({ type: "fraction", value: fp }); }
      if (suffix) parts.push({ type: "compact", value: suffix });
      if (o.style === "percent") parts.push({ type: "percentSign", value: "%" });
      if (o.style === "unit") {
        if (o.unit === "percent") parts.push({ type: "percentSign", value: "%" });
        else parts.push({ type: "unit", value: " " + (o.unitDisplay !== "long" && small[o.unit] || o.unit + (Number(text) === 1 ? "" : "s")) });
      }
      return parts;
    }
  }, { numberingSystem: "latn", style: "decimal", notation: "standard", useGrouping: "auto", signDisplay: "auto" });

  // ---- dates
  var months = "January February March April May June July August September October November December".split(" ");
  var days = "Sunday Monday Tuesday Wednesday Thursday Friday Saturday".split(" ");
  var two = function (n) { return n < 10 ? "0" + n : String(n); };
  var DateTimeFormat = base("DateTimeFormat", {
    setup: function (o) {
      var me = this;
      o.timeZone = o.timeZone || "UTC";
      if (o.dateStyle) {
        if (o.dateStyle === "full") o.weekday = "long";
        o.year = o.dateStyle === "short" ? "2-digit" : "numeric";
        o.month = o.dateStyle === "short" ? "numeric" : o.dateStyle === "medium" ? "short" : "long";
        o.day = "numeric";
      }
      if (o.timeStyle) { o.hour = "numeric"; o.minute = "2-digit"; if (o.timeStyle !== "short") o.second = "2-digit"; }
      if (!o.weekday && !o.year && !o.month && !o.day && !o.hour && !o.minute && !o.second) o.year = o.month = o.day = "numeric";
      bound(this, "format", function (d) { return join(me.formatToParts(d)); });
    },
    formatToParts: function (d) {
      d = d === undefined ? new Date() : new Date(d);
      if (isNaN(d.getTime())) throw new RangeError("Invalid time value");
      var o = this._o, parts = [], put = function (t, v) { parts.push({ type: t, value: String(v) }); }, lit = function (v) { if (parts.length) put("literal", v); };
      if (o.weekday) put("weekday", days[d.getDay()].slice(0, o.weekday === "long" ? 9 : o.weekday === "short" ? 3 : 1));
      var year = o.year && (o.year === "2-digit" ? two(d.getFullYear() % 100) : d.getFullYear());
      if (o.month === "long" || o.month === "short" || o.month === "narrow") {
        if (o.weekday) lit(", ");
        put("month", o.month === "long" ? months[d.getMonth()] : months[d.getMonth()].slice(0, o.month === "short" ? 3 : 1));
        if (o.day) { lit(" "); put("day", o.day === "2-digit" ? two(d.getDate()) : d.getDate()); }
        if (year) { lit(o.day ? ", " : " "); put("year", year); }
      } else {
        var first = true, next = function (t, v) { if (first) lit(", "); else lit("/"); first = false; put(t, v); };
        if (o.month) next("month", o.month === "2-digit" ? two(d.getMonth() + 1) : d.getMonth() + 1);
        if (o.day) next("day", o.day === "2-digit" ? two(d.getDate()) : d.getDate());
        if (year) next("year", year);
      }
      if (o.hour || o.minute || o.second) {
        lit(", ");
        var h = d.getHours(), h12 = o.hour12 !== false && o.hourCycle !== "h23" && o.hourCycle !== "h24", any = false;
        if (o.hour) { var v = h12 ? h % 12 || 12 : h; put("hour", o.hour === "2-digit" || !h12 ? two(v) : v); any = true; }
        if (o.minute) { if (any) lit(":"); put("minute", any || o.minute === "2-digit" ? two(d.getMinutes()) : d.getMinutes()); any = true; }
        if (o.second) { if (any) lit(":"); put("second", any || o.second === "2-digit" ? two(d.getSeconds()) : d.getSeconds()); }
        if (o.hour && h12) { lit(" "); put("dayPeriod", h < 12 ? "AM" : "PM"); }
        if (o.timeZoneName) { lit(" "); put("timeZoneName", "UTC"); }
      }
      return parts;
    },
    formatRange: function (a, b) { return this.format(a) + " – " + this.format(b); }
  }, { calendar: "gregory", numberingSystem: "latn" });

  // ---- words
  var plural = function (n, ordinal) {
    n = Math.abs(n);
    if (!ordinal) return n === 1 ? "one" : "other";
    var t = n % 10, h = n % 100;
    return t === 1 && h !== 11 ? "one" : t === 2 && h !== 12 ? "two" : t === 3 && h !== 13 ? "few" : "other";
  };
  var PluralRules = base("PluralRules", { select: function (n) { return plural(+n, this._o.type === "ordinal"); } }, { type: "cardinal" });
  var Collator = base("Collator", { setup: function (o) {
    bound(this, "compare", function (a, b) {
      a = String(a); b = String(b);
      if (o.sensitivity === "base" || o.sensitivity === "accent") { a = a.toLowerCase(); b = b.toLowerCase(); }
      if (o.numeric) {
        var x = a.match(/\d+|\D+/g) || [], y = b.match(/\d+|\D+/g) || [];
        for (var i = 0; i < x.length && i < y.length; i++) {
          var p = +x[i], q = +y[i];
          if (p === p && q === q) { if (p !== q) return p < q ? -1 : 1; } else if (x[i] !== y[i]) return x[i].localeCompare(y[i]);
        }
        return x.length - y.length;
      }
      return a.localeCompare(b);
    });
  } }, { usage: "sort", sensitivity: "variant" });
  var RelativeTimeFormat = base("RelativeTimeFormat", {
    format: function (n, unit) {
      unit = String(unit).replace(/s$/, "");
      if (this._o.numeric === "auto" && Math.abs(n) <= 1 && n === Math.round(n)) {
        if (unit === "day") return n ? n > 0 ? "tomorrow" : "yesterday" : "today";
        if (unit === "second") { if (n === 0) return "now"; } else if (n === 0 || (unit !== "minute" && unit !== "hour")) return (n ? n > 0 ? "next " : "last " : "this ") + unit;
      }
      var a = Math.abs(n), short = this._o.style !== "long" && { second: "sec.", minute: "min.", hour: "hr.", week: "wk.", month: "mo.", year: "yr." }[unit];
      var text = group(String(a)) + " " + (short || unit + (a === 1 ? "" : "s"));
      return n < 0 || 1 / n < 0 ? text + " ago" : "in " + text;
    },
    formatToParts: function (n, unit) { return [{ type: "literal", value: this.format(n, unit) }]; }
  }, { style: "long", numeric: "always", numberingSystem: "latn" });
  var ListFormat = base("ListFormat", {
    format: function (list) {
      var a = Array.from(list), w = this._o.type === "disjunction" ? "or" : this._o.type === "unit" ? "" : "and";
      if (a.length < 2) return a.join("");
      if (a.length === 2) return a.join(w ? " " + w + " " : ", ");
      return a.slice(0, -1).join(", ") + ", " + (w ? w + " " : "") + a[a.length - 1];
    },
    formatToParts: function (list) { return [{ type: "literal", value: this.format(list) }]; }
  }, { type: "conjunction", style: "long" });
  var Segmenter = base("Segmenter", { segment: function (s) {
    s = String(s);
    var parts = this._o.granularity === "word" ? s.match(/[\w']+|[^\w']/g) || [] : Array.from(s), at = 0;
    var out = parts.map(function (p) { var r = { segment: p, index: at, input: s, isWordLike: /\w/.test(p) }; at += p.length; return r; });
    out.containing = function (i) { return out.filter(function (x) { return x.index <= i && i < x.index + x.segment.length; })[0]; };
    return out;
  } }, { granularity: "grapheme" });
  var names = { en: "English", "en-US": "American English", US: "United States", GB: "United Kingdom", USD: "US Dollar", EUR: "Euro" };
  var DisplayNames = base("DisplayNames", { of: function (c) { return names[c] || String(c); } }, { type: "language", fallback: "code" });
  var Locale = function Locale(tag) {
    var p = String(tag).split("-");
    this.baseName = String(tag); this.language = p[0]; this.region = p[1] && p[1].length === 2 ? p[1] : undefined;
  };
  Locale.prototype.toString = function () { return this.baseName; };
  Locale.prototype.maximize = Locale.prototype.minimize = function () { return this; };
  var I = win.Intl || {};
  var all = { NumberFormat: NumberFormat, DateTimeFormat: DateTimeFormat, PluralRules: PluralRules, Collator: Collator, RelativeTimeFormat: RelativeTimeFormat,
    ListFormat: ListFormat, Segmenter: Segmenter, DisplayNames: DisplayNames, Locale: Locale, getCanonicalLocales: locales, supportedValuesOf: function () { return []; } };
  for (var k in all) Object.defineProperty(I, k, { value: all[k], writable: true, configurable: true });
  Object.defineProperty(win, "Intl", { value: I, writable: true, configurable: true });

  Object.defineProperty(Number.prototype, "toLocaleString", { value: function toLocaleString(l, o) { return new NumberFormat(l, o).format(this.valueOf()); }, writable: true, configurable: true });
  var dates = function (name, part, plain) {
    var old = Date.prototype[name];
    Object.defineProperty(Date.prototype, name, { value: { [name]: function (l, o) {
      if (!o || isNaN(this.getTime())) return old.call(this);
      o = Object.assign({}, o);
      if (!plain.some(function (k) { return o[k] !== undefined; })) part.forEach(function (k) { o[k] = "numeric"; });
      return new DateTimeFormat(l, o).format(this);
    } }[name], writable: true, configurable: true });
  };
  var D = ["year", "month", "day"], T = ["hour", "minute", "second"], S = ["dateStyle", "timeStyle", "weekday"];
  dates("toLocaleDateString", D, D.concat(S));
  dates("toLocaleTimeString", T, T.concat(S));
  dates("toLocaleString", D.concat(T), D.concat(T, S));
})();
