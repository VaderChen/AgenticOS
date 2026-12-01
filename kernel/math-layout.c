#include "math-layout.h"
#include "richtext.h"
#include "kernel.h"

/* 先排成以基線定位的盒子，同一份幾何同時供量測、換行及繪製使用。 */
typedef struct {
    MathBox box;
    int first, last, next, x, y, size;
    unsigned cp;
    int rule_x, rule_y, rule_w, radical;
    bool limits;
} Node;
typedef struct {
    const char *p, *end;
    int used;
    bool bad, display;
} Parser;
enum { MAX_NODES = 1152, MAX_DEPTH = 24 };
static Node nodes[MAX_NODES];
static int max(int a, int b) {
    return a > b ? a : b;
}
static bool letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
static bool word(const char *p, size_t n, const char *s) {
    size_t i = 0;
    while (i < n && s[i] && p[i] == s[i])
        i++;
    return i == n && !s[i];
}
static void spaces(Parser *p) {
    while (p->p < p->end && (unsigned char)*p->p <= 32)
        p->p++;
}
static int make(Parser *p) {
    if (p->used + 1 >= MAX_NODES) {
        p->bad = true;
        return 0;
    }
    int i = ++p->used;
    nodes[i] = (Node){0};
    return i;
}
static int glyph_node(Parser *p, unsigned cp, int size) {
    int i = make(p);
    nodes[i].cp = cp;
    nodes[i].size = size;
    nodes[i].box = (MathBox){rich_advance(cp, size), size * 4 / 5 + 1, size / 4 + 1};
    return i;
}
static void place(int parent, int child, int x, int y) {
    Node *n = &nodes[parent], *c = &nodes[child];
    c->x = x;
    c->y = y;
    if (n->last)
        nodes[n->last].next = child;
    else
        n->first = child;
    n->last = child;
    n->box.width = max(n->box.width, x + c->box.width);
    n->box.up = max(n->box.up, c->box.up - y);
    n->box.down = max(n->box.down, c->box.down + y);
}
static const struct {
    const char *name;
    unsigned cp;
} symbols[] = {
    {"alpha", 0x3b1},       {"beta", 0x3b2},
    {"gamma", 0x3b3},       {"delta", 0x3b4},
    {"epsilon", 0x3b5},     {"theta", 0x3b8},
    {"lambda", 0x3bb},      {"mu", 0x3bc},
    {"pi", 0x3c0},          {"rho", 0x3c1},
    {"sigma", 0x3c3},       {"tau", 0x3c4},
    {"phi", 0x3c6},         {"omega", 0x3c9},
    {"Gamma", 0x393},       {"Delta", 0x394},
    {"Theta", 0x398},       {"Lambda", 0x39b},
    {"Sigma", 0x3a3},       {"Phi", 0x3a6},
    {"Omega", 0x3a9},       {"infty", 0x221e},
    {"sum", 0x2211},        {"prod", 0x220f},
    {"int", 0x222b},        {"iint", 0x222c},
    {"oint", 0x222e},       {"pm", 0xb1},
    {"mp", 0x2213},         {"times", 0xd7},
    {"div", 0xf7},          {"cdot", 0x22c5},
    {"le", 0x2264},         {"leq", 0x2264},
    {"ge", 0x2265},         {"geq", 0x2265},
    {"ne", 0x2260},         {"neq", 0x2260},
    {"approx", 0x2248},     {"equiv", 0x2261},
    {"propto", 0x221d},     {"partial", 0x2202},
    {"nabla", 0x2207},      {"in", 0x2208},
    {"notin", 0x2209},      {"subset", 0x2282},
    {"subseteq", 0x2286},   {"cup", 0x222a},
    {"cap", 0x2229},        {"forall", 0x2200},
    {"exists", 0x2203},     {"ldots", 0x2026},
    {"cdots", 0x22ef},      {"to", 0x2192},
    {"rightarrow", 0x2192}, {"leftarrow", 0x2190},
    {"Rightarrow", 0x21d2}, {"Leftrightarrow", 0x21d4},
    {"vert", '|'},          {"langle", 0x27e8},
    {"rangle", 0x27e9},
};
static int group(Parser *, int, int, char, bool);
static int atom(Parser *p, int size, int depth, bool text) {
    if (depth > MAX_DEPTH || p->p >= p->end) {
        p->bad = true;
        return 0;
    }
    if (*p->p == '{') {
        p->p++;
        return group(p, size, depth + 1, '}', text);
    }
    if (*p->p == '}') {
        p->bad = true;
        return 0;
    }
    if (*p->p != '\\') {
        unsigned c = next_unicode(&p->p);
        return glyph_node(p, c == '-' && !text ? 0x2212 : c, size);
    }
    p->p++;
    const char *cmd = p->p;
    while (p->p < p->end && letter(*p->p))
        p->p++;
    size_t len = (size_t)(p->p - cmd);
    if (!len) {
        if (p->p == p->end) {
            p->bad = true;
            return 0;
        }
        unsigned c = next_unicode(&p->p);
        return glyph_node(p, c == ',' || c == ';' || c == '!' ? ' ' : c, size);
    }
    spaces(p);
    if (word(cmd, len, "frac") || word(cmd, len, "dfrac") || word(cmd, len, "tfrac")) {
        int parent = make(p), sub = max(10, size - 2), a = atom(p, sub, depth + 1, false);
        spaces(p);
        int b = atom(p, sub, depth + 1, false);
        int w = max(nodes[a].box.width, nodes[b].box.width) + 6, axis = -(size / 4);
        place(parent, a, (w - nodes[a].box.width) / 2, axis - 3 - nodes[a].box.down);
        place(parent, b, (w - nodes[b].box.width) / 2, axis + 3 + nodes[b].box.up);
        nodes[parent].rule_y = axis;
        nodes[parent].rule_w = w;
        nodes[parent].box.width = w;
        return parent;
    }
    if (word(cmd, len, "sqrt")) {
        int parent = make(p), degree = 0;
        if (p->p < p->end && *p->p == '[') {
            p->p++;
            degree = group(p, max(9, size - 5), depth + 1, ']', false);
        }
        spaces(p);
        int a = atom(p, size, depth + 1, false);
        int start = degree ? nodes[degree].box.width : 0;
        place(parent, a, start + 10, 0);
        if (degree)
            place(parent, degree, 0, -nodes[a].box.up / 2);
        Node *r = &nodes[parent];
        r->rule_x = start + 9;
        r->rule_y = -nodes[a].box.up - 2;
        r->rule_w = nodes[a].box.width + 3;
        r->radical = 1;
        r->box.up = max(r->box.up, 2 - r->rule_y);
        r->box.width = start + 12 + nodes[a].box.width;
        return parent;
    }
    if (word(cmd, len, "text") || word(cmd, len, "mathrm") || word(cmd, len, "operatorname") ||
        word(cmd, len, "mathbf") || word(cmd, len, "mathit"))
        return atom(p, size, depth + 1, true);
    if (word(cmd, len, "left") || word(cmd, len, "right")) {
        if (p->p < p->end && *p->p == '.') {
            p->p++;
            return make(p);
        }
        return atom(p, size, depth + 1, false);
    }
    if (word(cmd, len, "quad") || word(cmd, len, "qquad")) {
        int i = make(p);
        nodes[i].box.width = size * (len == 5 ? 2 : 1);
        return i;
    }
    for (size_t j = 0; j < sizeof symbols / sizeof *symbols; j++)
        if (word(cmd, len, symbols[j].name)) {
            unsigned c = symbols[j].cp;
            bool limits = c == 0x2211 || c == 0x220f;
            int i = glyph_node(p, c, p->display && (limits || c == 0x222b) ? size + 6 : size);
            nodes[i].limits = limits;
            return i;
        }
    static const char *functions[] = {"sin", "cos", "tan", "log", "ln",
                                      "lim", "max", "min", "exp", "det"};
    for (size_t j = 0; j < sizeof functions / sizeof *functions; j++)
        if (word(cmd, len, functions[j])) {
            int i = make(p);
            for (size_t k = 0; k < len; k++)
                place(i, glyph_node(p, (unsigned char)cmd[k], size), nodes[i].box.width, 0);
            nodes[i].limits = word(cmd, len, "lim");
            return i;
        }
    p->bad = true;
    return 0;
}
static int group(Parser *p, int size, int depth, char stop, bool text) {
    if (depth > MAX_DEPTH) {
        p->bad = true;
        return 0;
    }
    int row = make(p);
    while (!p->bad && p->p < p->end) {
        if (!text)
            spaces(p);
        if (p->p == p->end)
            break;
        if (stop && *p->p == stop) {
            p->p++;
            return row;
        }
        int a = atom(p, size, depth, text), sup = 0, sub = 0;
        if (!text)
            spaces(p);
        while (!text && !p->bad && p->p < p->end && (*p->p == '^' || *p->p == '_')) {
            bool upper = *p->p++ == '^';
            spaces(p);
            int script = atom(p, max(9, size * 3 / 4), depth + 1, false);
            int *slot = upper ? &sup : &sub;
            if (*slot)
                p->bad = true;
            *slot = script;
            spaces(p);
        }
        if (sup || sub) {
            int parent = make(p);
            MathBox b = nodes[a].box;
            bool limits = nodes[a].limits && p->display;
            int w =
                limits ? max(b.width, max(nodes[sup].box.width, nodes[sub].box.width)) : b.width;
            place(parent, a, limits ? (w - b.width) / 2 : 0, 0);
            int x = b.width + 1;
            int uy =
                limits ? -b.up - nodes[sup].box.down - 1 : -max(size / 2, nodes[sup].box.down + 2);
            int ly = limits ? b.down + nodes[sub].box.up + 1 : max(size / 3, nodes[sub].box.up / 2);
            if (sup && sub)
                ly = max(ly, uy + nodes[sup].box.down + nodes[sub].box.up + 2);
            if (sup)
                place(parent, sup, limits ? (w - nodes[sup].box.width) / 2 : x, uy);
            if (sub)
                place(parent, sub, limits ? (w - nodes[sub].box.width) / 2 : x, ly);
            a = parent;
        }
        if (!p->bad)
            place(row, a, nodes[row].box.width, 0);
    }
    if (stop)
        p->bad = true;
    return row;
}
static void paint(int id, int x, int y, const MathInk *ink) {
    const Node *n = &nodes[id];
    if (n->cp)
        ink->glyph(ink->target, x, y, n->cp, n->size, 0);
    if (n->rule_w)
        ink->rule(ink->target, x + n->rule_x, y + n->rule_y, n->rule_w, 1);
    if (n->radical) {
        int left = x + n->rule_x - 9, low = y + n->box.down - 2;
        for (int k = 0; k < 4; k++)
            ink->rule(ink->target, left + k, low - 4 + k, 1, 2);
        int h = low - (y + n->rule_y);
        for (int k = 0; k <= h; k++)
            ink->rule(ink->target, left + 4 + 5 * k / max(1, h), low - k, 1, 2);
    }
    for (int i = n->first; i; i = nodes[i].next)
        paint(i, x + nodes[i].x, y + nodes[i].y, ink);
}
bool math_layout(const char *s, size_t n, bool display, int size, MathBox *box,
                 const MathInk *ink) {
    if (!n || n > 4096)
        return false;
    Parser p = {s, s + n, 0, false, display};
    nodes[0] = (Node){0};
    int root = group(&p, size, 0, 0, false);
    if (p.bad || !nodes[root].box.width)
        return false;
    *box = nodes[root].box;
    if (ink)
        paint(root, 0, 0, ink);
    return true;
}
