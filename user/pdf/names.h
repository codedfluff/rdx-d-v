/* pdf/names.h - what letters are called in fonts, and the encodings PDF
   files count on. Written by tools/genpdfnames.py. */
#pragma once

/* Name and letter (Unicode), by name. */
static const struct { const char *name; unsigned short letter; } LETTER_NAMES[] = {
    {"A", 0x41}, {"AE", 0xC6}, {"AEacute", 0x1FC}, {"AEmacron", 0x1E2}, {"Aacute", 0xC1}, {"Abreve", 0x102}, {"Abrevecyrillic", 0x4D0}, {"Acaron", 0x1CD},
    {"Acircle", 0x24B6}, {"Acircumflex", 0xC2}, {"Acyrillic", 0x410}, {"Adblgrave", 0x200}, {"Adieresis", 0xC4}, {"Adieresiscyrillic", 0x4D2}, {"Adieresismacron", 0x1DE},
    {"Adotmacron", 0x1E0}, {"Agrave", 0xC0}, {"Aiecyrillic", 0x4D4}, {"Ainvertedbreve", 0x202}, {"Alpha", 0x391}, {"Alphatonos", 0x386}, {"Amacron", 0x100},
    {"Aogonek", 0x104}, {"Aring", 0xC5}, {"Aringacute", 0x1FA}, {"Atilde", 0xC3}, {"Aybarmenian", 0x531}, {"B", 0x42}, {"Bcircle", 0x24B7}, {"Becyrillic", 0x411},
    {"Benarmenian", 0x532}, {"Beta", 0x392}, {"Bhook", 0x181}, {"Btopbar", 0x182}, {"C", 0x43}, {"Caarmenian", 0x53E}, {"Cacute", 0x106}, {"Ccaron", 0x10C},
    {"Ccedilla", 0xC7}, {"Ccircle", 0x24B8}, {"Ccircumflex", 0x108}, {"Cdot", 0x10A}, {"Cdotaccent", 0x10A}, {"Chaarmenian", 0x549}, {"Cheabkhasiancyrillic", 0x4BC},
    {"Checyrillic", 0x427}, {"Chedescendercyrillic", 0x4B6}, {"Chedieresiscyrillic", 0x4F4}, {"Cheharmenian", 0x543}, {"Chekhakassiancyrillic", 0x4CB}, {"Chi", 0x3A7},
    {"Chook", 0x187}, {"Coarmenian", 0x551}, {"D", 0x44}, {"DZ", 0x1F1}, {"DZcaron", 0x1C4}, {"Daarmenian", 0x534}, {"Dafrican", 0x189}, {"Dcaron", 0x10E},
    {"Dcircle", 0x24B9}, {"Dcroat", 0x110}, {"Decyrillic", 0x414}, {"Deicoptic", 0x3EE}, {"Delta", 0x394}, {"Deltagreek", 0x394}, {"Dhook", 0x18A},
    {"Digammagreek", 0x3DC}, {"Djecyrillic", 0x402}, {"Dslash", 0x110}, {"Dtopbar", 0x18B}, {"Dz", 0x1F2}, {"Dzcaron", 0x1C5}, {"Dzeabkhasiancyrillic", 0x4E0},
    {"Dzecyrillic", 0x405}, {"Dzhecyrillic", 0x40F}, {"E", 0x45}, {"Eacute", 0xC9}, {"Ebreve", 0x114}, {"Ecaron", 0x11A}, {"Echarmenian", 0x535}, {"Ecircle", 0x24BA},
    {"Ecircumflex", 0xCA}, {"Ecyrillic", 0x404}, {"Edblgrave", 0x204}, {"Edieresis", 0xCB}, {"Edot", 0x116}, {"Edotaccent", 0x116}, {"Efcyrillic", 0x424},
    {"Egrave", 0xC8}, {"Eharmenian", 0x537}, {"Eightroman", 0x2167}, {"Einvertedbreve", 0x206}, {"Eiotifiedcyrillic", 0x464}, {"Elcyrillic", 0x41B},
    {"Elevenroman", 0x216A}, {"Emacron", 0x112}, {"Emcyrillic", 0x41C}, {"Encyrillic", 0x41D}, {"Endescendercyrillic", 0x4A2}, {"Eng", 0x14A}, {"Enghecyrillic", 0x4A4},
    {"Enhookcyrillic", 0x4C7}, {"Eogonek", 0x118}, {"Eopen", 0x190}, {"Epsilon", 0x395}, {"Epsilontonos", 0x388}, {"Ercyrillic", 0x420}, {"Ereversed", 0x18E},
    {"Ereversedcyrillic", 0x42D}, {"Escyrillic", 0x421}, {"Esdescendercyrillic", 0x4AA}, {"Esh", 0x1A9}, {"Eta", 0x397}, {"Etarmenian", 0x538}, {"Etatonos", 0x389},
    {"Eth", 0xD0}, {"Euro", 0x20AC}, {"Ezh", 0x1B7}, {"Ezhcaron", 0x1EE}, {"Ezhreversed", 0x1B8}, {"F", 0x46}, {"Fcircle", 0x24BB}, {"Feharmenian", 0x556},
    {"Feicoptic", 0x3E4}, {"Fhook", 0x191}, {"Fitacyrillic", 0x472}, {"Fiveroman", 0x2164}, {"Fourroman", 0x2163}, {"G", 0x47}, {"Gacute", 0x1F4}, {"Gamma", 0x393},
    {"Gammaafrican", 0x194}, {"Gangiacoptic", 0x3EA}, {"Gbreve", 0x11E}, {"Gcaron", 0x1E6}, {"Gcedilla", 0x122}, {"Gcircle", 0x24BC}, {"Gcircumflex", 0x11C},
    {"Gcommaaccent", 0x122}, {"Gdot", 0x120}, {"Gdotaccent", 0x120}, {"Gecyrillic", 0x413}, {"Ghadarmenian", 0x542}, {"Ghemiddlehookcyrillic", 0x494},
    {"Ghestrokecyrillic", 0x492}, {"Gheupturncyrillic", 0x490}, {"Ghook", 0x193}, {"Gimarmenian", 0x533}, {"Gjecyrillic", 0x403}, {"Gsmallhook", 0x29B},
    {"Gstroke", 0x1E4}, {"H", 0x48}, {"H18533", 0x25CF}, {"H18543", 0x25AA}, {"H18551", 0x25AB}, {"H22073", 0x25A1}, {"Haabkhasiancyrillic", 0x4A8},
    {"Hadescendercyrillic", 0x4B2}, {"Hardsigncyrillic", 0x42A}, {"Hbar", 0x126}, {"Hcircle", 0x24BD}, {"Hcircumflex", 0x124}, {"Hoarmenian", 0x540},
    {"Horicoptic", 0x3E8}, {"I", 0x49}, {"IAcyrillic", 0x42F}, {"IJ", 0x132}, {"IUcyrillic", 0x42E}, {"Iacute", 0xCD}, {"Ibreve", 0x12C}, {"Icaron", 0x1CF},
    {"Icircle", 0x24BE}, {"Icircumflex", 0xCE}, {"Icyrillic", 0x406}, {"Idblgrave", 0x208}, {"Idieresis", 0xCF}, {"Idieresiscyrillic", 0x4E4}, {"Idot", 0x130},
    {"Idotaccent", 0x130}, {"Iebrevecyrillic", 0x4D6}, {"Iecyrillic", 0x415}, {"Ifraktur", 0x2111}, {"Igrave", 0xCC}, {"Iicyrillic", 0x418}, {"Iinvertedbreve", 0x20A},
    {"Iishortcyrillic", 0x419}, {"Imacron", 0x12A}, {"Imacroncyrillic", 0x4E2}, {"Iniarmenian", 0x53B}, {"Iocyrillic", 0x401}, {"Iogonek", 0x12E}, {"Iota", 0x399},
    {"Iotaafrican", 0x196}, {"Iotadieresis", 0x3AA}, {"Iotatonos", 0x38A}, {"Istroke", 0x197}, {"Itilde", 0x128}, {"Izhitsacyrillic", 0x474},
    {"Izhitsadblgravecyrillic", 0x476}, {"J", 0x4A}, {"Jaarmenian", 0x541}, {"Jcircle", 0x24BF}, {"Jcircumflex", 0x134}, {"Jecyrillic", 0x408}, {"Jheharmenian", 0x54B},
    {"K", 0x4B}, {"Kabashkircyrillic", 0x4A0}, {"Kacyrillic", 0x41A}, {"Kadescendercyrillic", 0x49A}, {"Kahookcyrillic", 0x4C3}, {"Kappa", 0x39A},
    {"Kastrokecyrillic", 0x49E}, {"Kcaron", 0x1E8}, {"Kcedilla", 0x136}, {"Kcircle", 0x24C0}, {"Kcommaaccent", 0x136}, {"Keharmenian", 0x554}, {"Kenarmenian", 0x53F},
    {"Khacyrillic", 0x425}, {"Kheicoptic", 0x3E6}, {"Khook", 0x198}, {"Kjecyrillic", 0x40C}, {"Koppacyrillic", 0x480}, {"Koppagreek", 0x3DE}, {"Ksicyrillic", 0x46E},
    {"L", 0x4C}, {"LJ", 0x1C7}, {"Lacute", 0x139}, {"Lambda", 0x39B}, {"Lcaron", 0x13D}, {"Lcedilla", 0x13B}, {"Lcircle", 0x24C1}, {"Lcommaaccent", 0x13B},
    {"Ldot", 0x13F}, {"Ldotaccent", 0x13F}, {"Liwnarmenian", 0x53C}, {"Lj", 0x1C8}, {"Ljecyrillic", 0x409}, {"Lslash", 0x141}, {"M", 0x4D}, {"Mcircle", 0x24C2},
    {"Menarmenian", 0x544}, {"Mturned", 0x19C}, {"Mu", 0x39C}, {"N", 0x4E}, {"NJ", 0x1CA}, {"Nacute", 0x143}, {"Ncaron", 0x147}, {"Ncedilla", 0x145}, {"Ncircle", 0x24C3},
    {"Ncommaaccent", 0x145}, {"Nhookleft", 0x19D}, {"Nineroman", 0x2168}, {"Nj", 0x1CB}, {"Njecyrillic", 0x40A}, {"Nowarmenian", 0x546}, {"Ntilde", 0xD1}, {"Nu", 0x39D},
    {"O", 0x4F}, {"OE", 0x152}, {"Oacute", 0xD3}, {"Obarredcyrillic", 0x4E8}, {"Obarreddieresiscyrillic", 0x4EA}, {"Obreve", 0x14E}, {"Ocaron", 0x1D1},
    {"Ocenteredtilde", 0x19F}, {"Ocircle", 0x24C4}, {"Ocircumflex", 0xD4}, {"Ocyrillic", 0x41E}, {"Odblacute", 0x150}, {"Odblgrave", 0x20C}, {"Odieresis", 0xD6},
    {"Odieresiscyrillic", 0x4E6}, {"Ograve", 0xD2}, {"Oharmenian", 0x555}, {"Ohm", 0x2126}, {"Ohorn", 0x1A0}, {"Ohungarumlaut", 0x150}, {"Oi", 0x1A2},
    {"Oinvertedbreve", 0x20E}, {"Omacron", 0x14C}, {"Omega", 0x3A9}, {"Omegacyrillic", 0x460}, {"Omegagreek", 0x3A9}, {"Omegaroundcyrillic", 0x47A},
    {"Omegatitlocyrillic", 0x47C}, {"Omegatonos", 0x38F}, {"Omicron", 0x39F}, {"Omicrontonos", 0x38C}, {"Oneroman", 0x2160}, {"Oogonek", 0x1EA}, {"Oogonekmacron", 0x1EC},
    {"Oopen", 0x186}, {"Oslash", 0xD8}, {"Oslashacute", 0x1FE}, {"Ostrokeacute", 0x1FE}, {"Otcyrillic", 0x47E}, {"Otilde", 0xD5}, {"P", 0x50}, {"Pcircle", 0x24C5},
    {"Pecyrillic", 0x41F}, {"Peharmenian", 0x54A}, {"Pemiddlehookcyrillic", 0x4A6}, {"Phi", 0x3A6}, {"Phook", 0x1A4}, {"Pi", 0x3A0}, {"Piwrarmenian", 0x553},
    {"Psi", 0x3A8}, {"Psicyrillic", 0x470}, {"Q", 0x51}, {"Qcircle", 0x24C6}, {"R", 0x52}, {"Raarmenian", 0x54C}, {"Racute", 0x154}, {"Rcaron", 0x158},
    {"Rcedilla", 0x156}, {"Rcircle", 0x24C7}, {"Rcommaaccent", 0x156}, {"Rdblgrave", 0x210}, {"Reharmenian", 0x550}, {"Rfraktur", 0x211C}, {"Rho", 0x3A1},
    {"Rinvertedbreve", 0x212}, {"Rsmallinverted", 0x281}, {"Rsmallinvertedsuperior", 0x2B6}, {"S", 0x53}, {"SF010000", 0x250C}, {"SF020000", 0x2514},
    {"SF030000", 0x2510}, {"SF040000", 0x2518}, {"SF050000", 0x253C}, {"SF060000", 0x252C}, {"SF070000", 0x2534}, {"SF080000", 0x251C}, {"SF090000", 0x2524},
    {"SF100000", 0x2500}, {"SF110000", 0x2502}, {"SF190000", 0x2561}, {"SF200000", 0x2562}, {"SF210000", 0x2556}, {"SF220000", 0x2555}, {"SF230000", 0x2563},
    {"SF240000", 0x2551}, {"SF250000", 0x2557}, {"SF260000", 0x255D}, {"SF270000", 0x255C}, {"SF280000", 0x255B}, {"SF360000", 0x255E}, {"SF370000", 0x255F},
    {"SF380000", 0x255A}, {"SF390000", 0x2554}, {"SF400000", 0x2569}, {"SF410000", 0x2566}, {"SF420000", 0x2560}, {"SF430000", 0x2550}, {"SF440000", 0x256C},
    {"SF450000", 0x2567}, {"SF460000", 0x2568}, {"SF470000", 0x2564}, {"SF480000", 0x2565}, {"SF490000", 0x2559}, {"SF500000", 0x2558}, {"SF510000", 0x2552},
    {"SF520000", 0x2553}, {"SF530000", 0x256B}, {"SF540000", 0x256A}, {"Sacute", 0x15A}, {"Sampigreek", 0x3E0}, {"Scaron", 0x160}, {"Scedilla", 0x15E}, {"Schwa", 0x18F},
    {"Schwacyrillic", 0x4D8}, {"Schwadieresiscyrillic", 0x4DA}, {"Scircle", 0x24C8}, {"Scircumflex", 0x15C}, {"Scommaaccent", 0x218}, {"Seharmenian", 0x54D},
    {"Sevenroman", 0x2166}, {"Shaarmenian", 0x547}, {"Shacyrillic", 0x428}, {"Shchacyrillic", 0x429}, {"Sheicoptic", 0x3E2}, {"Shhacyrillic", 0x4BA},
    {"Shimacoptic", 0x3EC}, {"Sigma", 0x3A3}, {"Sixroman", 0x2165}, {"Softsigncyrillic", 0x42C}, {"Stigmagreek", 0x3DA}, {"T", 0x54}, {"Tau", 0x3A4}, {"Tbar", 0x166},
    {"Tcaron", 0x164}, {"Tcedilla", 0x162}, {"Tcircle", 0x24C9}, {"Tcommaaccent", 0x162}, {"Tecyrillic", 0x422}, {"Tedescendercyrillic", 0x4AC}, {"Tenroman", 0x2169},
    {"Tetsecyrillic", 0x4B4}, {"Theta", 0x398}, {"Thook", 0x1AC}, {"Thorn", 0xDE}, {"Threeroman", 0x2162}, {"Tiwnarmenian", 0x54F}, {"Toarmenian", 0x539},
    {"Tonefive", 0x1BC}, {"Tonesix", 0x184}, {"Tonetwo", 0x1A7}, {"Tretroflexhook", 0x1AE}, {"Tsecyrillic", 0x426}, {"Tshecyrillic", 0x40B}, {"Twelveroman", 0x216B},
    {"Tworoman", 0x2161}, {"U", 0x55}, {"Uacute", 0xDA}, {"Ubreve", 0x16C}, {"Ucaron", 0x1D3}, {"Ucircle", 0x24CA}, {"Ucircumflex", 0xDB}, {"Ucyrillic", 0x423},
    {"Udblacute", 0x170}, {"Udblgrave", 0x214}, {"Udieresis", 0xDC}, {"Udieresisacute", 0x1D7}, {"Udieresiscaron", 0x1D9}, {"Udieresiscyrillic", 0x4F0},
    {"Udieresisgrave", 0x1DB}, {"Udieresismacron", 0x1D5}, {"Ugrave", 0xD9}, {"Uhorn", 0x1AF}, {"Uhungarumlaut", 0x170}, {"Uhungarumlautcyrillic", 0x4F2},
    {"Uinvertedbreve", 0x216}, {"Ukcyrillic", 0x478}, {"Umacron", 0x16A}, {"Umacroncyrillic", 0x4EE}, {"Uogonek", 0x172}, {"Upsilon", 0x3A5}, {"Upsilon1", 0x3D2},
    {"Upsilonafrican", 0x1B1}, {"Upsilondieresis", 0x3AB}, {"Upsilonhooksymbol", 0x3D2}, {"Upsilontonos", 0x38E}, {"Uring", 0x16E}, {"Ushortcyrillic", 0x40E},
    {"Ustraightcyrillic", 0x4AE}, {"Ustraightstrokecyrillic", 0x4B0}, {"Utilde", 0x168}, {"V", 0x56}, {"Vcircle", 0x24CB}, {"Vecyrillic", 0x412}, {"Vewarmenian", 0x54E},
    {"Vhook", 0x1B2}, {"Voarmenian", 0x548}, {"W", 0x57}, {"Wacute", 0x1E82}, {"Wcircle", 0x24CC}, {"Wcircumflex", 0x174}, {"Wdieresis", 0x1E84}, {"Wgrave", 0x1E80},
    {"X", 0x58}, {"Xcircle", 0x24CD}, {"Xeharmenian", 0x53D}, {"Xi", 0x39E}, {"Y", 0x59}, {"Yacute", 0xDD}, {"Yatcyrillic", 0x462}, {"Ycircle", 0x24CE},
    {"Ycircumflex", 0x176}, {"Ydieresis", 0x178}, {"Yericyrillic", 0x42B}, {"Yerudieresiscyrillic", 0x4F8}, {"Ygrave", 0x1EF2}, {"Yhook", 0x1B3}, {"Yiarmenian", 0x545},
    {"Yicyrillic", 0x407}, {"Yiwnarmenian", 0x552}, {"Yusbigcyrillic", 0x46A}, {"Yusbigiotifiedcyrillic", 0x46C}, {"Yuslittlecyrillic", 0x466}, {"Z", 0x5A},
    {"Zaarmenian", 0x536}, {"Zacute", 0x179}, {"Zcaron", 0x17D}, {"Zcircle", 0x24CF}, {"Zdot", 0x17B}, {"Zdotaccent", 0x17B}, {"Zecyrillic", 0x417},
    {"Zedescendercyrillic", 0x498}, {"Zedieresiscyrillic", 0x4DE}, {"Zeta", 0x396}, {"Zhearmenian", 0x53A}, {"Zhebrevecyrillic", 0x4C1}, {"Zhecyrillic", 0x416},
    {"Zhedescendercyrillic", 0x496}, {"Zhedieresiscyrillic", 0x4DC}, {"Zstroke", 0x1B5}, {"a", 0x61}, {"aacute", 0xE1}, {"abreve", 0x103}, {"abrevecyrillic", 0x4D1},
    {"acaron", 0x1CE}, {"acircle", 0x24D0}, {"acircumflex", 0xE2}, {"acute", 0xB4}, {"acutebelowcmb", 0x317}, {"acutecmb", 0x301}, {"acutecomb", 0x301},
    {"acutelowmod", 0x2CF}, {"acutetonecmb", 0x341}, {"acyrillic", 0x430}, {"adblgrave", 0x201}, {"adieresis", 0xE4}, {"adieresiscyrillic", 0x4D3},
    {"adieresismacron", 0x1DF}, {"adotmacron", 0x1E1}, {"ae", 0xE6}, {"aeacute", 0x1FD}, {"aemacron", 0x1E3}, {"afii00208", 0x2015}, {"afii08941", 0x20A4},
    {"afii10017", 0x410}, {"afii10018", 0x411}, {"afii10019", 0x412}, {"afii10020", 0x413}, {"afii10021", 0x414}, {"afii10022", 0x415}, {"afii10023", 0x401},
    {"afii10024", 0x416}, {"afii10025", 0x417}, {"afii10026", 0x418}, {"afii10027", 0x419}, {"afii10028", 0x41A}, {"afii10029", 0x41B}, {"afii10030", 0x41C},
    {"afii10031", 0x41D}, {"afii10032", 0x41E}, {"afii10033", 0x41F}, {"afii10034", 0x420}, {"afii10035", 0x421}, {"afii10036", 0x422}, {"afii10037", 0x423},
    {"afii10038", 0x424}, {"afii10039", 0x425}, {"afii10040", 0x426}, {"afii10041", 0x427}, {"afii10042", 0x428}, {"afii10043", 0x429}, {"afii10044", 0x42A},
    {"afii10045", 0x42B}, {"afii10046", 0x42C}, {"afii10047", 0x42D}, {"afii10048", 0x42E}, {"afii10049", 0x42F}, {"afii10050", 0x490}, {"afii10051", 0x402},
    {"afii10052", 0x403}, {"afii10053", 0x404}, {"afii10054", 0x405}, {"afii10055", 0x406}, {"afii10056", 0x407}, {"afii10057", 0x408}, {"afii10058", 0x409},
    {"afii10059", 0x40A}, {"afii10060", 0x40B}, {"afii10061", 0x40C}, {"afii10062", 0x40E}, {"afii10065", 0x430}, {"afii10066", 0x431}, {"afii10067", 0x432},
    {"afii10068", 0x433}, {"afii10069", 0x434}, {"afii10070", 0x435}, {"afii10071", 0x451}, {"afii10072", 0x436}, {"afii10073", 0x437}, {"afii10074", 0x438},
    {"afii10075", 0x439}, {"afii10076", 0x43A}, {"afii10077", 0x43B}, {"afii10078", 0x43C}, {"afii10079", 0x43D}, {"afii10080", 0x43E}, {"afii10081", 0x43F},
    {"afii10082", 0x440}, {"afii10083", 0x441}, {"afii10084", 0x442}, {"afii10085", 0x443}, {"afii10086", 0x444}, {"afii10087", 0x445}, {"afii10088", 0x446},
    {"afii10089", 0x447}, {"afii10090", 0x448}, {"afii10091", 0x449}, {"afii10092", 0x44A}, {"afii10093", 0x44B}, {"afii10094", 0x44C}, {"afii10095", 0x44D},
    {"afii10096", 0x44E}, {"afii10097", 0x44F}, {"afii10098", 0x491}, {"afii10099", 0x452}, {"afii10100", 0x453}, {"afii10101", 0x454}, {"afii10102", 0x455},
    {"afii10103", 0x456}, {"afii10104", 0x457}, {"afii10105", 0x458}, {"afii10106", 0x459}, {"afii10107", 0x45A}, {"afii10108", 0x45B}, {"afii10109", 0x45C},
    {"afii10110", 0x45E}, {"afii10145", 0x40F}, {"afii10146", 0x462}, {"afii10147", 0x472}, {"afii10148", 0x474}, {"afii10193", 0x45F}, {"afii10194", 0x463},
    {"afii10195", 0x473}, {"afii10196", 0x475}, {"afii10846", 0x4D9}, {"afii299", 0x200E}, {"afii300", 0x200F}, {"afii301", 0x200D}, {"afii57636", 0x20AA},
    {"afii57929", 0x2BC}, {"afii61248", 0x2105}, {"afii61289", 0x2113}, {"afii61352", 0x2116}, {"afii61573", 0x202C}, {"afii61574", 0x202D}, {"afii61575", 0x202E},
    {"afii61664", 0x200C}, {"afii64937", 0x2BD}, {"agrave", 0xE0}, {"aiecyrillic", 0x4D5}, {"ainvertedbreve", 0x203}, {"aleph", 0x2135}, {"allequal", 0x224C},
    {"alpha", 0x3B1}, {"alphatonos", 0x3AC}, {"amacron", 0x101}, {"ampersand", 0x26}, {"angle", 0x2220}, {"angleleft", 0x2329}, {"angleright", 0x232A},
    {"angstrom", 0x212B}, {"anoteleia", 0x387}, {"aogonek", 0x105}, {"aparen", 0x249C}, {"apostrophearmenian", 0x55A}, {"apostrophemod", 0x2BC}, {"apple", 0xF8FF},
    {"approaches", 0x2250}, {"approxequal", 0x2248}, {"approxequalorimage", 0x2252}, {"approximatelyequal", 0x2245}, {"arc", 0x2312}, {"aring", 0xE5},
    {"aringacute", 0x1FB}, {"arrowboth", 0x2194}, {"arrowdashdown", 0x21E3}, {"arrowdashleft", 0x21E0}, {"arrowdashright", 0x21E2}, {"arrowdashup", 0x21E1},
    {"arrowdblboth", 0x21D4}, {"arrowdbldown", 0x21D3}, {"arrowdblleft", 0x21D0}, {"arrowdblright", 0x21D2}, {"arrowdblup", 0x21D1}, {"arrowdown", 0x2193},
    {"arrowdownleft", 0x2199}, {"arrowdownright", 0x2198}, {"arrowdownwhite", 0x21E9}, {"arrowheaddownmod", 0x2C5}, {"arrowheadleftmod", 0x2C2},
    {"arrowheadrightmod", 0x2C3}, {"arrowheadupmod", 0x2C4}, {"arrowhorizex", 0x23AF}, {"arrowleft", 0x2190}, {"arrowleftdbl", 0x21D0}, {"arrowleftdblstroke", 0x21CD},
    {"arrowleftoverright", 0x21C6}, {"arrowleftwhite", 0x21E6}, {"arrowright", 0x2192}, {"arrowrightdblstroke", 0x21CF}, {"arrowrightoverleft", 0x21C4},
    {"arrowrightwhite", 0x21E8}, {"arrowtableft", 0x21E4}, {"arrowtabright", 0x21E5}, {"arrowup", 0x2191}, {"arrowupdn", 0x2195}, {"arrowupdnbse", 0x21A8},
    {"arrowupdownbase", 0x21A8}, {"arrowupleft", 0x2196}, {"arrowupleftofdown", 0x21C5}, {"arrowupright", 0x2197}, {"arrowupwhite", 0x21E7}, {"arrowvertex", 0x23D0},
    {"asciicircum", 0x5E}, {"asciitilde", 0x7E}, {"ascript", 0x251}, {"ascriptturned", 0x252}, {"asterisk", 0x2A}, {"asteriskmath", 0x2217}, {"asterism", 0x2042},
    {"asymptoticallyequal", 0x2243}, {"at", 0x40}, {"atilde", 0xE3}, {"aturned", 0x250}, {"aybarmenian", 0x561}, {"b", 0x62}, {"backslash", 0x5C}, {"bar", 0x7C},
    {"bcircle", 0x24D1}, {"beamedsixteenthnotes", 0x266C}, {"because", 0x2235}, {"becyrillic", 0x431}, {"benarmenian", 0x562}, {"beta", 0x3B2},
    {"betasymbolgreek", 0x3D0}, {"bhook", 0x253}, {"bilabialclick", 0x298}, {"blackcircle", 0x25CF}, {"blackdiamond", 0x25C6}, {"blacklowerlefttriangle", 0x25E3},
    {"blacklowerrighttriangle", 0x25E2}, {"blackrectangle", 0x25AC}, {"blacksmallsquare", 0x25AA}, {"blacksmilingface", 0x263B}, {"blacksquare", 0x25A0},
    {"blackstar", 0x2605}, {"blackupperlefttriangle", 0x25E4}, {"blackupperrighttriangle", 0x25E5}, {"blackuppointingtriangle", 0x25B2}, {"blank", 0x2423},
    {"block", 0x2588}, {"bparen", 0x249D}, {"braceex", 0x23AA}, {"braceleft", 0x7B}, {"braceleftbt", 0x23A9}, {"braceleftmid", 0x23A8}, {"bracelefttp", 0x23A7},
    {"braceright", 0x7D}, {"bracerightbt", 0x23AD}, {"bracerightmid", 0x23AC}, {"bracerighttp", 0x23AB}, {"bracketleft", 0x5B}, {"bracketleftbt", 0x23A3},
    {"bracketleftex", 0x23A2}, {"bracketlefttp", 0x23A1}, {"bracketright", 0x5D}, {"bracketrightbt", 0x23A6}, {"bracketrightex", 0x23A5}, {"bracketrighttp", 0x23A4},
    {"breve", 0x2D8}, {"brevebelowcmb", 0x32E}, {"brevecmb", 0x306}, {"breveinvertedbelowcmb", 0x32F}, {"breveinvertedcmb", 0x311}, {"breveinverteddoublecmb", 0x361},
    {"bridgebelowcmb", 0x32A}, {"bridgeinvertedbelowcmb", 0x33A}, {"brokenbar", 0xA6}, {"bstroke", 0x180}, {"btopbar", 0x183}, {"bullet", 0x2022},
    {"bulletinverse", 0x25D8}, {"bulletoperator", 0x2219}, {"bullseye", 0x25CE}, {"c", 0x63}, {"caarmenian", 0x56E}, {"cacute", 0x107}, {"candrabinducmb", 0x310},
    {"capslock", 0x21EA}, {"careof", 0x2105}, {"caron", 0x2C7}, {"caronbelowcmb", 0x32C}, {"caroncmb", 0x30C}, {"carriagereturn", 0x21B5}, {"ccaron", 0x10D},
    {"ccedilla", 0xE7}, {"ccircle", 0x24D2}, {"ccircumflex", 0x109}, {"ccurl", 0x255}, {"cdot", 0x10B}, {"cdotaccent", 0x10B}, {"cedilla", 0xB8}, {"cedillacmb", 0x327},
    {"cent", 0xA2}, {"centigrade", 0x2103}, {"chaarmenian", 0x579}, {"cheabkhasiancyrillic", 0x4BD}, {"checyrillic", 0x447}, {"chedescendercyrillic", 0x4B7},
    {"chedieresiscyrillic", 0x4F5}, {"cheharmenian", 0x573}, {"chekhakassiancyrillic", 0x4CC}, {"chi", 0x3C7}, {"chook", 0x188}, {"circle", 0x25CB},
    {"circlemultiply", 0x2297}, {"circleot", 0x2299}, {"circleplus", 0x2295}, {"circlewithlefthalfblack", 0x25D0}, {"circumflex", 0x2C6}, {"circumflexbelowcmb", 0x32D},
    {"circumflexcmb", 0x302}, {"clear", 0x2327}, {"clickalveolar", 0x1C2}, {"clickdental", 0x1C0}, {"clicklateral", 0x1C1}, {"clickretroflex", 0x1C3}, {"club", 0x2663},
    {"clubsuitblack", 0x2663}, {"clubsuitwhite", 0x2667}, {"coarmenian", 0x581}, {"colon", 0x3A}, {"colonmonetary", 0x20A1}, {"colonsign", 0x20A1},
    {"colontriangularhalfmod", 0x2D1}, {"colontriangularmod", 0x2D0}, {"comma", 0x2C}, {"commaabovecmb", 0x313}, {"commaaboverightcmb", 0x315}, {"commaaccent", 0xF6C3},
    {"commaarmenian", 0x55D}, {"commareversedabovecmb", 0x314}, {"commareversedmod", 0x2BD}, {"commaturnedabovecmb", 0x312}, {"commaturnedmod", 0x2BB},
    {"compass", 0x263C}, {"congruent", 0x2245}, {"contourintegral", 0x222E}, {"control", 0x2303}, {"controlACK", 0x6}, {"controlBEL", 0x7}, {"controlBS", 0x8},
    {"controlCAN", 0x18}, {"controlCR", 0xD}, {"controlDC1", 0x11}, {"controlDC2", 0x12}, {"controlDC3", 0x13}, {"controlDC4", 0x14}, {"controlDEL", 0x7F},
    {"controlDLE", 0x10}, {"controlEM", 0x19}, {"controlENQ", 0x5}, {"controlEOT", 0x4}, {"controlESC", 0x1B}, {"controlETB", 0x17}, {"controlETX", 0x3},
    {"controlFF", 0xC}, {"controlFS", 0x1C}, {"controlGS", 0x1D}, {"controlHT", 0x9}, {"controlLF", 0xA}, {"controlNAK", 0x15}, {"controlRS", 0x1E}, {"controlSI", 0xF},
    {"controlSO", 0xE}, {"controlSOT", 0x2}, {"controlSTX", 0x1}, {"controlSUB", 0x1A}, {"controlSYN", 0x16}, {"controlUS", 0x1F}, {"controlVT", 0xB},
    {"copyright", 0xA9}, {"copyrightsans", 0xA9}, {"copyrightserif", 0xA9}, {"cparen", 0x249E}, {"cruzeiro", 0x20A2}, {"cstretched", 0x297}, {"curlyand", 0x22CF},
    {"curlyor", 0x22CE}, {"currency", 0xA4}, {"d", 0x64}, {"daarmenian", 0x564}, {"dagger", 0x2020}, {"daggerdbl", 0x2021}, {"dblarchinvertedbelowcmb", 0x32B},
    {"dblarrowleft", 0x21D4}, {"dblarrowright", 0x21D2}, {"dblgravecmb", 0x30F}, {"dblintegral", 0x222C}, {"dbllowline", 0x2017}, {"dbllowlinecmb", 0x333},
    {"dbloverlinecmb", 0x33F}, {"dblprimemod", 0x2BA}, {"dblverticalbar", 0x2016}, {"dblverticallineabovecmb", 0x30E}, {"dcaron", 0x10F}, {"dcircle", 0x24D3},
    {"dcroat", 0x111}, {"decyrillic", 0x434}, {"degree", 0xB0}, {"deicoptic", 0x3EF}, {"deleteleft", 0x232B}, {"deleteright", 0x2326}, {"delta", 0x3B4},
    {"deltaturned", 0x18D}, {"dezh", 0x2A4}, {"dhook", 0x257}, {"dialytikatonos", 0x385}, {"dialytikatonoscmb", 0x344}, {"diamond", 0x2666}, {"diamondsuitwhite", 0x2662},
    {"dieresis", 0xA8}, {"dieresisbelowcmb", 0x324}, {"dieresiscmb", 0x308}, {"dieresistonos", 0x385}, {"divide", 0xF7}, {"divides", 0x2223}, {"divisionslash", 0x2215},
    {"djecyrillic", 0x452}, {"dkshade", 0x2593}, {"dmacron", 0x111}, {"dnblock", 0x2584}, {"dollar", 0x24}, {"dong", 0x20AB}, {"dotaccent", 0x2D9},
    {"dotaccentcmb", 0x307}, {"dotbelowcmb", 0x323}, {"dotbelowcomb", 0x323}, {"dotlessi", 0x131}, {"dotlessj", 0x237}, {"dotlessjstrokehook", 0x284},
    {"dotmath", 0x22C5}, {"dottedcircle", 0x25CC}, {"downtackbelowcmb", 0x31E}, {"downtackmod", 0x2D5}, {"dparen", 0x249F}, {"dtail", 0x256}, {"dtopbar", 0x18C},
    {"dz", 0x1F3}, {"dzaltone", 0x2A3}, {"dzcaron", 0x1C6}, {"dzcurl", 0x2A5}, {"dzeabkhasiancyrillic", 0x4E1}, {"dzecyrillic", 0x455}, {"dzhecyrillic", 0x45F},
    {"e", 0x65}, {"eacute", 0xE9}, {"earth", 0x2641}, {"ebreve", 0x115}, {"ecaron", 0x11B}, {"echarmenian", 0x565}, {"echyiwnarmenian", 0x587}, {"ecircle", 0x24D4},
    {"ecircumflex", 0xEA}, {"ecyrillic", 0x454}, {"edblgrave", 0x205}, {"edieresis", 0xEB}, {"edot", 0x117}, {"edotaccent", 0x117}, {"efcyrillic", 0x444},
    {"egrave", 0xE8}, {"eharmenian", 0x567}, {"eight", 0x38}, {"eightcircle", 0x2467}, {"eighteencircle", 0x2471}, {"eighteenparen", 0x2485}, {"eighteenperiod", 0x2499},
    {"eighthnotebeamed", 0x266B}, {"eightinferior", 0x2088}, {"eightparen", 0x247B}, {"eightperiod", 0x248F}, {"eightroman", 0x2177}, {"eightsuperior", 0x2078},
    {"einvertedbreve", 0x207}, {"eiotifiedcyrillic", 0x465}, {"elcyrillic", 0x43B}, {"element", 0x2208}, {"elevencircle", 0x246A}, {"elevenparen", 0x247E},
    {"elevenperiod", 0x2492}, {"elevenroman", 0x217A}, {"ellipsis", 0x2026}, {"ellipsisvertical", 0x22EE}, {"emacron", 0x113}, {"emcyrillic", 0x43C}, {"emdash", 0x2014},
    {"emphasismarkarmenian", 0x55B}, {"emptyset", 0x2205}, {"encyrillic", 0x43D}, {"endash", 0x2013}, {"endescendercyrillic", 0x4A3}, {"eng", 0x14B},
    {"enghecyrillic", 0x4A5}, {"enhookcyrillic", 0x4C8}, {"enspace", 0x2002}, {"eogonek", 0x119}, {"eopen", 0x25B}, {"eopenclosed", 0x29A}, {"eopenreversed", 0x25C},
    {"eopenreversedclosed", 0x25E}, {"eopenreversedhook", 0x25D}, {"eparen", 0x24A0}, {"epsilon", 0x3B5}, {"epsilontonos", 0x3AD}, {"equal", 0x3D},
    {"equalsuperior", 0x207C}, {"equivalence", 0x2261}, {"ercyrillic", 0x440}, {"ereversed", 0x258}, {"ereversedcyrillic", 0x44D}, {"escyrillic", 0x441},
    {"esdescendercyrillic", 0x4AB}, {"esh", 0x283}, {"eshcurl", 0x286}, {"eshreversedloop", 0x1AA}, {"eshsquatreversed", 0x285}, {"estimated", 0x212E}, {"eta", 0x3B7},
    {"etarmenian", 0x568}, {"etatonos", 0x3AE}, {"eth", 0xF0}, {"eturned", 0x1DD}, {"euro", 0x20AC}, {"exclam", 0x21}, {"exclamarmenian", 0x55C}, {"exclamdbl", 0x203C},
    {"exclamdown", 0xA1}, {"existential", 0x2203}, {"ezh", 0x292}, {"ezhcaron", 0x1EF}, {"ezhcurl", 0x293}, {"ezhreversed", 0x1B9}, {"ezhtail", 0x1BA}, {"f", 0x66},
    {"fahrenheit", 0x2109}, {"fcircle", 0x24D5}, {"feharmenian", 0x586}, {"feicoptic", 0x3E5}, {"female", 0x2640}, {"ff", 0xFB00}, {"ffi", 0xFB03}, {"ffl", 0xFB04},
    {"fi", 0xFB01}, {"fifteencircle", 0x246E}, {"fifteenparen", 0x2482}, {"fifteenperiod", 0x2496}, {"figuredash", 0x2012}, {"filledbox", 0x25A0}, {"filledrect", 0x25AC},
    {"firsttonechinese", 0x2C9}, {"fisheye", 0x25C9}, {"fitacyrillic", 0x473}, {"five", 0x35}, {"fivecircle", 0x2464}, {"fiveeighths", 0x215D}, {"fiveinferior", 0x2085},
    {"fiveparen", 0x2478}, {"fiveperiod", 0x248C}, {"fiveroman", 0x2174}, {"fivesuperior", 0x2075}, {"fl", 0xFB02}, {"florin", 0x192}, {"forall", 0x2200}, {"four", 0x34},
    {"fourcircle", 0x2463}, {"fourinferior", 0x2084}, {"fourparen", 0x2477}, {"fourperiod", 0x248B}, {"fourroman", 0x2173}, {"foursuperior", 0x2074},
    {"fourteencircle", 0x246D}, {"fourteenparen", 0x2481}, {"fourteenperiod", 0x2495}, {"fourthtonechinese", 0x2CB}, {"fparen", 0x24A1}, {"fraction", 0x2044},
    {"franc", 0x20A3}, {"g", 0x67}, {"gacute", 0x1F5}, {"gamma", 0x3B3}, {"gammalatinsmall", 0x263}, {"gammasuperior", 0x2E0}, {"gangiacoptic", 0x3EB}, {"gbreve", 0x11F},
    {"gcaron", 0x1E7}, {"gcedilla", 0x123}, {"gcircle", 0x24D6}, {"gcircumflex", 0x11D}, {"gcommaaccent", 0x123}, {"gdot", 0x121}, {"gdotaccent", 0x121},
    {"gecyrillic", 0x433}, {"geometricallyequal", 0x2251}, {"germandbls", 0xDF}, {"ghadarmenian", 0x572}, {"ghemiddlehookcyrillic", 0x495}, {"ghestrokecyrillic", 0x493},
    {"gheupturncyrillic", 0x491}, {"ghook", 0x260}, {"gimarmenian", 0x563}, {"gjecyrillic", 0x453}, {"glottalinvertedstroke", 0x1BE}, {"glottalstop", 0x294},
    {"glottalstopinverted", 0x296}, {"glottalstopmod", 0x2C0}, {"glottalstopreversed", 0x295}, {"glottalstopreversedmod", 0x2C1}, {"glottalstopstroke", 0x2A1},
    {"gparen", 0x24A2}, {"gradient", 0x2207}, {"grave", 0x60}, {"gravebelowcmb", 0x316}, {"gravecmb", 0x300}, {"gravecomb", 0x300}, {"gravelowmod", 0x2CE},
    {"gravetonecmb", 0x340}, {"greater", 0x3E}, {"greaterequal", 0x2265}, {"greaterequalorless", 0x22DB}, {"greaterorequivalent", 0x2273}, {"greaterorless", 0x2277},
    {"greateroverequal", 0x2267}, {"gscript", 0x261}, {"gstroke", 0x1E5}, {"guillemotleft", 0xAB}, {"guillemotright", 0xBB}, {"guilsinglleft", 0x2039},
    {"guilsinglright", 0x203A}, {"h", 0x68}, {"haabkhasiancyrillic", 0x4A9}, {"hadescendercyrillic", 0x4B3}, {"hardsigncyrillic", 0x44A}, {"harpoonleftbarbup", 0x21BC},
    {"harpoonrightbarbup", 0x21C0}, {"hbar", 0x127}, {"hcircle", 0x24D7}, {"hcircumflex", 0x125}, {"heart", 0x2665}, {"heartsuitblack", 0x2665},
    {"heartsuitwhite", 0x2661}, {"henghook", 0x267}, {"hhook", 0x266}, {"hhooksuperior", 0x2B1}, {"hoarmenian", 0x570}, {"hookabovecomb", 0x309}, {"hookcmb", 0x309},
    {"hookpalatalizedbelowcmb", 0x321}, {"hookretroflexbelowcmb", 0x322}, {"horicoptic", 0x3E9}, {"horizontalbar", 0x2015}, {"horncmb", 0x31B}, {"hotsprings", 0x2668},
    {"house", 0x2302}, {"hparen", 0x24A3}, {"hsuperior", 0x2B0}, {"hturned", 0x265}, {"hungarumlaut", 0x2DD}, {"hungarumlautcmb", 0x30B}, {"hv", 0x195}, {"hyphen", 0x2D},
    {"hyphentwo", 0x2010}, {"i", 0x69}, {"iacute", 0xED}, {"iacyrillic", 0x44F}, {"ibreve", 0x12D}, {"icaron", 0x1D0}, {"icircle", 0x24D8}, {"icircumflex", 0xEE},
    {"icyrillic", 0x456}, {"idblgrave", 0x209}, {"idieresis", 0xEF}, {"idieresiscyrillic", 0x4E5}, {"iebrevecyrillic", 0x4D7}, {"iecyrillic", 0x435}, {"igrave", 0xEC},
    {"iicyrillic", 0x438}, {"iinvertedbreve", 0x20B}, {"iishortcyrillic", 0x439}, {"ij", 0x133}, {"ilde", 0x2DC}, {"imacron", 0x12B}, {"imacroncyrillic", 0x4E3},
    {"increment", 0x2206}, {"infinity", 0x221E}, {"iniarmenian", 0x56B}, {"integral", 0x222B}, {"integralbottom", 0x2321}, {"integralbt", 0x2321}, {"integralex", 0x23AE},
    {"integraltop", 0x2320}, {"integraltp", 0x2320}, {"intersection", 0x2229}, {"invbullet", 0x25D8}, {"invcircle", 0x25D9}, {"invsmileface", 0x263B},
    {"iocyrillic", 0x451}, {"iogonek", 0x12F}, {"iota", 0x3B9}, {"iotadieresis", 0x3CA}, {"iotadieresistonos", 0x390}, {"iotalatin", 0x269}, {"iotatonos", 0x3AF},
    {"iparen", 0x24A4}, {"istroke", 0x268}, {"itilde", 0x129}, {"iucyrillic", 0x44E}, {"izhitsacyrillic", 0x475}, {"izhitsadblgravecyrillic", 0x477}, {"j", 0x6A},
    {"jaarmenian", 0x571}, {"jcaron", 0x1F0}, {"jcircle", 0x24D9}, {"jcircumflex", 0x135}, {"jcrossedtail", 0x29D}, {"jdotlessstroke", 0x25F}, {"jecyrillic", 0x458},
    {"jheharmenian", 0x57B}, {"jparen", 0x24A5}, {"jsuperior", 0x2B2}, {"k", 0x6B}, {"kabashkircyrillic", 0x4A1}, {"kacyrillic", 0x43A}, {"kadescendercyrillic", 0x49B},
    {"kahookcyrillic", 0x4C4}, {"kappa", 0x3BA}, {"kappasymbolgreek", 0x3F0}, {"kastrokecyrillic", 0x49F}, {"kcaron", 0x1E9}, {"kcedilla", 0x137}, {"kcircle", 0x24DA},
    {"kcommaaccent", 0x137}, {"keharmenian", 0x584}, {"kenarmenian", 0x56F}, {"kgreenlandic", 0x138}, {"khacyrillic", 0x445}, {"kheicoptic", 0x3E7}, {"khook", 0x199},
    {"kjecyrillic", 0x45C}, {"koppacyrillic", 0x481}, {"koroniscmb", 0x343}, {"kparen", 0x24A6}, {"ksicyrillic", 0x46F}, {"kturned", 0x29E}, {"l", 0x6C},
    {"lacute", 0x13A}, {"lambda", 0x3BB}, {"lambdastroke", 0x19B}, {"largecircle", 0x25EF}, {"lbar", 0x19A}, {"lbelt", 0x26C}, {"lcaron", 0x13E}, {"lcedilla", 0x13C},
    {"lcircle", 0x24DB}, {"lcommaaccent", 0x13C}, {"ldot", 0x140}, {"ldotaccent", 0x140}, {"leftangleabovecmb", 0x31A}, {"lefttackbelowcmb", 0x318}, {"less", 0x3C},
    {"lessequal", 0x2264}, {"lessequalorgreater", 0x22DA}, {"lessorequivalent", 0x2272}, {"lessorgreater", 0x2276}, {"lessoverequal", 0x2266}, {"lezh", 0x26E},
    {"lfblock", 0x258C}, {"lhookretroflex", 0x26D}, {"lira", 0x20A4}, {"liwnarmenian", 0x56C}, {"lj", 0x1C9}, {"ljecyrillic", 0x459}, {"lmiddletilde", 0x26B},
    {"logicaland", 0x2227}, {"logicalnot", 0xAC}, {"logicalnotreversed", 0x2310}, {"logicalor", 0x2228}, {"longs", 0x17F}, {"lowlinecmb", 0x332}, {"lozenge", 0x25CA},
    {"lparen", 0x24A7}, {"lslash", 0x142}, {"lsquare", 0x2113}, {"ltshade", 0x2591}, {"m", 0x6D}, {"macron", 0xAF}, {"macronbelowcmb", 0x331}, {"macroncmb", 0x304},
    {"macronlowmod", 0x2CD}, {"male", 0x2642}, {"mars", 0x2642}, {"mcircle", 0x24DC}, {"menarmenian", 0x574}, {"mhook", 0x271}, {"middot", 0xB7}, {"minus", 0x2212},
    {"minusbelowcmb", 0x320}, {"minuscircle", 0x2296}, {"minusmod", 0x2D7}, {"minusplus", 0x2213}, {"minute", 0x2032}, {"mlonglegturned", 0x270}, {"mparen", 0x24A8},
    {"mturned", 0x26F}, {"mu", 0xB5}, {"mu1", 0xB5}, {"muchgreater", 0x226B}, {"muchless", 0x226A}, {"mugreek", 0x3BC}, {"multiply", 0xD7}, {"musicalnote", 0x266A},
    {"musicalnotedbl", 0x266B}, {"musicflatsign", 0x266D}, {"musicsharpsign", 0x266F}, {"n", 0x6E}, {"nabla", 0x2207}, {"nacute", 0x144}, {"napostrophe", 0x149},
    {"nbspace", 0xA0}, {"ncaron", 0x148}, {"ncedilla", 0x146}, {"ncircle", 0x24DD}, {"ncommaaccent", 0x146}, {"newsheqelsign", 0x20AA}, {"nhookleft", 0x272},
    {"nhookretroflex", 0x273}, {"nine", 0x39}, {"ninecircle", 0x2468}, {"nineinferior", 0x2089}, {"nineparen", 0x247C}, {"nineperiod", 0x2490}, {"nineroman", 0x2178},
    {"ninesuperior", 0x2079}, {"nineteencircle", 0x2472}, {"nineteenparen", 0x2486}, {"nineteenperiod", 0x249A}, {"nj", 0x1CC}, {"njecyrillic", 0x45A},
    {"nlegrightlong", 0x19E}, {"nonbreakingspace", 0xA0}, {"notcontains", 0x220C}, {"notelement", 0x2209}, {"notelementof", 0x2209}, {"notequal", 0x2260},
    {"notgreater", 0x226F}, {"notgreaternorequal", 0x2271}, {"notgreaternorless", 0x2279}, {"notidentical", 0x2262}, {"notless", 0x226E}, {"notlessnorequal", 0x2270},
    {"notparallel", 0x2226}, {"notprecedes", 0x2280}, {"notsubset", 0x2284}, {"notsucceeds", 0x2281}, {"notsuperset", 0x2285}, {"nowarmenian", 0x576}, {"nparen", 0x24A9},
    {"nsuperior", 0x207F}, {"ntilde", 0xF1}, {"nu", 0x3BD}, {"numbersign", 0x23}, {"numeralsigngreek", 0x374}, {"numeralsignlowergreek", 0x375}, {"numero", 0x2116},
    {"o", 0x6F}, {"oacute", 0xF3}, {"obarred", 0x275}, {"obarredcyrillic", 0x4E9}, {"obarreddieresiscyrillic", 0x4EB}, {"obreve", 0x14F}, {"ocaron", 0x1D2},
    {"ocircle", 0x24DE}, {"ocircumflex", 0xF4}, {"ocyrillic", 0x43E}, {"odblacute", 0x151}, {"odblgrave", 0x20D}, {"odieresis", 0xF6}, {"odieresiscyrillic", 0x4E7},
    {"oe", 0x153}, {"ogonek", 0x2DB}, {"ogonekcmb", 0x328}, {"ograve", 0xF2}, {"oharmenian", 0x585}, {"ohorn", 0x1A1}, {"ohungarumlaut", 0x151}, {"oi", 0x1A3},
    {"oinvertedbreve", 0x20F}, {"omacron", 0x14D}, {"omega", 0x3C9}, {"omega1", 0x3D6}, {"omegacyrillic", 0x461}, {"omegalatinclosed", 0x277},
    {"omegaroundcyrillic", 0x47B}, {"omegatitlocyrillic", 0x47D}, {"omegatonos", 0x3CE}, {"omicron", 0x3BF}, {"omicrontonos", 0x3CC}, {"one", 0x31},
    {"onecircle", 0x2460}, {"onedotenleader", 0x2024}, {"oneeighth", 0x215B}, {"onehalf", 0xBD}, {"oneinferior", 0x2081}, {"oneparen", 0x2474}, {"oneperiod", 0x2488},
    {"onequarter", 0xBC}, {"oneroman", 0x2170}, {"onesuperior", 0xB9}, {"onethird", 0x2153}, {"oogonek", 0x1EB}, {"oogonekmacron", 0x1ED}, {"oopen", 0x254},
    {"oparen", 0x24AA}, {"openbullet", 0x25E6}, {"option", 0x2325}, {"ordfeminine", 0xAA}, {"ordmasculine", 0xBA}, {"orthogonal", 0x221F}, {"oslash", 0xF8},
    {"oslashacute", 0x1FF}, {"ostrokeacute", 0x1FF}, {"otcyrillic", 0x47F}, {"otilde", 0xF5}, {"overline", 0x203E}, {"overlinecmb", 0x305}, {"overscore", 0xAF},
    {"p", 0x70}, {"pagedown", 0x21DF}, {"pageup", 0x21DE}, {"palochkacyrillic", 0x4C0}, {"paragraph", 0xB6}, {"parallel", 0x2225}, {"parenleft", 0x28},
    {"parenleftbt", 0x239D}, {"parenleftex", 0x239C}, {"parenleftinferior", 0x208D}, {"parenleftsuperior", 0x207D}, {"parenlefttp", 0x239B}, {"parenright", 0x29},
    {"parenrightbt", 0x23A0}, {"parenrightex", 0x239F}, {"parenrightinferior", 0x208E}, {"parenrightsuperior", 0x207E}, {"parenrighttp", 0x239E}, {"partialdiff", 0x2202},
    {"pcircle", 0x24DF}, {"pecyrillic", 0x43F}, {"peharmenian", 0x57A}, {"pemiddlehookcyrillic", 0x4A7}, {"percent", 0x25}, {"period", 0x2E}, {"periodarmenian", 0x589},
    {"periodcentered", 0xB7}, {"perispomenigreekcmb", 0x342}, {"perpendicular", 0x22A5}, {"perthousand", 0x2030}, {"peseta", 0x20A7}, {"phi", 0x3C6}, {"phi1", 0x3D5},
    {"philatin", 0x278}, {"phisymbolgreek", 0x3D5}, {"phook", 0x1A5}, {"pi", 0x3C0}, {"pisymbolgreek", 0x3D6}, {"piwrarmenian", 0x583}, {"plus", 0x2B},
    {"plusbelowcmb", 0x31F}, {"pluscircle", 0x2295}, {"plusminus", 0xB1}, {"plusmod", 0x2D6}, {"plussuperior", 0x207A}, {"pointingindexdownwhite", 0x261F},
    {"pointingindexleftwhite", 0x261C}, {"pointingindexrightwhite", 0x261E}, {"pointingindexupwhite", 0x261D}, {"pparen", 0x24AB}, {"precedes", 0x227A},
    {"prescription", 0x211E}, {"primemod", 0x2B9}, {"primereversed", 0x2035}, {"product", 0x220F}, {"projective", 0x2305}, {"propellor", 0x2318},
    {"propersubset", 0x2282}, {"propersuperset", 0x2283}, {"proportion", 0x2237}, {"proportional", 0x221D}, {"psi", 0x3C8}, {"psicyrillic", 0x471}, {"q", 0x71},
    {"qcircle", 0x24E0}, {"qhook", 0x2A0}, {"qparen", 0x24AC}, {"quarternote", 0x2669}, {"question", 0x3F}, {"questionarmenian", 0x55E}, {"questiondown", 0xBF},
    {"questiongreek", 0x37E}, {"quotedbl", 0x22}, {"quotedblbase", 0x201E}, {"quotedblleft", 0x201C}, {"quotedblright", 0x201D}, {"quoteleft", 0x2018},
    {"quoteleftreversed", 0x201B}, {"quotereversed", 0x201B}, {"quoteright", 0x2019}, {"quoterightn", 0x149}, {"quotesinglbase", 0x201A}, {"quotesingle", 0x27},
    {"r", 0x72}, {"raarmenian", 0x57C}, {"racute", 0x155}, {"radical", 0x221A}, {"radicalex", 0x203E}, {"ramshorn", 0x264}, {"ratio", 0x2236}, {"rcaron", 0x159},
    {"rcedilla", 0x157}, {"rcircle", 0x24E1}, {"rcommaaccent", 0x157}, {"rdblgrave", 0x211}, {"referencemark", 0x203B}, {"reflexsubset", 0x2286},
    {"reflexsuperset", 0x2287}, {"registered", 0xAE}, {"registersans", 0xAE}, {"registerserif", 0xAE}, {"reharmenian", 0x580}, {"reversedtilde", 0x223D},
    {"revlogicalnot", 0x2310}, {"rfishhook", 0x27E}, {"rfishhookreversed", 0x27F}, {"rho", 0x3C1}, {"rhook", 0x27D}, {"rhookturned", 0x27B},
    {"rhookturnedsuperior", 0x2B5}, {"rhosymbolgreek", 0x3F1}, {"rhotichookmod", 0x2DE}, {"rightangle", 0x221F}, {"righttackbelowcmb", 0x319}, {"righttriangle", 0x22BF},
    {"ring", 0x2DA}, {"ringbelowcmb", 0x325}, {"ringcmb", 0x30A}, {"ringhalfleft", 0x2BF}, {"ringhalfleftarmenian", 0x559}, {"ringhalfleftbelowcmb", 0x31C},
    {"ringhalfleftcentered", 0x2D3}, {"ringhalfright", 0x2BE}, {"ringhalfrightbelowcmb", 0x339}, {"ringhalfrightcentered", 0x2D2}, {"rinvertedbreve", 0x213},
    {"rlongleg", 0x27C}, {"rlonglegturned", 0x27A}, {"rparen", 0x24AD}, {"rtblock", 0x2590}, {"rturned", 0x279}, {"rturnedsuperior", 0x2B4}, {"s", 0x73},
    {"sacute", 0x15B}, {"scaron", 0x161}, {"scedilla", 0x15F}, {"schwa", 0x259}, {"schwacyrillic", 0x4D9}, {"schwadieresiscyrillic", 0x4DB}, {"schwahook", 0x25A},
    {"scircle", 0x24E2}, {"scircumflex", 0x15D}, {"scommaaccent", 0x219}, {"seagullbelowcmb", 0x33C}, {"second", 0x2033}, {"secondtonechinese", 0x2CA}, {"section", 0xA7},
    {"seharmenian", 0x57D}, {"semicolon", 0x3B}, {"seven", 0x37}, {"sevencircle", 0x2466}, {"seveneighths", 0x215E}, {"seveninferior", 0x2087}, {"sevenparen", 0x247A},
    {"sevenperiod", 0x248E}, {"sevenroman", 0x2176}, {"sevensuperior", 0x2077}, {"seventeencircle", 0x2470}, {"seventeenparen", 0x2484}, {"seventeenperiod", 0x2498},
    {"sfthyphen", 0xAD}, {"shaarmenian", 0x577}, {"shacyrillic", 0x448}, {"shade", 0x2592}, {"shadedark", 0x2593}, {"shadelight", 0x2591}, {"shademedium", 0x2592},
    {"shchacyrillic", 0x449}, {"sheicoptic", 0x3E3}, {"sheqel", 0x20AA}, {"sheqelhebrew", 0x20AA}, {"shhacyrillic", 0x4BB}, {"shimacoptic", 0x3ED}, {"shook", 0x282},
    {"sigma", 0x3C3}, {"sigma1", 0x3C2}, {"sigmafinal", 0x3C2}, {"sigmalunatesymbolgreek", 0x3F2}, {"similar", 0x223C}, {"six", 0x36}, {"sixcircle", 0x2465},
    {"sixinferior", 0x2086}, {"sixparen", 0x2479}, {"sixperiod", 0x248D}, {"sixroman", 0x2175}, {"sixsuperior", 0x2076}, {"sixteencircle", 0x246F},
    {"sixteenparen", 0x2483}, {"sixteenperiod", 0x2497}, {"slash", 0x2F}, {"slong", 0x17F}, {"smileface", 0x263A}, {"softhyphen", 0xAD}, {"softsigncyrillic", 0x44C},
    {"soliduslongoverlaycmb", 0x338}, {"solidusshortoverlaycmb", 0x337}, {"space", 0x20}, {"spacehackarabic", 0x20}, {"spade", 0x2660}, {"spadesuitblack", 0x2660},
    {"spadesuitwhite", 0x2664}, {"sparen", 0x24AE}, {"squarebelowcmb", 0x33B}, {"squarehorizontalfill", 0x25A4}, {"squareverticalfill", 0x25A5}, {"sterling", 0xA3},
    {"strokelongoverlaycmb", 0x336}, {"strokeshortoverlaycmb", 0x335}, {"subset", 0x2282}, {"subsetnotequal", 0x228A}, {"subsetorequal", 0x2286}, {"succeeds", 0x227B},
    {"suchthat", 0x220B}, {"summation", 0x2211}, {"sun", 0x263C}, {"superset", 0x2283}, {"supersetnotequal", 0x228B}, {"supersetorequal", 0x2287}, {"t", 0x74},
    {"tackdown", 0x22A4}, {"tackleft", 0x22A3}, {"tau", 0x3C4}, {"tbar", 0x167}, {"tcaron", 0x165}, {"tccurl", 0x2A8}, {"tcedilla", 0x163}, {"tcircle", 0x24E3},
    {"tcommaaccent", 0x163}, {"tecyrillic", 0x442}, {"tedescendercyrillic", 0x4AD}, {"telephone", 0x2121}, {"telephoneblack", 0x260E}, {"tencircle", 0x2469},
    {"tenparen", 0x247D}, {"tenperiod", 0x2491}, {"tenroman", 0x2179}, {"tesh", 0x2A7}, {"tetsecyrillic", 0x4B5}, {"thereexists", 0x2203}, {"therefore", 0x2234},
    {"theta", 0x3B8}, {"theta1", 0x3D1}, {"thetasymbolgreek", 0x3D1}, {"thirteencircle", 0x246C}, {"thirteenparen", 0x2480}, {"thirteenperiod", 0x2494}, {"thook", 0x1AD},
    {"thorn", 0xFE}, {"thousandcyrillic", 0x482}, {"three", 0x33}, {"threecircle", 0x2462}, {"threeeighths", 0x215C}, {"threeinferior", 0x2083}, {"threeparen", 0x2476},
    {"threeperiod", 0x248A}, {"threequarters", 0xBE}, {"threeroman", 0x2172}, {"threesuperior", 0xB3}, {"tilde", 0x2DC}, {"tildebelowcmb", 0x330}, {"tildecmb", 0x303},
    {"tildecomb", 0x303}, {"tildedoublecmb", 0x360}, {"tildeoperator", 0x223C}, {"tildeoverlaycmb", 0x334}, {"tildeverticalcmb", 0x33E}, {"timescircle", 0x2297},
    {"titlocyrilliccmb", 0x483}, {"tiwnarmenian", 0x57F}, {"toarmenian", 0x569}, {"tonebarextrahighmod", 0x2E5}, {"tonebarextralowmod", 0x2E9}, {"tonebarhighmod", 0x2E6},
    {"tonebarlowmod", 0x2E8}, {"tonebarmidmod", 0x2E7}, {"tonefive", 0x1BD}, {"tonesix", 0x185}, {"tonetwo", 0x1A8}, {"tonos", 0x384}, {"tpalatalhook", 0x1AB},
    {"tparen", 0x24AF}, {"trademark", 0x2122}, {"trademarksans", 0x2122}, {"trademarkserif", 0x2122}, {"tretroflexhook", 0x288}, {"triagdn", 0x25BC}, {"triaglf", 0x25C4},
    {"triagrt", 0x25BA}, {"triagup", 0x25B2}, {"ts", 0x2A6}, {"tsecyrillic", 0x446}, {"tshecyrillic", 0x45B}, {"tturned", 0x287}, {"twelvecircle", 0x246B},
    {"twelveparen", 0x247F}, {"twelveperiod", 0x2493}, {"twelveroman", 0x217B}, {"twentycircle", 0x2473}, {"twentyparen", 0x2487}, {"twentyperiod", 0x249B},
    {"two", 0x32}, {"twocircle", 0x2461}, {"twodotenleader", 0x2025}, {"twodotleader", 0x2025}, {"twoinferior", 0x2082}, {"twoparen", 0x2475}, {"twoperiod", 0x2489},
    {"tworoman", 0x2171}, {"twostroke", 0x1BB}, {"twosuperior", 0xB2}, {"twothirds", 0x2154}, {"u", 0x75}, {"uacute", 0xFA}, {"ubar", 0x289}, {"ubreve", 0x16D},
    {"ucaron", 0x1D4}, {"ucircle", 0x24E4}, {"ucircumflex", 0xFB}, {"ucyrillic", 0x443}, {"udblacute", 0x171}, {"udblgrave", 0x215}, {"udieresis", 0xFC},
    {"udieresisacute", 0x1D8}, {"udieresiscaron", 0x1DA}, {"udieresiscyrillic", 0x4F1}, {"udieresisgrave", 0x1DC}, {"udieresismacron", 0x1D6}, {"ugrave", 0xF9},
    {"uhorn", 0x1B0}, {"uhungarumlaut", 0x171}, {"uhungarumlautcyrillic", 0x4F3}, {"uinvertedbreve", 0x217}, {"ukcyrillic", 0x479}, {"umacron", 0x16B},
    {"umacroncyrillic", 0x4EF}, {"underscore", 0x5F}, {"underscoredbl", 0x2017}, {"union", 0x222A}, {"universal", 0x2200}, {"uogonek", 0x173}, {"uparen", 0x24B0},
    {"upblock", 0x2580}, {"upsilon", 0x3C5}, {"upsilondieresis", 0x3CB}, {"upsilondieresistonos", 0x3B0}, {"upsilonlatin", 0x28A}, {"upsilontonos", 0x3CD},
    {"uptackbelowcmb", 0x31D}, {"uptackmod", 0x2D4}, {"uring", 0x16F}, {"ushortcyrillic", 0x45E}, {"ustraightcyrillic", 0x4AF}, {"ustraightstrokecyrillic", 0x4B1},
    {"utilde", 0x169}, {"v", 0x76}, {"vcircle", 0x24E5}, {"vecyrillic", 0x432}, {"venus", 0x2640}, {"verticalbar", 0x7C}, {"verticallineabovecmb", 0x30D},
    {"verticallinebelowcmb", 0x329}, {"verticallinelowmod", 0x2CC}, {"verticallinemod", 0x2C8}, {"vewarmenian", 0x57E}, {"vhook", 0x28B}, {"voarmenian", 0x578},
    {"vparen", 0x24B1}, {"vturned", 0x28C}, {"w", 0x77}, {"wacute", 0x1E83}, {"wcircle", 0x24E6}, {"wcircumflex", 0x175}, {"wdieresis", 0x1E85}, {"weierstrass", 0x2118},
    {"wgrave", 0x1E81}, {"whitebullet", 0x25E6}, {"whitecircle", 0x25CB}, {"whitecircleinverse", 0x25D9}, {"whitediamond", 0x25C7}, {"whitesmallsquare", 0x25AB},
    {"whitesmilingface", 0x263A}, {"whitesquare", 0x25A1}, {"whitestar", 0x2606}, {"whitetelephone", 0x260F}, {"whiteuppointingtriangle", 0x25B3}, {"won", 0x20A9},
    {"wparen", 0x24B2}, {"wsuperior", 0x2B7}, {"wturned", 0x28D}, {"wynn", 0x1BF}, {"x", 0x78}, {"xabovecmb", 0x33D}, {"xcircle", 0x24E7}, {"xeharmenian", 0x56D},
    {"xi", 0x3BE}, {"xparen", 0x24B3}, {"xsuperior", 0x2E3}, {"y", 0x79}, {"yacute", 0xFD}, {"yatcyrillic", 0x463}, {"ycircle", 0x24E8}, {"ycircumflex", 0x177},
    {"ydieresis", 0xFF}, {"yen", 0xA5}, {"yericyrillic", 0x44B}, {"yerudieresiscyrillic", 0x4F9}, {"ygrave", 0x1EF3}, {"yhook", 0x1B4}, {"yiarmenian", 0x575},
    {"yicyrillic", 0x457}, {"yinyang", 0x262F}, {"yiwnarmenian", 0x582}, {"yotgreek", 0x3F3}, {"yparen", 0x24B4}, {"ypogegrammeni", 0x37A},
    {"ypogegrammenigreekcmb", 0x345}, {"yr", 0x1A6}, {"ysuperior", 0x2B8}, {"yturned", 0x28E}, {"yusbigcyrillic", 0x46B}, {"yusbigiotifiedcyrillic", 0x46D},
    {"yuslittlecyrillic", 0x467}, {"z", 0x7A}, {"zaarmenian", 0x566}, {"zacute", 0x17A}, {"zcaron", 0x17E}, {"zcircle", 0x24E9}, {"zcurl", 0x291}, {"zdot", 0x17C},
    {"zdotaccent", 0x17C}, {"zecyrillic", 0x437}, {"zedescendercyrillic", 0x499}, {"zedieresiscyrillic", 0x4DF}, {"zero", 0x30}, {"zeroinferior", 0x2080},
    {"zerosuperior", 0x2070}, {"zerowidthnonjoiner", 0x200C}, {"zerowidthspace", 0x200B}, {"zeta", 0x3B6}, {"zhearmenian", 0x56A}, {"zhebrevecyrillic", 0x4C2},
    {"zhecyrillic", 0x436}, {"zhedescendercyrillic", 0x497}, {"zhedieresiscyrillic", 0x4DD}, {"zparen", 0x24B5}, {"zretroflexhook", 0x290}, {"zstroke", 0x1B6},
};
/* The 256 names of an encoding, one after the other. */
static const char ENC_STANDARD[] =
    ".notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef "
    ".notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef space exclam quotedbl numbersign "
    "dollar percent ampersand quoteright parenleft parenright asterisk plus comma hyphen period slash zero one two three four five six seven eight nine "
    "colon semicolon less equal greater question at A B C D E F G H I J K L M N O P Q R S T U V W X Y Z bracketleft backslash bracketright asciicircum "
    "underscore quoteleft a b c d e f g h i j k l m n o p q r s t u v w x y z braceleft bar braceright asciitilde .notdef .notdef .notdef .notdef .notdef "
    ".notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef "
    ".notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef exclamdown cent sterling fraction yen florin section currency "
    "quotesingle quotedblleft guillemotleft guilsinglleft guilsinglright fi fl .notdef endash dagger daggerdbl periodcentered .notdef paragraph bullet "
    "quotesinglbase quotedblbase quotedblright guillemotright ellipsis perthousand .notdef questiondown .notdef grave acute circumflex tilde macron breve "
    "dotaccent dieresis .notdef ring cedilla .notdef hungarumlaut ogonek caron emdash .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef "
    ".notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef AE .notdef ordfeminine .notdef .notdef .notdef .notdef Lslash Oslash OE ordmasculine "
    ".notdef .notdef .notdef .notdef .notdef ae .notdef .notdef .notdef dotlessi .notdef .notdef lslash oslash oe germandbls .notdef .notdef .notdef "
    ".notdef ";
