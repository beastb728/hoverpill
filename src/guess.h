/* Decides whether a guess is close enough to a song's title. Typing mistakes, missing small
 * words, another word order and half a title are all fine; the artist's name is not. */
#include <glib.h>
#include <string.h>

#define GUESS_MAX 64           /* letters compared */

/* Lower case words without accents or punctuation, one space between them. */
static char *guess_plain(const char *text) {
    g_autofree char *split = g_utf8_normalize(text, -1, G_NORMALIZE_ALL);
    g_autofree char *low = g_utf8_casefold(split ? split : text, -1);
    GString *out = g_string_new(NULL);
    gboolean gap = FALSE;
    for (const char *c = low; *c; c = g_utf8_next_char(c)) {
        gunichar u = g_utf8_get_char(c);
        if (g_unichar_isalnum(u)) {
            if (gap && out->len) g_string_append_c(out, ' ');
            gap = FALSE;
            g_string_append_unichar(out, u);
        } else if (!g_unichar_ismark(u) && u != '\'' && u != 0x2019) gap = TRUE; /* don't is one word */
    }
    return g_string_free(out, FALSE);
}

/* The words that matter: no "the", unless that is all there is. */
static GStrv guess_words(const char *text) {
    static const char *small[] = {"the", "a", "an", "and", NULL};
    g_autofree char *p = guess_plain(text);
    GStrv all = g_strsplit(p, " ", -1);
    GPtrArray *keep = g_ptr_array_new();
    for (int i = 0; all[i]; i++)
        if (*all[i] && !g_strv_contains(small, all[i])) g_ptr_array_add(keep, g_strdup(all[i]));
    if (!keep->len) { g_ptr_array_free(keep, TRUE); return all; }
    g_strfreev(all);
    g_ptr_array_add(keep, NULL);
    return (GStrv)g_ptr_array_free(keep, FALSE);
}

/* Equal but for one slip per four letters, or per three in longer ones. Swapping two neighbours is one slip. */
static gboolean guess_near(const char *a, const char *b) {
    gunichar x[GUESS_MAX], y[GUESS_MAX];
    int n = 0, m = 0, d[GUESS_MAX + 1][GUESS_MAX + 1];
    for (; *a && n < GUESS_MAX; a = g_utf8_next_char(a)) x[n++] = g_utf8_get_char(a);
    for (; *b && m < GUESS_MAX; b = g_utf8_next_char(b)) y[m++] = g_utf8_get_char(b);
    int slips = m < 9 ? m / 4 : m / 3;
    if (ABS(n - m) > slips) return FALSE;
    for (int i = 0; i <= n; i++)
        for (int j = 0; j <= m; j++) {
            if (!i || !j) { d[i][j] = i + j; continue; }
            d[i][j] = MIN(MIN(d[i - 1][j], d[i][j - 1]) + 1, d[i - 1][j - 1] + (x[i - 1] != y[j - 1]));
            if (i > 1 && j > 1 && x[i - 1] == y[j - 2] && x[i - 2] == y[j - 1])
                d[i][j] = MIN(d[i][j], d[i - 2][j - 2] + 1);
        }
    return d[n][m] <= slips;
}

/* share: how much of the title has to be there, in percent */
static gboolean guess_matches(const char *guess, const char *title, const char *artist, int share) {
    g_auto(GStrv) g = guess_words(guess), t = guess_words(title), by = guess_words(artist ? artist : "");
    g_autofree char *gj = g_strjoinv("", g), *tj = g_strjoinv("", t);
    int gl = g_utf8_strlen(gj, -1), tl = g_utf8_strlen(tj, -1), hit = 0, said = 0;
    if (!gl || !tl) return FALSE;
    if (guess_near(gj, tj) || (strstr(tj, gj) && gl * 100 >= tl * share)) return TRUE;
    guint64 used = 0;
    for (int i = 0; g[i]; i++) {
        int len = g_utf8_strlen(g[i], -1), j = 0;
        while (t[j] && j < 64 && (used >> j & 1 || !guess_near(g[i], t[j]))) j++;
        if (t[j] && j < 64) {
            used |= G_GUINT64_CONSTANT(1) << j;
            hit += g_utf8_strlen(t[j], -1);
            said += len;
            continue;
        }
        for (j = 0; by[j] && !guess_near(g[i], by[j]); j++) ;
        if (by[j]) gl -= len;  /* naming the artist too does no harm */
    }
    return hit * 100 >= tl * share && said * 4 >= gl * 3; /* not just every word they know */
}

static gboolean guess_is_artist(const char *part, const char *artist) {
    g_autofree char *p = guess_plain(part), *a = guess_plain(artist ? artist : "");
    g_auto(GStrv) pw = g_strsplit(p, " ", -1), aw = g_strsplit(a, " ", -1);
    g_autofree char *pj = g_strjoinv("", pw), *aj = g_strjoinv("", aw);
    return strlen(pj) > 2 && strstr(aj, pj); /* also in "RickAstleyVEVO" */
}

/* brief is the title without clutter such as (Official Video) */
static gboolean guess_right(const char *guess, const char *title, const char *brief, const char *artist) {
    if (guess_matches(guess, title, artist, 60) && !guess_is_artist(guess, artist)) return TRUE;
    g_auto(GStrv) bars = g_strsplit(brief, " | ", 2); /* videos: "Song | Singer | Film" */
    const char *song = bars[0] ? bars[0] : brief, *dash = strstr(song, " - ");
    if (!dash) return guess_matches(guess, song, artist, 50);
    /* videos: "Artist - Song", now and then the other way round */
    g_autofree char *before = g_strndup(song, dash - song);
    if (guess_is_artist(dash + 3, artist)) return guess_matches(guess, before, artist, 50);
    if (guess_matches(guess, dash + 3, artist, 50)) return TRUE;
    return !guess_is_artist(guess, artist) && guess_matches(guess, song, artist, 60);
}
