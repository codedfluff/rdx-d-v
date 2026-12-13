/* web/layers.c - what is in front of what: positioned, see-through and
   moved elements become layers, painted in the order CSS gives them
   (stacking contexts, z-index). Layers can stay where they are while the
   page scrolls (position: fixed) or stick to its edge (sticky). Also the
   scrolling of elements with more content than room. Part of the browser. */

typedef struct {
    Node *node;
    int up;                    /* the layer around it in the tree (-1: the page) */
    int context;               /* the layer it is painted in: its stacking context */
    int z;
    unsigned char is_context;
    unsigned char pinned;      /* it does not move when the page scrolls */
    unsigned char sticky;
    Node *port;                /* sticky: the scrolling element it stays in view of (NULL: the page) */
    int dy;                    /* how far it is drawn from where it was laid out */
    int first, items;          /* its items in layer_items */
    int kids, kid_count;       /* a context's layers in layer_kids */
    int rank;                  /* when its content is painted */
} Layer;

static Layer *layers;
static int layer_count, layer_cap;
static int *layer_items, layer_items_cap, *layer_kids, layer_kids_cap;
static int *paint_order, paint_order_cap, paint_count; /* item numbers, from back to front */
static int layers_at = -1, paint_rank;                 /* the scroll position `dy` is for */

/* ---------------------------------------------------------------- scrolling elements */

/* Does the box cut off what does not fit in it? (The page itself scrolls
   instead when <html> or <body> should.) */
static int cuts_off(Node *n) {
    return n->type == NODE_ELEMENT && n->style.overflow_hidden && n != html_element && n != body_element;
}

/* Can the user scroll it up and down? */
static int scrolls_y(Node *n) {
    return cuts_off(n) && n->style.overflow[1] == OV_SCROLL && n->scroll_h > n->h - n->style.border[0] - n->style.border[2];
}

/* The content of n is laid out (its items are from..item_count): how big
   it is, then move it by how far n is scrolled. */
static void scroll_content(Node *n, int from, int content_h) {
    Style *s = &n->style;
    int left = n->x + s->border[3], top = n->y + s->border[0];
    int in_w = n->w - s->border[1] - s->border[3], in_h = n->h - s->border[0] - s->border[2];
    int right = left + in_w, bottom = top + content_h + pad(n, 0, n->w) + pad(n, 2, n->w);
    for (Node *c = n->first; c; c = c->next) {
        if (c->type != NODE_ELEMENT || c->style.display == D_NONE || out_of_flow(c)) continue;
        if (c->y + c->h + c->m[2] + pad(n, 2, n->w) > bottom) bottom = c->y + c->h + c->m[2] + pad(n, 2, n->w);
        if (c->x + c->w + c->m[1] + pad(n, 1, n->w) > right) right = c->x + c->w + c->m[1] + pad(n, 1, n->w);
    }
    for (int i = from; i < item_count; i++) {
        Item *it = &items[i];
        int r = it->x + it->w, b = it->y + it->h;
        if (it->clipped && r > it->clip[2]) r = it->clip[2];
        if (it->clipped && b > it->clip[3]) b = it->clip[3];
        if (r > right) right = r;
        if (b > bottom) bottom = b;
    }
    n->scroll_w = right - left;
    n->scroll_h = bottom - top > in_h ? bottom - top : in_h;
    if (n->scroll_left > n->scroll_w - in_w) n->scroll_left = n->scroll_w - in_w;
    if (n->scroll_top > n->scroll_h - in_h) n->scroll_top = n->scroll_h - in_h;
    if (n->scroll_left < 0) n->scroll_left = 0;
    if (n->scroll_top < 0) n->scroll_top = 0;
    int dx = -n->scroll_left, dy = -n->scroll_top;
    if (!dx && !dy) return;
    for (int i = from; i < item_count; i++) {
        items[i].x += dx;
        items[i].y += dy;
        if (items[i].clipped) {
            items[i].clip[0] += dx;
            items[i].clip[2] += dx;
            items[i].clip[1] += dy;
            items[i].clip[3] += dy;
        }
    }
    for (Node *d = next_in_tree(n, n); d; d = next_in_tree(d, n)) {
        d->x += dx;
        d->y += dy;
    }
}

/* The element whose box n is placed in and cut off by (its containing block's). */
static Node *block_around(Node *n) {
    if (n->style.position == P_FIXED) return NULL;
    Node *a = n->parent;
    if (n->style.position == P_ABSOLUTE)
        while (a && a != document && a->style.position == P_STATIC && !a->style.translated) a = a->parent;
    return a && a != document && a->type == NODE_ELEMENT ? a : NULL;
}

/* The part of the page n can be seen in, for the boxes around it that cut
   off their content. 0: nothing cuts it. */
