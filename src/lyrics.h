/* Reads timed lyrics out of an answer from lrclib.net: a JSON list of songs. */
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { int ms; char *text; } Line;

static void line_free(gpointer p) { g_free(((Line *)p)->text); }

static int line_order(gconstpointer a, gconstpointer b) { return ((const Line *)a)->ms - ((const Line *)b)->ms; }

/* Reads the JSON string starting at s (a quote). Returns what comes after it, or NULL if cut short. */
static const char *json_string(const char *s, GString *out) {
    g_string_truncate(out, 0);
    for (s++; *s && *s != '"'; s++) {
        if (*s != '\\') { g_string_append_c(out, *s); continue; }
        if (!*++s) return NULL;
        if (*s == 'u') {
            unsigned c = 0, low = 0;
            if (sscanf(s + 1, "%4x", &c) != 1 || strnlen(s, 5) < 5) return NULL;
            s += 4;
            if (c >= 0xD800 && c < 0xDC00 && s[1] == '\\' && s[2] == 'u' && strnlen(s, 7) == 7 &&
                sscanf(s + 3, "%4x", &low) == 1 && low >= 0xDC00 && low < 0xE000) {
                c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
                s += 6;
            }
            if (c && g_unichar_validate(c)) g_string_append_unichar(out, c);
        } else {
            g_string_append_c(out, *s == 'n' ? '\n' : *s == 't' ? '\t' : *s == 'r' ? '\r' : *s);
        }
    }
    return *s ? s + 1 : NULL;
}

/* "[01:02.34] words", one per line */
static GArray *lyrics_lines(const char *lrc) {
    GArray *a = g_array_new(FALSE, FALSE, sizeof(Line));
    g_array_set_clear_func(a, line_free);
    g_auto(GStrv) rows = g_strsplit(lrc, "\n", 2000);
    for (int i = 0; rows[i]; i++) {
        int min, at[8], n = 0;
        char *s = g_strstrip(rows[i]);
        while (n < 8 && *s == '[' && g_ascii_isdigit(s[1]) && strchr(s, ']')) { /* a repeated line has several */
            char *rest;
            min = CLAMP(strtol(s + 1, &rest, 10), 0, 600);
            if (*rest != ':') break;
            at[n++] = min * 60000 + (int)(CLAMP(g_ascii_strtod(rest + 1, NULL), 0, 60) * 1000 + 0.5);
            s = g_strchug(strchr(s, ']') + 1);
        }
        for (int k = 0; k < n; k++) {
            Line l = {at[k], g_utf8_make_valid(s, -1)};
            g_array_append_val(a, l);
        }
    }
    g_array_sort(a, line_order);
    return a;
}

/* The version of the song closest in length, or NULL. secs 0: unknown, so the first will do. */
static GArray *lyrics_pick(const char *json, double secs) {
    g_autoptr(GString) s = g_string_new(NULL);
    g_autofree char *best = NULL, *synced = NULL;
    double off = 3.01, length = 0; /* the timing is wrong for anything further away */
    for (const char *c = json; c && *c;) {
        if (*c == '{') { g_clear_pointer(&synced, g_free); length = 0; }
        if (*c == '}' && synced) {
            double d = secs > 0 ? ABS(length - secs) : 3;
            if (d < off) { off = d; g_free(best); best = g_steal_pointer(&synced); }
        }
        if (*c != '"') { c++; continue; }
        if (!(c = json_string(c, s))) break;
        while (*c == ' ') c++;
        if (*c != ':') continue;   /* a value, not a name */
        for (c++; *c == ' ';) c++;
        gboolean dur = !strcmp(s->str, "duration"), syn = !strcmp(s->str, "syncedLyrics");
        if (dur) length = g_ascii_strtod(c, NULL);
        if (*c != '"') continue;
        if (!(c = json_string(c, s))) break;
        if (syn) { g_free(synced); synced = g_strdup(s->str); }
    }
    if (!best) return NULL;
    GArray *a = lyrics_lines(best);
    if (a->len) return a;
    g_array_unref(a);
    return NULL;
}

/* Where to ask about a song. Video titles hold the artist too, and the "artist" is a channel. */
static char *lyrics_url(const char *brief, const char *artist) {
    g_auto(GStrv) bars = g_strsplit(brief, " | ", 3);
    const char *site = "https://lrclib.net/api/search?";
    if (bars[0] && (bars[1] || strstr(bars[0], " - "))) {
        g_autofree char *both = g_strconcat(bars[0], " ", bars[1], NULL);
        g_auto(GStrv) parts = g_strsplit(both, " - ", -1);
        g_autofree char *all = g_strjoinv(" ", parts), *q = g_uri_escape_string(all, NULL, FALSE);
        return g_strconcat(site, "q=", q, NULL);
    }
    g_auto(GStrv) who = g_strsplit(artist ? artist : "", ", ", 2);
    g_autofree char *t = g_uri_escape_string(brief, NULL, FALSE);
    g_autofree char *a = g_uri_escape_string(who[0] ? who[0] : "", NULL, FALSE);
    return g_strconcat(site, "track_name=", t, "&artist_name=", a, NULL);
}