static const char ENC_MAC[] =
    "NUL Eth eth Lslash lslash Scaron scaron Yacute yacute HT LF Thorn thorn CR Zcaron zcaron DLE DC1 DC2 DC3 DC4 onehalf onequarter onesuperior "
    "threequarters threesuperior twosuperior brokenbar minus multiply RS US space exclam quotedbl numbersign dollar percent ampersand quotesingle parenleft "
    "parenright asterisk plus comma hyphen period slash zero one two three four five six seven eight nine colon semicolon less equal greater question at A "
    "B C D E F G H I J K L M N O P Q R S T U V W X Y Z bracketleft backslash bracketright asciicircum underscore grave a b c d e f g h i j k l m n o p q r "
    "s t u v w x y z braceleft bar braceright asciitilde DEL Adieresis Aring Ccedilla Eacute Ntilde Odieresis Udieresis aacute agrave acircumflex adieresis "
    "atilde aring ccedilla eacute egrave ecircumflex edieresis iacute igrave icircumflex idieresis ntilde oacute ograve ocircumflex odieresis otilde uacute "
    "ugrave ucircumflex udieresis dagger degree cent sterling section bullet paragraph germandbls registered copyright trademark acute dieresis notequal AE "
    "Oslash infinity plusminus lessequal greaterequal yen mu partialdiff summation product pi integral ordfeminine ordmasculine Omega ae oslash "
    "questiondown exclamdown logicalnot radical florin approxequal Delta guillemotleft guillemotright ellipsis space Agrave Atilde Otilde OE oe endash "
    "emdash quotedblleft quotedblright quoteleft quoteright divide lozenge ydieresis Ydieresis fraction currency guilsinglleft guilsinglright fi fl "
    "daggerdbl periodcentered quotesinglbase quotedblbase perthousand Acircumflex Ecircumflex Aacute Edieresis Egrave Iacute Icircumflex Idieresis Igrave "
    "Oacute Ocircumflex apple Ograve Uacute Ucircumflex Ugrave dotlessi circumflex tilde macron breve dotaccent ring cedilla hungarumlaut ogonek caron ";
