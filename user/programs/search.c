/* search - find files by their names and by what is in them
   Usage: search [-n COUNT] [-in FOLDER] WORDS...
     All words have to be there; "several words" in quotes (inside of '...')
     exactly so. It asks the index that is kept in the background. */
#include "../finder.h"
#include "../gui.h"

int main(int argc, char **argv) {
    static find_hit hits[100];
    char words[600] = "", folder[400] = "";
    int most = 20, first = 1;
    for (; first < argc && argv[first][0] == '-' && first + 1 < argc; first += 2) {
        if (!strcmp(argv[first], "-n")) most = atoi(argv[first + 1]);
        else if (!strcmp(argv[first], "-in")) {
            char here[400];
            getcwd(here, sizeof(here));
            if (chdir(argv[first + 1]) != 0) {
                eprintf("search: %s: %s\n", argv[first + 1], last_error());
                return 2;
            }
            getcwd(folder, sizeof(folder));
            chdir(here);
        } else break;
    }
    if (first >= argc || most < 1) {
        eprintf("usage: search [-n COUNT] [-in FOLDER] WORDS...\n");
        return 2;
    }
    for (int i = first; i < argc; i++) {
        size_t n = strlen(words);
        snprintf(words + n, sizeof(words) - n, "%s%s", n ? " " : "", argv[i]);
    }
    if (most > 100) most = 100;
    char setting[8];
    if (gui_setting("index", setting, sizeof(setting)) == 0 && !strcmp(setting, "off")) {
        eprintf("search: searching inside files is off (Control panel, Storage; or: setting index on)\n");
        return 2;
    }
    /* None runs, or it is still reading: wait for it, if that is not long. */
    int left = 0, known = 0, count = -1, started = 0;
    for (u64 until = uptime_ms() + 20000; uptime_ms() < until;) {
        count = find_files(words, folder[0] ? folder : NULL, hits, most, 5000, &known, &left);
        if (count >= 0 && !left) break;
        if (count < 0 && !started) {
            started = 1;
            int nothing = open("/dev/null", OPEN_CHANGE);
            spawn("indexer", nothing, nothing);
            close(nothing);
        }
        sleep_ms(100);
    }
    if (count < 0) {
        eprintf("search: the index does not answer\n");
        return 2;
    }
    for (int i = 0; i < count; i++) {
        printf("%s%s\n", hits[i].path, hits[i].kind == 'd' ? "/" : "");
        if (hits[i].says[0]) printf("    %s\n", hits[i].says);
    }
    if (left) printf("(%d files are still to be read)\n", left);
    return count ? 0 : 1;
}
