// Make user/web/unicode.inc: the Unicode tables the browser's JavaScript engine
// uses (\p{...} in regular expressions, toUpperCase, ignoring case). The data
// comes from this machine's Node. Run: node tools/genunicode.js
"use strict";
const fs = require("fs"), path = require("path");

const GC = (
    "Cased_Letter|LC Close_Punctuation|Pe Connector_Punctuation|Pc Control|cntrl|Cc Currency_Symbol|Sc " +
    "Dash_Punctuation|Pd Decimal_Number|digit|Nd Enclosing_Mark|Me Final_Punctuation|Pf Format|Cf " +
    "Initial_Punctuation|Pi Letter|L Letter_Number|Nl Line_Separator|Zl Lowercase_Letter|Ll " +
    "Combining_Mark|Mark|M Math_Symbol|Sm Modifier_Letter|Lm Modifier_Symbol|Sk Nonspacing_Mark|Mn Number|N " +
    "Open_Punctuation|Ps Other|C Other_Letter|Lo Other_Number|No Other_Punctuation|Po Other_Symbol|So " +
    "Paragraph_Separator|Zp Private_Use|Co Punctuation|punct|P Separator|Z Space_Separator|Zs Spacing_Mark|Mc " +
    "Surrogate|Cs Symbol|S Titlecase_Letter|Lt Unassigned|Cn Uppercase_Letter|Lu ").trim().split(" ");
const SCRIPTS = (
    "Adlam|Adlm Ahom Anatolian_Hieroglyphs|Hluw Arabic|Arab Armenian|Armn Avestan|Avst Balinese|Bali " +
    "Bamum|Bamu Bassa_Vah|Bass Batak|Batk Bengali|Beng Beria_Erfe|Berf Bhaiksuki|Bhks Bopomofo|Bopo " +
    "Brahmi|Brah Braille|Brai Buginese|Bugi Buhid|Buhd Canadian_Aboriginal|Cans Carian|Cari " +
    "Caucasian_Albanian|Aghb Chakma|Cakm Cham Cherokee|Cher Chorasmian|Chrs Common|Zyyy Coptic|Copt|Qaac " +
    "Cuneiform|Xsux Cypriot|Cprt Cypro_Minoan|Cpmn Cyrillic|Cyrl Deseret|Dsrt Devanagari|Deva Dives_Akuru|Diak " +
    "Dogra|Dogr Duployan|Dupl Egyptian_Hieroglyphs|Egyp Elbasan|Elba Elymaic|Elym Ethiopic|Ethi Garay|Gara " +
    "Georgian|Geor Glagolitic|Glag Gothic|Goth Grantha|Gran Greek|Grek Gujarati|Gujr Gunjala_Gondi|Gong " +
    "Gurmukhi|Guru Gurung_Khema|Gukh Hani|Han Hangul|Hang Hanifi_Rohingya|Rohg Hanunoo|Hano Hatran|Hatr " +
    "Hebrew|Hebr Hiragana|Hira Imperial_Aramaic|Armi Inherited|Qaai|Zinh Inscriptional_Pahlavi|Phli " +
    "Inscriptional_Parthian|Prti Javanese|Java Kaithi|Kthi Kannada|Knda Katakana|Kana Kawi Kayah_Li|Kali " +
    "Kharoshthi|Khar Khitan_Small_Script|Kits Khmer|Khmr Khojki|Khoj Khudawadi|Sind Kirat_Rai|Krai Laoo|Lao " +
    "Latin|Latn Lepcha|Lepc Limbu|Limb Linear_A|Lina Linear_B|Linb Lisu Lycian|Lyci Lydian|Lydi Mahajani|Mahj " +
    "Makasar|Maka Malayalam|Mlym Mandaic|Mand Manichaean|Mani Marchen|Marc Masaram_Gondi|Gonm Medefaidrin|Medf " +
    "Meetei_Mayek|Mtei Mende_Kikakui|Mend Meroitic_Cursive|Merc Meroitic_Hieroglyphs|Mero Miao|Plrd Modi " +
    "Mongolian|Mong Mroo|Mro Multani|Mult Myanmar|Mymr Nabataean|Nbat Nag_Mundari|Nagm Nandinagari|Nand " +
    "New_Tai_Lue|Talu Newa Nkoo|Nko Nushu|Nshu Nyiakeng_Puachue_Hmong|Hmnp Ogham|Ogam Ol_Chiki|Olck " +
    "Ol_Onal|Onao Old_Hungarian|Hung Old_Italic|Ital Old_North_Arabian|Narb Old_Permic|Perm Old_Persian|Xpeo " +
    "Old_Sogdian|Sogo Old_South_Arabian|Sarb Old_Turkic|Orkh Old_Uyghur|Ougr Oriya|Orya Osage|Osge " +
    "Osmanya|Osma Pahawh_Hmong|Hmng Palmyrene|Palm Pau_Cin_Hau|Pauc Phags_Pa|Phag Phoenician|Phnx " +
    "Psalter_Pahlavi|Phlp Rejang|Rjng Runic|Runr Samaritan|Samr Saurashtra|Saur Sharada|Shrd Shavian|Shaw " +
    "Siddham|Sidd Sidetic|Sidt SignWriting|Sgnw Sinhala|Sinh Sogdian|Sogd Sora_Sompeng|Sora Soyombo|Soyo " +
    "Sundanese|Sund Sunuwar|Sunu Syloti_Nagri|Sylo Syriac|Syrc Tagalog|Tglg Tagbanwa|Tagb Tai_Le|Tale " +
    "Tai_Tham|Lana Tai_Viet|Tavt Tai_Yo|Tayo Takri|Takr Tamil|Taml Tangsa|Tnsa Tangut|Tang Telugu|Telu " +
    "Thaana|Thaa Thai Tibetan|Tibt Tifinagh|Tfng Tirhuta|Tirh Todhri|Todr Tolong_Siki|Tols Toto " +
    "Tulu_Tigalari|Tutg Ugaritic|Ugar Unknown|Zzzz Vaii|Vai Vithkuqi|Vith Wancho|Wcho Warang_Citi|Wara " +
    "Yezidi|Yezi Yiii|Yi Zanabazar_Square|Zanb ").trim().split(" ");
