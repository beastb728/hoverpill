/* Checks the calculator and song guesses, and prints QR codes as images for tests/qr_read.py to read back. */
#include "calc.h"
#include "guess.h"
#include "lyrics.h"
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
    const struct { const char *guess, *title, *brief, *artist; gboolean ok; } s[] = {
        {"blinding lihgts", "Blinding Lights", NULL, "The Weeknd", TRUE},
        {"scientist", "The Scientist", NULL, "Coldplay", TRUE},
        {"rock n roll", "Rock & Roll", NULL, "Led Zeppelin", TRUE},
        {"dont stop beleiving", "Don’t Stop Believin'", NULL, "Journey", TRUE},
        {"hill lanterns paper", "Paper Lanterns On The Hill", NULL, "X", TRUE},
        {"deja vu", "Déjà Vu", NULL, "X", TRUE},
        {"夜に駆", "夜に駆ける", NULL, "X", TRUE},
        {"helo", "Adele - Hello (Official Video)", "Adele - Hello", "AdeleVEVO", TRUE},
        {"hello", "Hello - Adele", NULL, "Adele", TRUE},
        {"adele hello", "Adele - Hello", NULL, "Adele", TRUE},
        {"kesaria", "Kesariya | Some Singer | Some Film", NULL, "A Label", TRUE},
        {"coldplay scientist", "The Scientist", NULL, "Coldplay", TRUE},
        {"blue harbro", "Some Artist - Blue Harbour", NULL, "Some Channel", TRUE},
        {"weezer", "Weezer", NULL, "Weezer", TRUE},
        {"adele", "Hello - Adele", NULL, "Adele", FALSE},
        {"rick astley", "Rick Astley - Hi", NULL, "Rick Astley", FALSE},
        {"some artist", "Some Artist - Blue Harbour", NULL, "Some Channel", FALSE},
        {"the", "The End", NULL, "X", FALSE}, {"e", "Hello", NULL, "X", FALSE},
        {"blue", "Blue Harbour", NULL, "X", FALSE}, {"love me", "Love You", NULL, "X", FALSE},
        {"yellow", "Fix You", NULL, "Coldplay", FALSE}, {"?!", "Hello", NULL, "X", FALSE},
        {"one two hello red green blue sky", "Hello", NULL, "X", FALSE},
        {"hello", "", NULL, NULL, FALSE}};
    for (guint i = 0; i < G_N_ELEMENTS(s); i++) {
        if (guess_right(s[i].guess, s[i].title, s[i].brief ? s[i].brief : s[i].title, s[i].artist) == s[i].ok) continue;
        g_print("wrong: %s for %s\n", s[i].guess, s[i].title);
        bad++;
    }
    const char *json = "[{\"name\":\"a \\\"syncedLyrics\\\": {\",\"duration\":300,\"syncedLyrics\":\"[00:01.00] far\"},"
        "{\"duration\":181.0,\"plainLyrics\":\"x\",\"syncedLyrics\":\"[00:05.50] two\\n[00:01.00][01:02.03] caf\\u00e9 \\ud83c\\udfb5\\n[ar:x]\\n[00:09.00]\"},"
        "{\"duration\":180,\"syncedLyrics\":null}]";
    GArray *a = lyrics_pick(json, 180);
#define LINE(i) g_array_index(a, Line, i)
    if (!a || a->len != 4 || LINE(0).ms != 1000 || strcmp(LINE(0).text, "café 🎵") || LINE(1).ms != 5500 ||
        strcmp(LINE(1).text, "two") || *LINE(2).text || LINE(3).ms != 62030) { g_print("wrong: lyrics\n"); bad++; }
    if (a) g_array_unref(a);
    if (lyrics_pick(json, 240) || lyrics_pick("[]", 0) || lyrics_pick("[{\"syncedLyrics\":\"[00:", 0) ||
        lyrics_pick("\"\\u12", 0)) { g_print("wrong: lyrics from nothing\n"); bad++; }
    g_autofree char *u1 = lyrics_url("Some Artist - Blue Harbour", "Channel"), *u2 = lyrics_url("Yellow", "Coldplay, X");
    if (!g_str_has_suffix(u1, "?q=Some%20Artist%20Blue%20Harbour") && !strstr(u1, "Blue%20Harbour")) { g_print("wrong: %s\n", u1); bad++; }
    if (!g_str_has_suffix(u2, "track_name=Yellow&artist_name=Coldplay")) { g_print("wrong: %s\n", u2); bad++; }
    g_print("calculator, guesses and lyrics: %d wrong\n", bad);
    return bad > 0;
}
