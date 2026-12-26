/* clip - the clipboard, from the command line.
   Usage: clip                 print the text that was copied
          clip --html          print it as HTML, if it was copied with its looks
          clip -o FILE.png     save the picture that was copied
          PROGRAM | clip -i    copy what comes in (or: clip -i FILE)
          clip FILE.png        copy a picture (PNG, JPEG, GIF, WebP, BMP, PPM) */
#include "gui.h"
#include "image.h"
#include "png.h"
#include "tools.h"

int main(int argc, char **argv) {
    const char *what = argc > 1 ? argv[1] : "";
    if (!strcmp(what, "-o") && argc == 3) {
        canvas c;
        if (!gui_clipboard_picture(&c)) {
            eprintf("clip: no picture was copied\n");
            return 1;
        }
        if (png_save(argv[2], &c, 0, 0, c.width, c.height) == 0) return 0;
        eprintf("clip: %s: %s\n", argv[2], last_error());
        return 1;
    }
    if (!strcmp(what, "-i")) {
        size_t len;
        char *text = read_all(argc > 2 ? argv[2] : NULL, &len);
        if (!text) {
            eprintf("clip: %s: %s\n", argc > 2 ? argv[2] : "standard input", last_error());
            return 1;
        }
        if (len > GUI_CLIPBOARD_MAX) eprintf("clip: only the first %d KB were copied\n", GUI_CLIPBOARD_MAX / 1024);
        return gui_clipboard_set(text, len > GUI_CLIPBOARD_MAX ? GUI_CLIPBOARD_MAX : (int)len) == 0 ? 0 : 1;
    }
    if (what[0] && what[0] != '-') {
        size_t len;
        char error[100] = "it cannot be read";
        image img;
        unsigned char *data = (unsigned char *)read_all(what, &len);
        if (!data || image_decode(data, len, &img, error) != 0) {
            eprintf("clip: %s: %s\n", what, error);
            return 1;
        }
        canvas c = canvas_new(img.width, img.height);
        if (!c.pixels) return 1;
        fill_rect(&c, 0, 0, c.width, c.height, 0xFFFFFF);
        image_draw(&c, &img, 0, 0, c.width, c.height);
        return gui_clipboard_set_picture(&c, 0, 0, c.width, c.height) == 0 ? 0 : 1;
    }
    if (what[0] && strcmp(what, "--html")) {
        eprintf("usage: clip [--html | -o FILE.png | -i [FILE] | PICTURE]\n");
        return 2;
    }
    char *text = what[0] ? gui_clipboard_html() : malloc(GUI_CLIPBOARD_MAX + 1);
    if (!text) return 1;
    if (!what[0]) {
        gui_clipboard_get(text, GUI_CLIPBOARD_MAX + 1);
        canvas c;
        if (!text[0] && gui_clipboard_picture(&c)) {
            printf("(a picture, %d x %d: clip -o FILE.png saves it)\n", c.width, c.height);
            return 0;
        }
    }
    fd_write(1, text, strlen(text));
    return 0;
}