static int cut_around(Node *n, int c[4]) {
    int any = 0;
    for (Node *a = block_around(n); a; a = block_around(a)) {
        if (!cuts_off(a) || a->style.display == D_INLINE) continue;
        int b[4] = {a->x + a->style.border[3], a->y + a->style.border[0], a->x + a->w - a->style.border[1], a->y + a->h - a->style.border[2]};
        if (!any) memcpy(c, b, sizeof(b));
        else {
            if (b[0] > c[0]) c[0] = b[0];
            if (b[1] > c[1]) c[1] = b[1];
            if (b[2] < c[2]) c[2] = b[2];
            if (b[3] < c[3]) c[3] = b[3];
        }
        any = 1;
    }
    return any;
}

/* Cut the items from..to to rectangle c. */
static void cut_items(int from, int to, const int c[4]) {
    for (int i = from; i < to; i++) {
        Item *it = &items[i];
        if (!it->clipped) {
            memcpy(it->clip, c, sizeof(int) * 4);
            it->clipped = 1;
        } else {
            if (c[0] > it->clip[0]) it->clip[0] = c[0];
            if (c[1] > it->clip[1]) it->clip[1] = c[1];
            if (c[2] < it->clip[2]) it->clip[2] = c[2];
            if (c[3] < it->clip[3]) it->clip[3] = c[3];
        }
    }
}

/* ---------------------------------------------------------------- layers */

static int makes_context(Node *n) {
    Style *s = &n->style;
    if (s->position == P_FIXED || s->sticky || s->translated || s->opacity < 255 || s->isolate) return 1;
    if (!s->z_set) return 0;
    if (s->position != P_STATIC) return 1;
    int d = n->parent && n->parent->type == NODE_ELEMENT && n->parent != document ? n->parent->style.display : D_BLOCK;
    return d == D_FLEX || d == D_INLINE_FLEX || d == D_GRID || d == D_INLINE_GRID;
}

static int kid_before(int a, int b) {
    Layer *x = &layers[a], *y = &layers[b];
    if (x->context != y->context) return x->context < y->context;
    if (x->z != y->z) return x->z < y->z;
    return a < b;
}

static int node_layer(const Node *n) { return n && n->layer < layer_count ? n->layer : 0; }

static void paint_layer(int l, int depth) {
    Layer *y = &layers[l];
    int i = y->first, end = y->first + y->items, k = 0;
    if (y->is_context) { /* its own box, then what is behind its content */
        while (i < end && items[layer_items[i]].node == y->node &&
               (items[layer_items[i]].kind == IT_RECT || items[layer_items[i]].kind == IT_BORDER))
            paint_order[paint_count++] = layer_items[i++];
        for (; k < y->kid_count && layers[layer_kids[y->kids + k]].z < 0; k++)
            if (depth < 200) paint_layer(layer_kids[y->kids + k], depth + 1);
    }
    y->rank = ++paint_rank;
    while (i < end) paint_order[paint_count++] = layer_items[i++];
    for (; k < y->kid_count; k++)
        if (depth < 200) paint_layer(layer_kids[y->kids + k], depth + 1);
}

/* The page is laid out: find its layers and the order to paint them in. */
static void layers_build(void) {
    layer_count = 0;
    paint_count = 0;
    layers_at = -1;
    if (!grow((void **)&layers, &layer_cap, 1, sizeof(Layer))) return;
    memset(&layers[0], 0, sizeof(Layer));
    layers[0].up = -1;
    layers[0].is_context = 1;
    layers[0].node = html_element;
    layer_count = 1;
    document->layer = 0;
    for (Node *n = next_in_tree(document, document); n; n = next_in_tree(n, document)) {
        int up = n->parent ? n->parent->layer : 0;
        n->layer = up;
        if (n->type != NODE_ELEMENT || n == html_element || n->style.display == D_NONE) continue;
        int context = makes_context(n);
        if (!context && n->style.position == P_STATIC) continue;
        if (!grow((void **)&layers, &layer_cap, layer_count + 1, sizeof(Layer))) break;
        Layer *l = &layers[layer_count];
        memset(l, 0, sizeof(*l));
        l->node = n;
        l->up = up;
        l->context = layers[up].is_context ? up : layers[up].context;
        l->is_context = (unsigned char)context;
        l->z = context && n->style.z_set ? n->style.z_index : 0;
        l->pinned = n->style.position == P_FIXED || layers[up].pinned;
        l->sticky = n->style.sticky && (n->style.offset[0].unit == 'p' || n->style.offset[2].unit == 'p');
        if (l->sticky)
            for (Node *a = n->parent; a && a != document && !l->port; a = a->parent)
                if (cuts_off(a) && (a->style.overflow[1] == OV_SCROLL || a->style.overflow[1] == OV_HIDDEN)) l->port = a;
        n->layer = layer_count++;
    }
    /* each layer's items, in the order they were made */
    if (!grow((void **)&layer_items, &layer_items_cap, item_count + 1, sizeof(int)) ||
        !grow((void **)&paint_order, &paint_order_cap, item_count + 1, sizeof(int)) ||
        !grow((void **)&layer_kids, &layer_kids_cap, layer_count + 1, sizeof(int)))
        return;
    for (int i = 0; i < item_count; i++) layers[node_layer(items[i].node)].items++;
    for (int l = 0, at = 0; l < layer_count; l++) {
        layers[l].first = at;
        at += layers[l].items;
        layers[l].items = 0;
    }
    for (int i = 0; i < item_count; i++) {
        Layer *l = &layers[node_layer(items[i].node)];
        layer_items[l->first + l->items++] = i;
    }
    /* each stacking context's layers, by z-index (a shell sort) */
    int n = layer_count - 1;
    for (int i = 0; i < n; i++) layer_kids[i] = i + 1;
    for (int gap = n / 2; gap > 0; gap /= 2)
        for (int i = gap; i < n; i++) {
            int v = layer_kids[i], j = i;
            for (; j >= gap && kid_before(v, layer_kids[j - gap]); j -= gap) layer_kids[j] = layer_kids[j - gap];
            layer_kids[j] = v;
        }
    for (int i = n - 1; i >= 0; i--) {
        Layer *c = &layers[layers[layer_kids[i]].context];
        c->kids = i;
        c->kid_count++;
    }
    paint_rank = 0;
    paint_layer(0, 0);
}

