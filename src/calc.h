/* A small calculator: + - * / ^ ( ) %, with x and × also meaning multiply. */
#include <glib.h>
#include <math.h>
#include <string.h>

typedef struct { const char *s; gboolean bad; int ops, depth; } Calc;

static double calc_sum(Calc *c);

static gboolean calc_eat(Calc *c, const char *t) {
    while (*c->s == ' ') c->s++;
    if (!g_str_has_prefix(c->s, t)) return FALSE;
    c->s += strlen(t);
    return TRUE;
}

static double calc_atom(Calc *c) {
    double v = 0;
    if (calc_eat(c, "(")) {
        if (++c->depth > 50) { c->bad = TRUE; return 0; }
        v = calc_sum(c);
        c->depth--;
        if (!calc_eat(c, ")")) c->bad = TRUE;
    } else {
        char num[64];
        int n = 0;
        for (; (g_ascii_isdigit(*c->s) || *c->s == '.' || *c->s == ',') && n < 63; c->s++)
            if (*c->s != ',') num[n++] = *c->s; /* 1,000 */
        num[n] = 0;
        char *end;
        v = g_ascii_strtod(num, &end);
        if (!n || *end) c->bad = TRUE;
    }
    if (!c->bad && calc_eat(c, "%")) { v /= 100; c->ops++; }
    return v;
}

static double calc_power(Calc *c) {
    if (++c->depth > 50) { c->bad = TRUE; return 0; }
    double v;
    if (calc_eat(c, "-")) {
        v = -calc_power(c); /* so -2^2 is -4 */
    } else {
        v = calc_atom(c);
        if (!c->bad && calc_eat(c, "^")) { c->ops++; v = pow(v, calc_power(c)); }
    }
    c->depth--;
    return v;
}

static double calc_product(Calc *c) {
    double v = calc_power(c);
    while (!c->bad) {
        if (calc_eat(c, "*") || calc_eat(c, "x") || calc_eat(c, "×")) v *= calc_power(c);
        else if (calc_eat(c, "/") || calc_eat(c, "÷")) v /= calc_power(c);
        else break;
        c->ops++;
    }
    return v;
}

static double calc_sum(Calc *c) {
    double v = calc_product(c);
    while (!c->bad) {
        if (calc_eat(c, "+")) v += calc_product(c);
        else if (calc_eat(c, "-")) v -= calc_product(c);
        else break;
        c->ops++;
    }
    return v;
}

/* Whether s is a sum worth answering. Dates and phone numbers are not. */
static gboolean calc(const char *s, double *out) {
    Calc c = {.s = s};
    if (!calc_eat(&c, "=") && strspn(s, "0123456789-") == strlen(s) && strlen(s) >= 8) return FALSE;
    *out = calc_sum(&c);
    while (*c.s == ' ') c.s++;
    return !c.bad && !*c.s && c.ops && isfinite(*out);
}
