/* web/logins.c - logging in: keeping passwords, and filling them in. Part of
   the browser. The passwords themselves are in ~/.vault (vault.c, and the
   program "passwords"); sites that are not to be asked about are lines of
   ~/.browser/logins-never.

   What a form with a password sends is remembered for a moment. When the
   next page is there and does not ask for a password again (then it was
   probably wrong), a question slides down: keep it? A page with a password
   field gets what is kept for its host, or for a part of the host's name
   ("login.example.com" gets what "example.com" has) - by itself only if the
   connection is encrypted and the passwords are unlocked, otherwise with
   Ctrl+Shift+L, which also goes on to the next login if there are several. */

#pragma clang section bss="" data=""

#include "../sheets.h"
#include "../vault.h"

static secret login_new; /* sent a moment ago (no site: nothing) */
static u64 login_at;
static const Node *login_sent_from, *login_page; /* the documents it was sent from, and looked at last */
static char login_url[300];
static int login_turn;

static void login_draw(void) { draw(); }

static int login_field(const Node *n, int *password) { /* a field for a name or a password */
    char type[20] = "text";
    if (n->type != NODE_ELEMENT || !is(n->tag, "input") || has_attr((Node *)n, "disabled")) return 0;
    attr((Node *)n, "type", type, sizeof(type));
    *password = !strcasecmp_word(type, "password");
    return *password || !strcasecmp_word(type, "text") || !strcasecmp_word(type, "email") || !strcasecmp_word(type, "tel");
}
/* The host of this page, as it is kept: without "www.". 0 if it has none. */
static int login_host(char *out, size_t max, int *encrypted) {
    char host[256], path[8];
    if (strncasecmp(current_url, "http", 4) || !url_host_path(current_url, encrypted, host, sizeof(host), path, sizeof(path)) || !host[0]) return 0;
    snprintf(out, max, "%s", !strncasecmp(host, "www.", 4) && strchr(host + 4, '.') ? host + 4 : host);
    return 1;
}
static int login_never(const char *host, int add) {
    char path[200], *text;
    size_t len = 0, n = strlen(host);
    int there = 0;
    snprintf(path, sizeof(path), "%s/logins-never", PLACES_FOLDER);
    text = read_all(path, &len);
    for (char *p = text; p && *p && !there; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : "") there = !strncmp(p, host, n) && p[n] == '\n';
    if (add && !there) {
        char *more = malloc(len + n + 2);
        if (more) {
            if (len) memcpy(more, text, len);
            memcpy(more + len, host, n), more[len + n] = '\n';
            mkdir(PLACES_FOLDER);
            file_put(path, more, len + n + 1);
            free(more);
        }
    }
    free(text);
    return there;
}

/* A form is sent (or a script takes it): is it a login? */
static void login_sent(Node *form) {
    char host[128];
    int encrypted, password;
    if (is_private || dumping || realm_now != shown_realm || !login_host(host, sizeof(host), &encrypted)) return;
    const Node *name = NULL, *word = NULL;
    for (Node *n = form; n; n = next_in_tree(n, form)) {
        if (!login_field(n, &password) || !n->value || !n->value[0]) continue;
        if (!password && !word) name = n;
        /* (old, new, new again: the new one counts) */
        if (password && (!word || strcmp(word->value, n->value))) word = n;
    }
    if (!word || strlen(word->value) >= sizeof(login_new.password)) return;
    memset(&login_new, 0, sizeof(login_new));
    snprintf(login_new.site, sizeof(login_new.site), "%s", host);
    if (name) snprintf(login_new.user, sizeof(login_new.user), "%s", name->value);
    snprintf(login_new.password, sizeof(login_new.password), "%s", word->value);
    login_at = uptime_ms(), login_sent_from = document;
}

/* The passwords, if need be after asking for the master password. */
static int login_open(vault *v, int ask) {
    int r = vault_from_keeper(v);
    if (r == VAULT_OK) return 1;
    if (!ask) return 0;
    static const char *const OPEN[] = {"Unlock", "Cancel"}, *const NEW[] = {"Go on", "Cancel"};
    oneline word, again;
    oneline_set(&word, ""), oneline_set(&again, "");
    const char *say = r == VAULT_NONE ? "Choose a master password\nIt guards all passwords kept here: take four or five words nobody can guess. If it is forgotten, they are lost." : "The master password\nIt unlocks the passwords kept here.";
    int ok = 0;
    while (!ok && gui_sheet_hidden(win, login_draw, say, r == VAULT_NONE ? NEW : OPEN, 2, &word) == 0) {
        if (r != VAULT_NONE) {
            ok = vault_unlock(v, word.text) == VAULT_OK;
            say = "That was not it\nThe master password, please.";
        } else if (password_bits(word.text) < 35) say = "That is too easy to guess\nTake a longer one, such as four or five words.";
        else if (gui_sheet_hidden(win, login_draw, "Once more, to be sure", NEW, 2, &again) != 0) break;
        else if (!strcmp(word.text, again.text)) { ok = vault_make(v, word.text) == VAULT_OK; if (!ok) break; }
        else say = "The two were not the same\nChoose a master password.";
        oneline_set(&word, ""), oneline_set(&again, "");
    }
    wipe_out(&word, sizeof(word)), wipe_out(&again, sizeof(again));
    if (ok) vault_to_keeper(v);
    return ok;
}

