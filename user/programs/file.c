/* file - what kind of file it is, told by what is in it and not by its name. */
#include "tools.h"

static unsigned at2(const unsigned char *p) { return p[0] | (unsigned)p[1] << 8; }
static unsigned at4(const unsigned char *p) { return at2(p) | at2(p + 2) << 16; }
static unsigned big4(const unsigned char *p) { return (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3]; }

static void tell(const unsigned char *d, size_t n, i64 size) {
#define BEGINS(text) (n >= sizeof(text) - 1 && !memcmp(d, text, sizeof(text) - 1))
    if (!size) printf("empty");
    else if (BEGINS("MZ") && n > 0x40 && at4(d + 0x3c) + 0x5e < n && !memcmp(d + at4(d + 0x3c), "PE\0\0", 4)) {
        const unsigned char *pe = d + at4(d + 0x3c);
        unsigned system = at2(pe + 0x5c);
        printf("program (PE, %s%s)", at2(pe + 4) == 0x8664 ? "x86-64" : at2(pe + 4) == 0x14c ? "x86" : "another processor",
               system == 10 ? ", for UEFI" : "");
    } else if (BEGINS("\177ELF")) printf("program (ELF, for Linux and others; RDX cannot run it)");
    else if (BEGINS("\211PNG\r\n\32\n") && n > 24) printf("PNG picture, %u x %u", big4(d + 16), big4(d + 20));
    else if (BEGINS("\377\330\377")) printf("JPEG picture");
    else if (BEGINS("GIF8") && n > 10) printf("GIF picture, %u x %u", at2(d + 6), at2(d + 8));
    else if (BEGINS("BM") && n > 26 && at4(d + 2) <= (u64)size) printf("BMP picture, %u x %d", at4(d + 18), (int)at4(d + 22));
    else if (BEGINS("RIFF") && n > 12 && !memcmp(d + 8, "WEBP", 4)) printf("WebP picture");
    else if (BEGINS("RIFF") && n > 36 && !memcmp(d + 8, "WAVE", 4)) printf("WAV sound, %u Hz, %u channel(s), %u bits", at4(d + 24), at2(d + 22), at2(d + 34));
    else if (BEGINS("ID3") || BEGINS("\377\373")) printf("MP3 sound");
    else if (BEGINS("OggS")) printf("Ogg sound or video");
    else if (BEGINS("fLaC")) printf("FLAC sound");
    else if (n > 12 && !memcmp(d + 4, "ftyp", 4)) printf("MP4 video or sound (%.4s)", (const char *)d + 8);
    else if (BEGINS("\32E\337\243")) printf("Matroska or WebM video");
    else if (BEGINS("\37\213")) printf("gzip compressed data");
    else if (BEGINS("PK\3\4") || BEGINS("PK\5\6")) printf("zip archive");
    else if (BEGINS("7z\274\257\47\34")) printf("7-Zip archive");
    else if (BEGINS("\3757zXZ")) printf("xz compressed data");
    else if (BEGINS("BZh")) printf("bzip2 compressed data");
    else if (n > 262 && !memcmp(d + 257, "ustar", 5)) printf("tar archive");
    else if (BEGINS("%PDF-")) printf("PDF document, version %.3s", (const char *)d + 5);
    else if (BEGINS("IWAD") || BEGINS("PWAD")) printf("Doom game data (%.4s), %u parts", (const char *)d, at4(d + 4));
    else if (BEGINS("\0\1\0\0\0") || BEGINS("true")) printf("TrueType font");
    else if (BEGINS("OTTO")) printf("OpenType font");
    else if (BEGINS("wOF2") || BEGINS("wOFF")) printf("web font");
    else if (BEGINS("SQLite format 3")) printf("SQLite database");
    else {
        int plain = 1, utf8 = 1, high = 0, crlf = 0, lines = 0;
        for (size_t i = 0; i < n; i++) {
            unsigned char c = d[i];
            if (c < 32 && !strchr("\t\n\r\f\33\b", c)) plain = 0;
            if (!c) plain = 0;
            if (c == '\n') lines++, crlf += i && d[i - 1] == '\r';
            if (c < 128) continue;
            high = 1;
            int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC2 ? 1 : 0;
            if (!more) utf8 = 0;
            for (; more && i + 1 < n; more--)
                if ((d[++i] & 0xC0) != 0x80) utf8 = 0;
        }
        if (!plain) {
            printf("data");
            return;
        }
        if (BEGINS("#!")) printf("script, ");
        else if (BEGINS("<!DOCTYPE") || BEGINS("<!doctype") || BEGINS("<html")) printf("HTML page, ");
        else if (BEGINS("<?xml")) printf("XML, ");
        else if (BEGINS("<svg")) printf("SVG picture, ");
        printf("%s text%s%s", !high ? "ASCII" : utf8 ? "UTF-8" : "Latin-1", crlf && crlf == lines ? ", with CRLF line ends" : crlf ? ", with mixed line ends" : "",
               lines ? "" : ", no line ends");
    }
}

int main(int argc, char **argv) {
    static unsigned char data[65536];
    if (argc < 2) {
        eprintf("usage: file FILES\n");
        return 1;
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        i64 size = 0;
        int kind = file_stat(argv[i], &size, NULL);
        if (kind < 0) {
            eprintf("file: %s: no such file\n", argv[i]);
            status = 1;
            continue;
        }
        printf("%s: ", argv[i]);
        if (kind) printf("directory");
        else {
            int fd = open(argv[i], OPEN_READ);
            size_t n = 0;
            i64 got;
            while (n < sizeof(data) && (got = read(fd, data + n, sizeof(data) - n)) > 0) n += (size_t)got;
            close(fd);
            tell(data, n, size);
        }
        putchar('\n');
    }
    return status;
}