/* Where the sticky layers are when the page is scrolled to `at`. */
static void layers_place(int at) {
    if (layers_at == at) return;
    layers_at = at;
    for (int i = 1; i < layer_count; i++) {
        Layer *l = &layers[i];
        Node *n = l->node;
        l->dy = n->style.position == P_FIXED ? 0 : layers[l->up].dy;
        if (!l->sticky || !n->parent) continue;
        int y = n->y + l->dy, view_top = l->pinned ? 0 : at, view_h = VIEW_H;
        if (l->port) {
            view_top = l->port->y + l->port->style.border[0] + layers[node_layer(l->port)].dy;
            view_h = l->port->h - l->port->style.border[0] - l->port->style.border[2];
        }
        Node *p = n->parent;
        int from = p->y + layers[node_layer(p)].dy, to = from + p->h;
        if (n->style.offset[0].unit == 'p') {
            int want = view_top + n->style.offset[0].value;
            if (want > to - n->h) want = to - n->h;
            if (want > y) l->dy += want - y;
        } else {
            int want = view_top + view_h - n->style.offset[2].value - n->h;
            if (want < from) want = from;
            if (want < y) l->dy += want - y;
        }
    }
}

/* How far from its place on the page n is seen, the page scrolled to `at`:
   on the screen it is at n->y + this - at. */
static int seen_moved(Node *n, int at) {
    layers_place(at);
    Layer *l = &layers[node_layer(n)];
    return layer_count ? l->dy + (l->pinned ? at : 0) : 0;
}

/* ---------------------------------------------------------------- what is under the pointer */

/* The frontmost element with page point (px, py) in its box, the page scrolled to `at`. */
static Node *node_at(int px, int py, int at) {
    Node *found = NULL;
    int best = -1;
    if (!layer_count) return NULL;
    for (Node *n = document; n; n = next_in_tree(n, document)) {
        if (n->type != NODE_ELEMENT || n == document) continue;
        if (n->style.display == D_NONE || n->style.hidden || n->style.no_pointer || n->w <= 0 || n->h <= 0) continue;
        if (px < n->x || px >= n->x + n->w) continue;
        int rank = layers[node_layer(n)].rank;
        if (rank < best) continue;
        int y = py - seen_moved(n, at);
        if (y < n->y || y >= n->y + n->h) continue;
        int c[4];
        if (cut_around(n, c) && (px < c[0] || px >= c[2] || y < c[1] || y >= c[3])) continue;
        found = n;
        best = rank;
    }
    return found;
}

/* The item under page point (px, py): the topmost text, picture or
   control; -1 if there is none. */
static int item_at(int px, int py, int at) {
    for (int k = paint_count - 1; k >= 0; k--) {
        int i = paint_order[k];
        Item *it = &items[i];
        if (it->kind == IT_BORDER || it->kind == IT_MARKER) continue;
        if (it->node && it->node->type == NODE_ELEMENT && it->node->style.no_pointer) continue;
        int y = py - (it->node ? seen_moved(it->node, at) : 0);
        if (it->clipped && (px < it->clip[0] || px >= it->clip[2] || y < it->clip[1] || y >= it->clip[3])) continue;
        int slack = it->kind == IT_TEXT ? it->size / 512 + 1 : 0; /* half a space: the gaps between words */
        if (px >= it->x - slack && px < it->x + it->w + slack && y >= it->y - slack && y < it->y + it->h + slack) {
            if (it->kind == IT_RECT && !it->node) continue;
            return i;
        }
    }
    return -1;
}

/* The innermost element under page point (px, py) that can still scroll by dy. */
static Node *scroller_at(int px, int py, int at, int dy) {
    for (Node *n = node_at(px, py, at); n; n = block_around(n)) {
        if (!scrolls_y(n)) continue;
        int most = n->scroll_h - (n->h - n->style.border[0] - n->style.border[2]);
        if (dy > 0 ? n->scroll_top < most : n->scroll_top > 0) return n;
    }
    return NULL;
}