const BINARY = (
    "ASCII ASCII_Hex_Digit|AHex Alphabetic|Alpha Any Assigned Bidi_Control|Bidi_C Bidi_Mirrored|Bidi_M " +
    "Case_Ignorable|CI Cased Changes_When_Casefolded|CWCF Changes_When_Casemapped|CWCM " +
    "Changes_When_Lowercased|CWL Changes_When_NFKC_Casefolded|CWKCF Changes_When_Titlecased|CWT " +
    "Changes_When_Uppercased|CWU Dash Default_Ignorable_Code_Point|DI Deprecated|Dep Diacritic|Dia Emoji " +
    "Emoji_Component|EComp Emoji_Modifier|EMod Emoji_Modifier_Base|EBase Emoji_Presentation|EPres " +
    "Extended_Pictographic|ExtPict Extender|Ext Grapheme_Base|Gr_Base Grapheme_Extend|Gr_Ext Hex_Digit|Hex " +
    "IDS_Binary_Operator|IDSB IDS_Trinary_Operator|IDST ID_Continue|IDC ID_Start|IDS Ideographic|Ideo " +
    "Join_Control|Join_C Logical_Order_Exception|LOE Lowercase|Lower Math Noncharacter_Code_Point|NChar " +
    "Pattern_Syntax|Pat_Syn Pattern_White_Space|Pat_WS Quotation_Mark|QMark Radical Regional_Indicator|RI " +
    "Sentence_Terminal|STerm Soft_Dotted|SD Terminal_Punctuation|Term Unified_Ideograph|UIdeo Uppercase|Upper " +
    "Variation_Selector|VS White_Space|space XID_Continue|XIDC XID_Start|XIDS ").trim().split(" ");

