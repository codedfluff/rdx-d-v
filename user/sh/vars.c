/* Variables, arguments ($1...) and functions. (Included from sh.c.) */

typedef struct Var {
    struct Var *next;
    char *name, *value;    /* value NULL: known (exported, readonly) but not set */
    int exported, readonly;
} Var;

#define BUCKETS 128
static Var *vars[BUCKETS];

typedef struct Function {
    struct Function *next;
    char *name, *text;     /* text: how it was written, for other shells */
    Arena arena;
    Node *body;
} Function;
static Function *functions;

static char **params;      /* $1 is params[0] */
static int param_count;
static const char *shell_name = "sh";
static int last_status, shell_pid, last_background;

static struct {
    char errexit, noglob, noexec, nounset, verbose, xtrace, pipefail, noclobber;
} option;
static const struct {
    char letter;
    const char *name;
    char *on;
} OPTIONS[] = {
    {'e', "errexit", &option.errexit}, {'f', "noglob", &option.noglob}, {'n', "noexec", &option.noexec}, {'u', "nounset", &option.nounset},
    {'v', "verbose", &option.verbose}, {'x', "xtrace", &option.xtrace}, {0, "pipefail", &option.pipefail}, {'C', "noclobber", &option.noclobber}, {0, NULL, NULL},
};

static void complain(const char *fmt, ...);

static unsigned bucket(const char *name) {
    unsigned h = 5381;
    while (*name) h = h * 33 + (unsigned char)*name++;
    return h % BUCKETS;
}

static Var *find_var(const char *name) {
    for (Var *v = vars[bucket(name)]; v; v = v->next)
        if (!strcmp(v->name, name)) return v;
    return NULL;
}

static Var *make_var(const char *name) {
    Var *v = find_var(name);
    if (v) return v;
    v = calloc(1, sizeof(Var));
    if (!v) out_of_memory();
    v->name = keep_text(name);
    v->next = vars[bucket(name)];
    return vars[bucket(name)] = v;
}

static const char *get_var(const char *name) {
    Var *v = find_var(name);
    return v ? v->value : NULL;
}

/* 0, or -1 if it may not be changed. */
static int set_var(const char *name, const char *value) {
    Var *v = make_var(name);
    if (v->readonly) {
        complain("%s: cannot be changed (readonly)", name);
        return -1;
    }
    char *copy = value ? keep_text(value) : NULL;
    free(v->value);
    v->value = copy;
    if (v->exported) {
        if (copy) setenv(name, copy);
        else unsetenv(name);
    }
    return 0;
}

static void export_var(const char *name) {
    Var *v = make_var(name);
    v->exported = 1;
    if (v->value) setenv(name, v->value);
}

static int unset_var(const char *name) {
    Var **at = &vars[bucket(name)];
    while (*at && strcmp((*at)->name, name)) at = &(*at)->next;
    Var *v = *at;
    if (!v) return 0;
    if (v->readonly) {
        complain("%s: cannot be removed (readonly)", name);
        return -1;
    }
    if (v->exported) unsetenv(name);
    *at = v->next;
    free(v->name);
    free(v->value);
    free(v);
    return 0;
}

static void vars_from_environment(void) {
    char *entry = malloc(65536);
    if (!entry) out_of_memory();
    for (int i = 0; env_entry(i, entry, 65536) >= 0; i++) {
        char *equals = strchr(entry, '=');
        if (!equals) continue;
        *equals = 0;
        Var *v = make_var(entry);
        free(v->value);
        v->value = keep_text(equals + 1);
        v->exported = 1;
    }
    free(entry);
}

/* Every variable, in order of name; malloc'd. */
static Var **sorted_vars(int *count) {
    int n = 0;
    for (int b = 0; b < BUCKETS; b++)
        for (Var *v = vars[b]; v; v = v->next) n++;
    Var **all = malloc((size_t)(n + 1) * sizeof(Var *));
    if (!all) out_of_memory();
    n = 0;
    for (int b = 0; b < BUCKETS; b++)
        for (Var *v = vars[b]; v; v = v->next) {
            int k = n++;
            for (; k > 0 && strcmp(all[k - 1]->name, v->name) > 0; k--) all[k] = all[k - 1];
            all[k] = v;
        }
    *count = n;
    return all;
}

static Function *find_function(const char *name) {
    for (Function *f = functions; f; f = f->next)
        if (!strcmp(f->name, name)) return f;
    return NULL;
}

static void remove_function(const char *name) {
    for (Function **at = &functions; *at; at = &(*at)->next) {
        if (strcmp((*at)->name, name)) continue;
        *at = (*at)->next; /* (its memory stays: it may be the one that is running) */
        return;
    }
}

static void define_function(const Node *n) {
    Text text = {0};
    unparse(&text, n);
    text_char(&text, '\n');
    Function *f = calloc(1, sizeof(Function));
    if (!f) out_of_memory();
    f->name = keep_text(n->name);
    f->text = text.s;
    Parser p = {.arena = &f->arena, .s = f->text, .line = 1, .inside = 1}; /* (inside: aliases were put in already) */
    Node *list = parse_list(&p, NULL);
    if (p.problem || !list) {
        complain("%s: %s", n->name, p.problem ? p.problem : "cannot be kept");
        return;
    }
    f->body = list->a->a;
    remove_function(f->name);
    f->next = functions;
    functions = f;
}

static void set_params(char **words, int count) {
    char **all = malloc((size_t)(count + 1) * sizeof(char *));
    if (!all) out_of_memory();
    for (int i = 0; i < count; i++) all[i] = keep_text(words[i]);
    all[count] = NULL;
    for (int i = 0; i < param_count; i++) free(params[i]);
    free(params);
    params = all;
    param_count = count;
}

/* What another shell must be told to go on like this one: its variables,
   functions, arguments and options. */
static void state_text(Text *t) {
    int count;
    Var **all = sorted_vars(&count);
    for (int i = 0; i < count; i++) {
        if (all[i]->exported && !all[i]->readonly) continue; /* (it gets those anyway) */
        if (all[i]->readonly) text_put(t, "readonly ");
        text_put(t, all[i]->name);
        if (all[i]->value) {
            text_char(t, '=');
            text_quoted(t, all[i]->value);
        } else if (!all[i]->readonly) {
            text_put(t, "=; unset ");
            text_put(t, all[i]->name);
        }
        text_char(t, '\n');
    }
    free(all);
    for (Function *f = functions; f; f = f->next) text_put(t, f->text);
    text_put(t, "set --");
    for (int i = 0; i < param_count; i++) {
        text_char(t, ' ');
        text_quoted(t, params[i]);
    }
    text_char(t, '\n');
    for (int i = 0; OPTIONS[i].name; i++) {
        if (!*OPTIONS[i].on) continue;
        text_put(t, "set -o ");
        text_put(t, OPTIONS[i].name);
        text_char(t, '\n');
    }
    text_put(t, "__state ");
    text_number(t, shell_pid);
    text_char(t, ' ');
    text_number(t, last_background);
    text_char(t, ' ');
    text_number(t, last_status);
    text_char(t, '\n');
}