static const char ENC_WIN[] =
    ".notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef "
    ".notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef space exclam quotedbl numbersign "
    "dollar percent ampersand quotesingle parenleft parenright asterisk plus comma hyphen period slash zero one two three four five six seven eight nine "
    "colon semicolon less equal greater question at A B C D E F G H I J K L M N O P Q R S T U V W X Y Z bracketleft backslash bracketright asciicircum "
    "underscore grave a b c d e f g h i j k l m n o p q r s t u v w x y z braceleft bar braceright asciitilde bullet Euro bullet quotesinglbase florin "
    "quotedblbase ellipsis dagger daggerdbl circumflex perthousand Scaron guilsinglleft OE bullet Zcaron bullet bullet quoteleft quoteright quotedblleft "
    "quotedblright bullet endash emdash tilde trademark scaron guilsinglright oe bullet zcaron Ydieresis space exclamdown cent sterling currency yen "
    "brokenbar section dieresis copyright ordfeminine guillemotleft logicalnot hyphen registered macron degree plusminus .notdef .notdef acute mu paragraph "
    "periodcentered cedilla .notdef ordmasculine guillemotright onequarter onehalf threequarters questiondown Agrave Aacute Acircumflex Atilde Adieresis "
    "Aring AE Ccedilla Egrave Eacute Ecircumflex Edieresis Igrave Iacute Icircumflex Idieresis Eth Ntilde Ograve Oacute Ocircumflex Otilde Odieresis "
    "multiply Oslash Ugrave Uacute Ucircumflex Udieresis Yacute Thorn germandbls agrave aacute acircumflex atilde adieresis aring ae ccedilla egrave eacute "
    "ecircumflex edieresis igrave iacute icircumflex idieresis eth ntilde ograve oacute ocircumflex otilde odieresis divide oslash ugrave uacute "
    "ucircumflex udieresis yacute thorn ydieresis ";
