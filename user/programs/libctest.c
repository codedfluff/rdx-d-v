/* libctest - does the C library do what the C standard says? (libc.c and the
   printf in rdx.c, through the headers other people's programs use.) */
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int right, wrong;

static void is(int ok, const char *what) {
    if (ok) right++;
    else {
        wrong++;
        printf("WRONG: %s\n", what);
    }
}

static void prints(const char *want, const char *format, ...) {
    char got[256];
    va_list ap;
    va_start(ap, format);
    int n = vsnprintf(got, sizeof(got), format, ap);
    va_end(ap);
    if (!strcmp(got, want) && n == (int)strlen(want)) right++;
    else {
        wrong++;
        printf("WRONG: %s gives [%s], not [%s]\n", format, got, want);
    }
}

static int near(double a, double b) { return a == b || fabs(a - b) <= 1e-14 * fabs(b); }

static int by_value(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

static void bye(void) { printf("atexit: last\n"); }

int main(void) {
    atexit(bye);
    prints("  42|42  |00042|+42| 42", "%4d|%-4d|%05d|%+d|% d", 42, 42, 42, 42, 42);
    prints("-0042|042|  042|", "%05d|%.3d|%5.3d|%.0d", -42, 42, 42, 0);
    prints("ff|FF|0xff|377|0377|0", "%x|%X|%#x|%o|%#o|%#x", 255, 255, 255, 255, 255, 0);
    prints("4294967295|18446744073709551615|-9223372036854775808", "%u|%llu|%lld", -1, ~0ull, (long long)(1ull << 63));
    prints("abc|ab|  abc|abc  |    ab|x|%", "%s|%.2s|%5s|%-5s|%*.*s|%c|%%", "abc", "abc", "abc", "abc", 6, 2, "abc", 'x');
    prints("3.141593|3.14|3|  2.50|-002.5|2|4", "%f|%.2f|%.0f|%6.2f|%06.1f|%.0f|%.0f", M_PI, M_PI, M_PI, 2.5, -2.5, 2.5, 3.5);
    prints("1.500000e+10|1e-05|0.0001|100000|1e+06|1.5|inf|nan", "%e|%g|%g|%g|%g|%g|%f|%f", 1.5e10, 1e-5, 1e-4, 1e5, 1e6, 1.5, INFINITY, NAN);
    prints("-1|255|65535", "%hhd|%hhu|%hu", 255, 255, 65535);
    prints("0x1234", "%p", (void *)0x1234);

    int a = 0, b = 0, c = 0, n = 0;
    char word[32] = "", rest[32] = "";
    double d = 0;
    float f = 0;
    is(sscanf("12 -7 0x1F", "%d %d %i", &a, &b, &c) == 3 && a == 12 && b == -7 && c == 31, "sscanf %d %i");
    is(sscanf(" 0x2a", " 0x%x", &a) == 1 && a == 42, "sscanf 0x%x");
    is(sscanf("077 9", "%o %u%n", &a, &b, &n) == 2 && a == 63 && b == 9 && n == 5, "sscanf %o %n");
    is(sscanf("mouse_speed    \"a b\"\n", "%31s %31[^\n]\n", word, rest) == 2 && !strcmp(word, "mouse_speed") && !strcmp(rest, "\"a b\""), "sscanf %s %[^");
    is(sscanf("2.5e2,x", "%lf,%c", &d, word) == 2 && d == 250 && word[0] == 'x', "sscanf %lf");
    is(sscanf("-.5", "%f", &f) == 1 && f == -0.5f, "sscanf %f");
    is(sscanf("E1M8", "E%1dM%1d", &a, &b) == 2 && a == 1 && b == 8, "sscanf with a width");
    is(sscanf("", "%d", &a) == EOF && sscanf("x", "%d", &a) == 0, "sscanf of nothing");

    char *end;
    is(strtol("  -123abc", &end, 10) == -123 && !strcmp(end, "abc"), "strtol");
    is(strtol("0x10", NULL, 0) == 16 && strtol("010", NULL, 0) == 8 && strtol("zz", NULL, 36) == 1295, "strtol's bases");
    errno = 0;
    is(strtol("99999999999", NULL, 10) == 0x7FFFFFFF && errno == ERANGE, "strtol out of range");
    is(strtoull("18446744073709551615", NULL, 10) == ~0ull, "strtoull");
    is(atof("1e3") == 1000 && atof("0.125") == 0.125 && atof("-3.5e-1") == -0.35, "atof");
    is(strtod("1.7976931348623157e308", NULL) > 1.79e308 && near(strtod("123456.789", &end), 123456.789) && !*end, "strtod");

    is(near(sin(1), 0.8414709848078965) && near(cos(1), 0.5403023058681398) && near(tan(1), 1.5574077246549023), "sin cos tan");
    is(near(atan(1) * 4, M_PI) && near(atan2(1, -1), 3 * M_PI / 4) && near(asin(1), M_PI_2) && near(acos(0.5), M_PI / 3), "atan asin acos");
    is(near(exp(1), M_E) && near(log(10), 2.302585092994046) && log2(1024) == 10 && log10(1000) == 3 && exp(-1000) == 0, "exp log");
    is(pow(2, 10) == 1024 && pow(-2, 3) == -8 && pow(3, 0) == 1 && near(pow(2, 0.5), sqrt(2)) && pow(10, -2) == 0.01, "pow");
    is(floor(-1.5) == -2 && ceil(-1.5) == -1 && floor(2) == 2 && round(2.5) == 3 && fmod(7.5, 2) == 1.5 && fmod(-7, 3) == -1, "floor ceil round fmod");

    static int many[5000];
    srand(5);
    for (int i = 0; i < 5000; i++) many[i] = rand() % 3000;
    qsort(many, 5000, sizeof(int), by_value);
    int ok = 1;
    for (int i = 1; i < 5000; i++) ok &= many[i - 1] <= many[i];
    is(ok, "qsort");
    int *found = bsearch(&many[1234], many, 5000, sizeof(int), by_value);
    is(found && *found == many[1234], "bsearch");
    a = -5;
    is(!bsearch(&a, many, 5000, sizeof(int), by_value), "bsearch of nothing");

    char line[64] = "one, two,,three";
    is(!strcmp(strtok(line, ", "), "one") && !strcmp(strtok(NULL, ", "), "two") && !strcmp(strtok(NULL, ", "), "three") && !strtok(NULL, ", "), "strtok");
    char *copy = strdup("Copy");
    is(copy && !strcasecmp(copy, "cOPY") && strcspn(copy, "py") == 2 && strspn(copy, "oC") == 2 && *strpbrk(copy, "yp") == 'p', "strdup strcasecmp strspn");
    free(copy);
    is(isspace('\n') && isxdigit('f') && !isalpha('1') && ispunct('!') && toupper('q') == 'Q', "ctype");

    const char *path = "/libctest.tmp", *other = "/libctest.two";
    static char big[10000], back[10000];
    for (int i = 0; i < 10000; i++) big[i] = (char)(i * 7 + i / 256);
    FILE *file = fopen(path, "wb");
    is(file != NULL, "fopen to write");
    if (!file) return 1;
    for (int i = 0; i < 10000; i += 123) fwrite(big + i, 1, (size_t)(i + 123 > 10000 ? 10000 - i : 123), file);
    is(ftell(file) == 10000 && !fclose(file), "fwrite in small pieces");
    file = fopen(path, "rb");
    is(file && fread(back, 1, 10000, file) == 10000 && !memcmp(big, back, 10000), "fread");
    is(fread(back, 1, 1, file) == 0 && feof(file), "the end of a file");
    is(!fseek(file, 5000, SEEK_SET) && !feof(file) && fgetc(file) == (unsigned char)big[5000] && ftell(file) == 5001, "fseek");
    is(ungetc('x', file) == 'x' && ftell(file) == 5000 && fgetc(file) == 'x' && fgetc(file) == (unsigned char)big[5001], "ungetc");
    is(!fseek(file, -10, SEEK_END) && fread(back, 1, 100, file) == 10 && !memcmp(back, big + 9990, 10), "fseek from the end");
    fclose(file);
    file = fopen(path, "r+");
    fseek(file, 100, SEEK_SET);
    fwrite("HELLO", 1, 5, file);
    is(fgetc(file) == (unsigned char)big[105], "writing, then reading on");
    fseek(file, 98, SEEK_SET);
    is(fread(back, 1, 9, file) == 9 && !memcmp(back + 2, "HELLO", 5) && back[0] == big[98] && back[7] == big[105], "changing the middle");
    fclose(file);
    file = fopen(path, "w");
    fprintf(file, "name %d\n%s\n", 7, "the second line");
    fputs("third", file);
    fclose(file);
    file = fopen(path, "a");
    fputc('!', file);
    fclose(file);
    file = fopen(path, "r");
    is(fscanf(file, "%31s %d\n", word, &a) == 2 && !strcmp(word, "name") && a == 7, "fscanf");
    is(fgets(line, sizeof(line), file) && !strcmp(line, "the second line\n") && fgets(line, sizeof(line), file) && !strcmp(line, "third!") && !fgets(line, 9, file), "fgets");
    fclose(file);
    remove(other);
    is(!rename(path, other) && access(path, F_OK) && !access(other, F_OK) && !remove(other) && access(other, F_OK), "rename remove");
    errno = 0;
    is(!fopen("/no/such/file", "r") && errno == ENOENT && !fopen("/", "r") && errno == EISDIR, "fopen of what is not there");
    printf("C library: %d of %d right\n", right, right + wrong);
    return wrong != 0;
}