const LAST = 0x10FFFF;
let everything = "";
{
    let part = [];
    for (let c = 0; c <= LAST; c++) {
        if (c >= 0xD800 && c < 0xE000) continue;
        part.push(c);
        if (part.length === 4096) { everything += String.fromCodePoint(...part); part = []; }
    }
    everything += String.fromCodePoint(...part);
}
// the code points a \p{...} matches, as [first, last] ranges
function ranges(prop) {
    const out = [], add = (a, b) => {
        if (out.length && out[out.length - 1][1] + 1 === a) out[out.length - 1][1] = b;
        else out.push([a, b]);
    };
    const runs = new RegExp("\\p{" + prop + "}+", "gu");
    let m, surrogates = new RegExp("^\\p{" + prop + "}$", "u").test("\uD800"), done = !surrogates;
    while ((m = runs.exec(everything))) {
        const first = m[0].codePointAt(0), tail = m[0].charCodeAt(m[0].length - 1);
        const last = tail >= 0xDC00 && tail < 0xE000 ? m[0].codePointAt(m[0].length - 2) : tail;
        if (!done && first > 0xD7FF) { add(0xD800, 0xDFFF); done = true; }
        if (first < 0xD800 && last > 0xDFFF) { // (the string leaves the surrogates out)
            if (surrogates) { add(first, last); done = true; }
            else { add(first, 0xD7FF); add(0xE000, last); }
        } else add(first, last);
    }
    if (!done) add(0xD800, 0xDFFF);
    return out;
}

const blob = [], seen = new Map();
const varint = (n) => { while (n >= 128) { blob.push(n & 127 | 128); n >>>= 7; } blob.push(n); };
function store(list) { // gap, length, gap, length ...
    const key = JSON.stringify(list);
    if (seen.has(key)) return seen.get(key);
    const at = blob.length;
    let prev = 0;
    for (const [a, b] of list) { varint(a - prev); varint(b - a); prev = b + 1; }
    const r = [at, list.length];
    seen.set(key, r);
    return r;
}

const rows = [];
for (const names of GC) rows.push(["g", names, ...store(ranges("gc=" + names.split("|")[0]))]);
for (const names of SCRIPTS) {
    rows.push(["s", names, ...store(ranges("sc=" + names.split("|")[0]))]);
    rows.push(["x", names, ...store(ranges("scx=" + names.split("|")[0]))]);
}
for (const names of BINARY) rows.push(["b", names, ...store(ranges(names.split("|")[0]))]);

// one code point to one code point maps, as runs: start, count, step, difference
function runs(map) {
    const out = [];
    for (const [c, d] of map) {
        const r = out[out.length - 1];
        if (r && r.diff === d - c) {
            const step = c - r.last;
            if (r.count === 1 && step <= 2) { r.step = step; r.count = 2; r.last = c; continue; }
            if (r.count > 1 && step === r.step) { r.count++; r.last = c; continue; }
        }
        out.push({ start: c, count: 1, step: 1, diff: d - c, last: c });
    }
    return out;
}
const upper = [], lower = [], special = [], fold = new Map(), parent = new Map();
const find = (c) => { while (parent.has(c)) c = parent.get(c); return c; };
for (let c = 0; c <= LAST; c++) {
    if (c >= 0xD800 && c < 0xE000) continue;
    const s = String.fromCodePoint(c), u = s.toUpperCase(), l = s.toLowerCase();
    const one = (t) => [...t].length === 1;
    if (u !== s) { if (one(u)) upper.push([c, u.codePointAt(0)]); else special.push([c, u]); }
    if (l !== s && one(l)) lower.push([c, l.codePointAt(0)]);
    for (const t of [u, l, one(u) ? u.toLowerCase() : s]) {
        if (t === s || !one(t)) continue;
        const d = t.codePointAt(0);
        if (!new RegExp("^\\u{" + c.toString(16) + "}$", "iu").test(t)) continue;
        const a = find(c), b = find(d);
        if (a !== b) parent.set(Math.max(a, b), Math.min(a, b));
    }
}
// \u1E9E and the like: equal by folding, though neither maps to the other
for (let c = 0; c <= LAST; c++) {
    if (c >= 0xD800 && c < 0xE000) continue;
    const r = find(c);
    if (r !== c) fold.set(c, r);
}