static const char ENC_SYMBOL[] =
    ".notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef "
    ".notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef space exclam universal numbersign "
    "existential percent ampersand suchthat parenleft parenright asteriskmath plus comma minus period slash zero one two three four five six seven eight "
    "nine colon semicolon less equal greater question congruent Alpha Beta Chi Delta Epsilon Phi Gamma Eta Iota theta1 Kappa Lambda Mu Nu Omicron Pi Theta "
    "Rho Sigma Tau Upsilon sigma1 Omega Xi Psi Zeta bracketleft therefore bracketright perpendicular underscore radicalex alpha beta chi delta epsilon phi "
    "gamma eta iota phi1 kappa lambda mu nu omicron pi theta rho sigma tau upsilon omega1 omega xi psi zeta braceleft bar braceright similar .notdef "
    ".notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef "
    ".notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef .notdef Euro Upsilon1 minute lessequal "
    "fraction infinity florin club diamond heart spade arrowboth arrowleft arrowup arrowright arrowdown degree plusminus second greaterequal multiply "
    "proportional partialdiff bullet divide notequal equivalence approxequal ellipsis arrowvertex arrowhorizex carriagereturn aleph Ifraktur Rfraktur "
    "weierstrass circlemultiply circleplus emptyset intersection union propersuperset reflexsuperset notsubset propersubset reflexsubset element notelement "
    "angle gradient registerserif copyrightserif trademarkserif product radical dotmath logicalnot logicaland logicalor arrowdblboth arrowdblleft "
    "arrowdblup arrowdblright arrowdbldown lozenge angleleft registersans copyrightsans trademarksans summation parenlefttp parenleftex parenleftbt "
    "bracketlefttp bracketleftex bracketleftbt bracelefttp braceleftmid braceleftbt braceex .notdef angleright integral integraltp integralex integralbt "
    "parenrighttp parenrightex parenrightbt bracketrighttp bracketrightex bracketrightbt bracerighttp bracerightmid bracerightbt .notdef ";