static int login_here(const secret *s, const char *host) { /* is it for this host? */
    size_t n = strlen(s->site), h = strlen(host);
    if (!strcmp(s->site, host)) return 1;
    /* (never for all of ".com" or ".co.uk") */
    return h > n + 1 && host[h - n - 1] == '.' && !strcmp(host + h - n, s->site) && strchr(s->site, '.') && strlen(site_of(host)) <= n;
}

static void login_put(Node *n, const char *text) {
    focused_node = n;
    free(n->value);
    n->value = copy_of(text, (int)strlen(text));
    field_look(n);
    js_fire(n, "input", 1, 0);
    js_fire(n, "change", 1, 0);
}
/* Fill in what is kept for this page. asked: by the person. */
static void login_fill(int asked) {
    char host[128];
    int encrypted = 0, password, count = 0, turn;
    if (!document || dumping || !login_host(host, sizeof(host), &encrypted) || (!asked && (!encrypted || is_private))) return;
    Node *name = NULL, *word = NULL, *before = NULL;
    for (Node *n = document; n && !word; n = next_in_tree(n, document)) {
        if (!login_field(n, &password)) continue;
        if (password) word = n, name = before;
        else before = n;
    }
    if (!word && asked && focused_node && login_field(focused_node, &password)) name = focused_node; /* (sites that ask for the name first) */
    if (!word && !name) { if (asked) strcpy(status_text, "This page has no field for a password"), draw(); return; }
    if (!asked && word->value && word->value[0]) return;
    vault v = {0};
    if (!login_open(&v, asked)) return;
    for (int i = 0; i < v.count; i++) count += login_here(&v.list[i], host);
    turn = asked && count ? login_turn++ % count : 0;
    if (!count && asked) snprintf(status_text, sizeof(status_text), "No password is kept for %s", host), draw();
    for (int i = 0; i < v.count; i++) {
        if (!login_here(&v.list[i], host) || turn-- > 0) continue;
        if (name && v.list[i].user[0]) login_put(name, v.list[i].user);
        if (word) login_put(word, v.list[i].password);
        after_js();
        relayout();
        draw();
        break;
    }
    vault_close(&v);
}

/* Now and then: is there something to offer or to fill in? */
static void login_look(void) {
    if (dumping || !document || unfinished || realm_now != shown_realm) return;
    int fresh = document != login_page || strncmp(login_url, current_url, sizeof(login_url) - 1);
    if (login_new.site[0] && !tab_hidden && (document != login_sent_from ? fresh || uptime_ms() - login_at > 300 : uptime_ms() - login_at > 2500)) {
        int password, again = 0, keep = 1;
        for (Node *n = document; n && !again; n = next_in_tree(n, document)) again = login_field(n, &password) && password;
        vault v = {0};
        if (vault_from_keeper(&v) == VAULT_OK)
            for (int i = 0; i < v.count; i++) if (!strcmp(v.list[i].site, login_new.site) && !strcmp(v.list[i].user, login_new.user) && !strcmp(v.list[i].password, login_new.password)) keep = 0;
        if (keep && !again && !login_never(login_new.site, 0)) {
            static const char *const A[] = {"Keep it", "Not now", "Never here"};
            char ask[400];
            snprintf(ask, sizeof(ask), "Keep the password for %s?\nThe next time it can be filled in. It is kept encrypted, for %s.", login_new.user, login_new.site);
            if (!login_new.user[0]) snprintf(ask, sizeof(ask), "Keep the password for %s?\nThe next time it can be filled in. It is kept encrypted.", login_new.site);
            int k = gui_sheet(win, login_draw, ask, A, 3, NULL);
            if (k == 2) login_never(login_new.site, 1);
            if (k == 0 && login_open(&v, 1)) {
                int r = vault_put(&v, &login_new, NULL, NULL);
                snprintf(status_text, sizeof(status_text), r == VAULT_OK ? "The password is kept (see: Passwords in the start menu)" : "Not kept: %s", last_error());
                draw();
            }
        }
        vault_close(&v);
        wipe_out(&login_new, sizeof(login_new));
    }
    if (!fresh) return;
    login_page = document, login_turn = 0;
    snprintf(login_url, sizeof(login_url), "%s", current_url);
    login_fill(0);
}