// normalize(): what each character comes apart into (fully), which pairs go
// together, and the order of combining marks (only the order: their rank)
const nfd = [], nfkd = [], pairs = [], marks = [];
for (let c = 0xA0; c <= LAST; c++) {
    if ((c >= 0xD800 && c < 0xE000) || (c >= 0xAC00 && c < 0xD7A4)) continue; // (Hangul is arithmetic)
    const s = String.fromCodePoint(c), d = s.normalize("NFD"), k = s.normalize("NFKD");
    if (d !== s) {
        nfd.push([c, d]);
        const cps = [...d], first = cps.slice(0, -1).join("").normalize("NFC");
        if (cps.length > 1 && [...first].length === 1 && d.normalize("NFC") === s) pairs.push([first.codePointAt(0), cps[cps.length - 1].codePointAt(0), c]);
    }
    if (k !== d) nfkd.push([c, k]);
    if (c === 0x345 || ("\u0345" + s).normalize("NFD") === s + "\u0345") marks.push(c);
}
const ranks = []; // one mark of each combining class, in order
const before = (a, b) => (b + a).normalize("NFD") === a + b;
const rankOf = (c) => { const s = String.fromCodePoint(c); return ranks.findIndex((r) => !before(r, s) && !before(s, r)); };
for (const c of marks) {
    if (rankOf(c) >= 0) continue;
    const s = String.fromCodePoint(c), at = ranks.findIndex((r) => before(s, r));
    ranks.splice(at < 0 ? ranks.length : at, 0, s);
}
const markRuns = [];
for (const c of marks) {
    const r = rankOf(c) + 1, l = markRuns[markRuns.length - 1];
    if (l && l[2] === r && l[0] + l[1] === c) l[1]++;
    else markRuns.push([c, 1, r]);
}
pairs.sort((a, b) => a[0] - b[0] || a[1] - b[1]);

const table = (name, map) => `static const UniRun ${name}[] = {\n` +
    runs(map).map((r) => `{${r.start},${r.count},${r.step},${r.diff}}`).join(",").replace(/(.{100,120}?\},)/g, "$1\n") + "};\n";
let text = "/* web/unicode.inc - GENERATED by tools/genunicode.js (Unicode " + process.versions.unicode + "): do not edit. */\n\n";
text += table("UNI_UPPER", upper) + table("UNI_LOWER", lower) + table("UNI_FOLD", fold);
const strings = (name, list) => `static const UniText ${name}[] = {\n` +
    list.map(([c, u]) => `{${c},"${[...Buffer.from(u)].map((b) => "\\" + b.toString(8)).join("")}"}`).join(",").replace(/(.{100,120}?\},)/g, "$1\n") + "};\n";
const numbers = (name, what, list) => `static const ${what} ${name}[] = {\n` + list.map((r) => "{" + r.join(",") + "}").join(",").replace(/(.{100,120}?\},)/g, "$1\n") + "};\n";
text += "/* upper case that is more than one character */\n" + strings("UNI_SPECIAL", special);
text += "/* normalize(): canonical and compatibility decompositions, pairs that compose, ranks of combining marks */\n" +
    strings("UNI_NFD", nfd) + strings("UNI_NFKD", nfkd) + numbers("UNI_PAIRS", "UniPair", pairs) + numbers("UNI_MARKS", "UniMark", markRuns);
text += "/* kind: g general category, s script, x script extensions, b yes or no */\n" +
    "static const struct { char kind; const char *names; int at, count; } UNI_PROPS[] = {\n" +
    rows.map(([k, n, a, c]) => `{'${k}',"${n}",${a},${c}}`).join(",").replace(/(.{100,160}?\},)/g, "$1\n") + "};\n";
text += "static const unsigned char UNI_BYTES[] = {\n" + blob.join(",").replace(/(.{110,118}?,)/g, "$1\n") + "};\n";
fs.writeFileSync(path.join(__dirname, "..", "user", "web", "unicode.inc"), text);
console.log("properties", rows.length, "bytes", blob.length, "upper", runs(upper).length, "lower", runs(lower).length, "fold", runs(fold).length, "special", special.length,
    "nfd", nfd.length, "nfkd", nfkd.length, "pairs", pairs.length, "marks", markRuns.length, "classes", ranks.length);