/* What the font ZapfDingbats has at each place. */
static const unsigned short DINGBATS[256] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x20, 0x2701, 0x2702, 0x2703, 0x2704, 0x260e, 0x2706, 0x2707, 0x2708, 0x2709, 0x261b, 0x261e, 0x270c, 0x270d, 0x270e, 0x270f, 0x2710, 0x2711, 0x2712, 0x2713, 0x2714, 0x2715, 0x2716, 0x2717, 0x2718, 0x2719, 0x271a, 0x271b, 0x271c, 0x271d, 0x271e, 0x271f, 0x2720, 0x2721, 0x2722, 0x2723, 0x2724, 0x2725, 0x2726, 0x2727, 0x2605, 0x2729, 0x272a, 0x272b, 0x272c, 0x272d, 0x272e, 0x272f, 0x2730, 0x2731, 0x2732, 0x2733, 0x2734, 0x2735, 0x2736, 0x2737, 0x2738, 0x2739, 0x273a, 0x273b, 0x273c, 0x273d, 0x273e, 0x273f, 0x2740, 0x2741, 0x2742, 0x2743, 0x2744, 0x2745, 0x2746, 0x2747, 0x2748, 0x2749, 0x274a, 0x274b, 0x25cf, 0x274d, 0x25a0, 0x274f, 0x2750, 0x2751, 0x2752, 0x25b2, 0x25bc, 0x25c6, 0x2756, 0x25d7, 0x2758, 0x2759, 0x275a, 0x275b, 0x275c, 0x275d, 0x275e, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x2761, 0x2762, 0x2763, 0x2764, 0x2765, 0x2766, 0x2767, 0x2663, 0x2666, 0x2665, 0x2660, 0x2460, 0x2461, 0x2462, 0x2463, 0x2464, 0x2465, 0x2466, 0x2467, 0x2468, 0x2469, 0x2776, 0x2777, 0x2778, 0x2779, 0x277a, 0x277b, 0x277c, 0x277d, 0x277e, 0x277f, 0x2780, 0x2781, 0x2782, 0x2783, 0x2784, 0x2785, 0x2786, 0x2787, 0x2788, 0x2789, 0x278a, 0x278b, 0x278c, 0x278d, 0x278e, 0x278f, 0x2790, 0x2791, 0x2792, 0x2793, 0x2794, 0x2192, 0x2194, 0x2195, 0x2798, 0x2799, 0x279a, 0x279b, 0x279c, 0x279d, 0x279e, 0x279f, 0x27a0, 0x27a1, 0x27a2, 0x27a3, 0x27a4, 0x27a5, 0x27a6, 0x27a7, 0x27a8, 0x27a9, 0x27aa, 0x27ab, 0x27ac, 0x27ad, 0x27ae, 0x27af, 0, 0x27b1, 0x27b2, 0x27b3, 0x27b4, 0x27b5, 0x27b6, 0x27b7, 0x27b8, 0x27b9, 0x27ba, 0x27bb, 0x27bc, 0x27bd, 0x27be, 0};
/* The names every CFF font knows by number. */
#define CFF_STRINGS 391
static const char CFF_NAMES[] =
    ".notdef space exclam quotedbl numbersign dollar percent ampersand quoteright parenleft parenright asterisk plus comma hyphen period slash zero one two "
    "three four five six seven eight nine colon semicolon less equal greater question at A B C D E F G H I J K L M N O P Q R S T U V W X Y Z bracketleft "
    "backslash bracketright asciicircum underscore quoteleft a b c d e f g h i j k l m n o p q r s t u v w x y z braceleft bar braceright asciitilde "
    "exclamdown cent sterling fraction yen florin section currency quotesingle quotedblleft guillemotleft guilsinglleft guilsinglright fi fl endash dagger "
    "daggerdbl periodcentered paragraph bullet quotesinglbase quotedblbase quotedblright guillemotright ellipsis perthousand questiondown grave acute "
    "circumflex tilde macron breve dotaccent dieresis ring cedilla hungarumlaut ogonek caron emdash AE ordfeminine Lslash Oslash OE ordmasculine ae "
    "dotlessi lslash oslash oe germandbls onesuperior logicalnot mu trademark Eth onehalf plusminus Thorn onequarter divide brokenbar degree thorn "
    "threequarters twosuperior registered minus eth multiply threesuperior copyright Aacute Acircumflex Adieresis Agrave Aring Atilde Ccedilla Eacute "
    "Ecircumflex Edieresis Egrave Iacute Icircumflex Idieresis Igrave Ntilde Oacute Ocircumflex Odieresis Ograve Otilde Scaron Uacute Ucircumflex Udieresis "
    "Ugrave Yacute Ydieresis Zcaron aacute acircumflex adieresis agrave aring atilde ccedilla eacute ecircumflex edieresis egrave iacute icircumflex "
    "idieresis igrave ntilde oacute ocircumflex odieresis ograve otilde scaron uacute ucircumflex udieresis ugrave yacute ydieresis zcaron exclamsmall "
    "Hungarumlautsmall dollaroldstyle dollarsuperior ampersandsmall Acutesmall parenleftsuperior parenrightsuperior twodotenleader onedotenleader "
    "zerooldstyle oneoldstyle twooldstyle threeoldstyle fouroldstyle fiveoldstyle sixoldstyle sevenoldstyle eightoldstyle nineoldstyle commasuperior "
    "threequartersemdash periodsuperior questionsmall asuperior bsuperior centsuperior dsuperior esuperior isuperior lsuperior msuperior nsuperior "
    "osuperior rsuperior ssuperior tsuperior ff ffi ffl parenleftinferior parenrightinferior Circumflexsmall hyphensuperior Gravesmall Asmall Bsmall Csmall "
    "Dsmall Esmall Fsmall Gsmall Hsmall Ismall Jsmall Ksmall Lsmall Msmall Nsmall Osmall Psmall Qsmall Rsmall Ssmall Tsmall Usmall Vsmall Wsmall Xsmall "
    "Ysmall Zsmall colonmonetary onefitted rupiah Tildesmall exclamdownsmall centoldstyle Lslashsmall Scaronsmall Zcaronsmall Dieresissmall Brevesmall "
    "Caronsmall Dotaccentsmall Macronsmall figuredash hypheninferior Ogoneksmall Ringsmall Cedillasmall questiondownsmall oneeighth threeeighths "
    "fiveeighths seveneighths onethird twothirds zerosuperior foursuperior fivesuperior sixsuperior sevensuperior eightsuperior ninesuperior zeroinferior "
    "oneinferior twoinferior threeinferior fourinferior fiveinferior sixinferior seveninferior eightinferior nineinferior centinferior dollarinferior "
    "periodinferior commainferior Agravesmall Aacutesmall Acircumflexsmall Atildesmall Adieresissmall Aringsmall AEsmall Ccedillasmall Egravesmall "
    "Eacutesmall Ecircumflexsmall Edieresissmall Igravesmall Iacutesmall Icircumflexsmall Idieresissmall Ethsmall Ntildesmall Ogravesmall Oacutesmall "
    "Ocircumflexsmall Otildesmall Odieresissmall OEsmall Oslashsmall Ugravesmall Uacutesmall Ucircumflexsmall Udieresissmall Yacutesmall Thornsmall "
    "Ydieresissmall 001.000 001.001 001.002 001.003 Black Bold Book Light Medium Regular Roman Semibold ";
