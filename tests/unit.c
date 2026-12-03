/* Checks the calculator, and prints QR codes as images for tests/qr_read.py to read back. */
#include "calc.h"
#include "qr.h"

int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], "qr")) {
        guint8 m[QR_SIZE][QR_SIZE];
        if (!qr_encode(argv[2], m)) { g_print("too long\n"); return 1; }
        g_print("P1\n%d %d\n", QR_SIZE + 8, QR_SIZE + 8);
        for (int y = -4; y < QR_SIZE + 4; y++) {
            for (int x = -4; x < QR_SIZE + 4; x++)
                g_print("%d ", y >= 0 && y < QR_SIZE && x >= 0 && x < QR_SIZE ? m[y][x] : 0);
            g_print("\n");
        }
        return 0;
    }
    const struct { const char *s; gboolean ok; double v; } t[] = {
        {"23*47", TRUE, 1081}, {"2+3*4", TRUE, 14}, {"(2+3)*4", TRUE, 20}, {"-2^2", TRUE, -4},
        {"2^3^2", TRUE, 512}, {"2^-1", TRUE, 0.5}, {"1,000 + 5", TRUE, 1005}, {"20% x 50", TRUE, 10},
        {"3 x 4", TRUE, 12}, {"10/4", TRUE, 2.5}, {"5--3", TRUE, 8}, {"100-1", TRUE, 99},
        {"1/0", FALSE, 0}, {"42", FALSE, 0}, {"=42", FALSE, 0}, {"2026-12-04", FALSE, 0},
        {"98765-43210", FALSE, 0}, {"buy 2 eggs", FALSE, 0}, {"3+", FALSE, 0}, {"(1+2", FALSE, 0},
        {"1.2.3+1", FALSE, 0}, {"", FALSE, 0}};
    int bad = 0;
    double v;
    for (guint i = 0; i < G_N_ELEMENTS(t); i++) {
        gboolean ok = calc(t[i].s, &v);
        if (ok == t[i].ok && (!ok || fabs(v - t[i].v) < 1e-9)) continue;
        g_print("wrong: %s gave %s %g\n", t[i].s, ok ? "yes" : "no", v);
        bad++;
    }
    for (const char *c = "(-"; *c; c++) { /* must not run out of stack */
        char deep[1000];
        memset(deep, *c, sizeof deep - 1);
        deep[sizeof deep - 1] = 0;
        bad += calc(deep, &v);
    }
    g_print("calculator: %d wrong\n", bad);
    return bad > 0;
}
