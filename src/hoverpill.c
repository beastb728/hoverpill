/* hoverpill - a tiny floating pill for X11: current song + clipboard history.
 *
 * Nearly everything is event driven. The timers are short animations, a slow
 * check of where the mouse is so the blob can look at it, one wake-up per line of lyrics, a
 * once-a-second position refresh while the panel is open, and a cheap look at
 * CPU and memory every 15 seconds. */
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/shape.h>
#include <cairo-xlib.h>
#include <errno.h>
#include <fcntl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <glib/gstdio.h>
#include <locale.h>
#include <malloc.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "calc.h"
#include "guess.h"
#include "lyrics.h"
#include "qr.h"
#include "share.h"

/* ---------- layout ---------- */
#define PILL_H 32
#define PILL_EMPTY_W 48
#define PILL_TEXT_MAX 150      /* resting */
#define PILL_TOAST_MAX 215     /* briefly, when something happens */
#define PILL_LYRIC_W 308       /* never changes, so a new line is one repaint and no animation */
#define PANEL_W 340
#define PAD 14
#define ART 52
#define NOTE_Y 88
#define SOURCE_X (PAD + ART + 12)
#define SOURCES_W 160
#define SECS_X (PANEL_W - PAD - 78) /* the seconds on the guess row */
#define HEAD_Y (opt[S_NOTES] ? 120 : 88)
#define LIST_Y (HEAD_Y + 26)
#define ROW_H 28
#define MAX_HIST 6             /* shown */
#define KEEP_HIST 50           /* kept, for searching */
#define MAX_PINS 6
#define WIN_H (146 + MAX_ROWS * ROW_H + PAD) /* a full list is the tallest page */
#define MAX_CLIP (64 * 1024)
#define MAX_ART (8 * 1024 * 1024)

#define EXPAND_DELAY 160       /* ms, so a passing mouse doesn't open it */
#define COLLAPSE_DELAY 350
#define DOUBLE_CLICK 250
#define DRAG_SLOP 6

#define MAX_ROWS (MAX_HIST + MAX_PINS)
#define SLIDER_X 136
#define SLIDER_W 144

#define MARGIN 14              /* room around the pill to wobble into */
#define FACE_W 30
#define CONFETTI 44
#define THROW_SPEED 700        /* px/s; slower than this is just putting it down */
#define NAP 60                 /* s of quiet before the blob dozes off */

#define BTN_W 72
#define BTN_H 26
#define BTN_Y 54
#define MAX_ALERTS 5
#define NOTE_MAX 1000          /* bytes */
#define NOTE_IDLE 60           /* s, then let go of the keyboard */

#define HOG_POLL 15            /* s between looks */
#define HOG_LOOKS 8            /* busy looks in a row before speaking up: 2 min */
#define HOG_CORES 0.9
#define LOW_MEM 8              /* percent available */

#define MPRIS "org.mpris.MediaPlayer2"
#define MPRIS_PLAYER MPRIS ".Player"
#define MPRIS_PATH "/org/mpris/MediaPlayer2"
#define PROPS "org.freedesktop.DBus.Properties"

#define QR_PX 6
#define QR_TIME 300            /* s a code stays up */
#define GLARE_AFTER 3          /* s on a distracting window */
#define STOMP_AFTER 20
#define FRIEND_R 11            /* the second blob, when two apps play */
#define PERCH_REACH 16         /* px from a window's top edge that still counts as on it */
#define CAPE_MINS 45           /* a focus session this long earns a cape */
#define CAPE_TIME 1800         /* s */
#define FADE_STEPS 10
#define PASTE_GRACE 400        /* ms after a copy in which clipboard managers come and look at it */
#define GUESS_LABEL "Guess the song"

/* ---------- settings ---------- */
enum { S_FUN, S_OUTFITS, S_GUESS, S_NOTES, S_CLIP, S_SOUND, S_PORTS, S_SHELF, S_DOWNLOADS,
       S_COMMANDS, S_HOGS, S_GUARD, S_KEY, S_SIZE, S_GLASS, S_SKIN, S_LYRICS,
       S_FOCUS, S_BIRTHDAY, S_SECS, S_COUNT };
static const struct { const char *key, *label; int def, values; const char *names[9]; } spec[S_COUNT] = {
    [S_FUN] = {"fun", "Blob and fun", 1, 2, {0}},
    [S_OUTFITS] = {"outfits", "Outfits", 1, 9, {"Off", "On", "Surprise me", "Wizard", "Pirate", "Crown",
                  "Chef", "Cowboy", "Detective"}},
    [S_GUESS] = {"guess", "Guess the song", 0, 2, {0}},
    [S_NOTES] = {"notes", "Notes and text from screen", 1, 2, {0}},
    [S_CLIP] = {"clipboard", "Clipboard history", 1, 2, {0}},
    [S_SOUND] = {"sound", "App volumes", 1, 2, {0}},
    [S_PORTS] = {"ports", "Local servers", 1, 2, {0}},
    [S_SHELF] = {"shelf", "Drop shelf", 1, 2, {0}},
    [S_DOWNLOADS] = {"downloads", "Download pop-ups", 1, 2, {0}},
    [S_COMMANDS] = {"commands", "Slow command pop-ups", 1, 2, {0}},
    [S_HOGS] = {"hogs", "Busy app pop-ups", 1, 2, {0}},
    [S_GUARD] = {"guard", "Focus guard", 1, 2, {0}},
    [S_KEY] = {"key", "Shortcut to type", 1, 5, {"Off", "Ctrl+Alt+B", "Ctrl+Alt+J", "Ctrl+Alt+N", "Ctrl+Alt+Space"}},
    [S_SIZE] = {"size", "Size", 1, 3, {"Small", "Normal", "Large"}},
    [S_GLASS] = {"glass", "See-through", 1, 3, {"Less", "Normal", "More"}},
    [S_SKIN] = {"skin", "Colour", 0, 6, {"Album", "Slime", "Lava", "Galaxy", "Ocean", "Candy"}},
    [S_LYRICS] = {"lyrics", "Lyrics, from lrclib.net", 0, 2, {0}},
    [S_FOCUS] = {"focus", NULL, 25, 91, {0}},        /* minutes */
    [S_BIRTHDAY] = {"birthday", NULL, 0, 1232, {0}}, /* month * 100 + day */
    [S_SECS] = {"guess_seconds", NULL, 10, 121, {0}}, /* shown on the guess row */
};
static int opt[S_COUNT];

#define PAGE_ROWS 6            /* S_COUNT ends a page early */
static const struct { const char *label; int width, rows[PAGE_ROWS]; } pages[] = {
    {"Look", 46, {S_SKIN, S_OUTFITS, S_SIZE, S_GLASS, S_COUNT}},
    {"Fun", 40, {S_FUN, S_GUESS, S_LYRICS, S_COUNT}},
    {"Panel", 50, {S_NOTES, S_CLIP, S_SOUND, S_PORTS, S_SHELF, S_KEY}},
    {"Alerts", 50, {S_DOWNLOADS, S_COMMANDS, S_HOGS, S_GUARD, S_COUNT}}};
static int page;
static double scale = 1;       /* the pill is laid out at 1 and drawn at this */

/* ---------- state ---------- */
static Display *dpy;
static int scr, xfixes_ev, randr_ev;
static Window root, win, active_win;
static cairo_surface_t *surf;

static Atom D_AWARE, D_ENTER, D_POSITION, D_STATUS, D_LEAVE, D_DROP, D_FINISHED, D_SELECTION,
    D_TYPES, D_COPY, A_URIS, A_PLAIN, A_DROPPED;
static Atom A_WMNAME, A_NOTE, A_CLIPBOARD, A_TARGETS, A_UTF8, A_TEXT_UTF8, A_PROP, A_PWHINT,
    A_ACTIVE, A_STATE, A_FULLSCREEN, A_WORKAREA,
    A_HIDDEN, A_DESKTOP, A_WM_DESKTOP, A_CLIENTS, A_FRAME, A_SHADOW;

static int pill_cx, pill_y;    /* pill centre x and top y, in screen pixels */
static int win_x, win_y;
static gboolean anchor_bottom, hidden;

static double cur_w = PILL_EMPTY_W, cur_h = PILL_H, openness, alertness;
static gboolean expanded, inside;
static guint anim_id, hover_id, tick_id, toast_id, click_id, redraw_id, vol_id;

static char *toast;
static int mouse_x = -1, mouse_y = -1;
static gboolean pressed, dragging;
static int press_rx, press_ry, press_cx, press_py;

static GPtrArray *hist, *pins;
static gboolean clip_paused;
static char *owned_text;

typedef struct {
    char *name, *owner, *title, *brief, *artist, *art; /* brief: the title without clutter */
    char *label, *asked;       /* the app's name; the song last guessed, never asked twice */
    int label_w;
    gint64 length;
    gboolean playing;
    guint64 stamp;
} Player;

static GDBusConnection *bus;
static GPtrArray *players;
static Player *cur, *picked;   /* picked: the one you chose, until it stops and another starts */
static guint64 stamp_counter;
static gint64 position;
static char *art_url, *shown_track;
static cairo_surface_t *art_surf;
static double art_tint[3] = {0.09, 0.09, 0.11}, art_accent[3] = {0.85, 0.85, 0.9};
static const struct { double top[3], bottom[3], accent[3]; } skins[] = {
    {{0.10, 0.30, 0.12}, {0.04, 0.17, 0.08}, {0.60, 1.00, 0.40}}, /* slime */
    {{0.36, 0.09, 0.03}, {0.16, 0.03, 0.03}, {1.00, 0.62, 0.22}}, /* lava */
    {{0.15, 0.08, 0.32}, {0.04, 0.04, 0.13}, {0.78, 0.62, 1.00}}, /* galaxy */
    {{0.03, 0.24, 0.34}, {0.02, 0.10, 0.22}, {0.40, 0.88, 1.00}}, /* ocean */
    {{0.38, 0.13, 0.28}, {0.22, 0.10, 0.32}, {1.00, 0.66, 0.84}}, /* candy */
};
static double tint[3] = {0.09, 0.09, 0.11}, accent[3] = {0.85, 0.85, 0.9};
static int vol_steps;

typedef struct {
    enum { ALERT_CMD, ALERT_FILE, ALERT_HOG, ALERT_FOCUS, ALERT_HELLO } kind;
    char *title, *detail, *path;
    const char *btn[2];
    gboolean bad, confirm, party;
    int ms;
    int step;                  /* of the hello */
    int pid;                   /* for hogs; start guards against pid reuse */
    guint64 start;
    char *name;
} Alert;

static GQueue alerts = G_QUEUE_INIT; /* waiting */
static Alert *alert;                 /* showing, or fading out */
static gboolean alert_on;
static guint alert_id;

static GString *note;
static gboolean editing;
static guint note_id;
static XIM xim;
static XIC xic;

enum { TAB_CLIP, TAB_SOUND, TAB_PORTS, TAB_SHELF, TABS, TAB_SETTINGS = TABS, TAB_ACTIONS, TAB_QR, TAB_NONE };
static const struct { const char *label; int width, opt; } tabs[TABS] = {
    {"Clipboard", 68, S_CLIP}, {"Sound", 50, S_SOUND}, {"Ports", 46, S_PORTS}, {"Shelf", 56, S_SHELF}};
static int tab, tab_before;

typedef struct { char *name; GArray *ids; int vol; gboolean muted; } App; /* one per app */
static GPtrArray *apps;
static int sliding = -1;       /* row whose slider is held */
static guint app_vol_id, app_gen;
static char *app_dirty;        /* name of the app whose volume needs sending */

typedef struct { int port, pid; guint64 start; char *name, *where; } Port; /* pid 0: a service */
static GPtrArray *ports;
static int stop_pid;           /* asked "Sure?" about this one */

typedef struct { gboolean uris; char *data, *label; const char *kind; } Item;
static GPtrArray *shelf;
static Item *press_item;
static gboolean drop_over;     /* something is being dragged over the pill */

static gboolean scanning;      /* picking a piece of screen to read */

/* The blob. Moods that pass go in `mood`; the rest follow from what's going on. */
typedef enum { M_AWAKE, M_HAPPY, M_SLEEP, M_SWEAT, M_FAINT, M_OPEN, M_CHOMP, M_ANNOYED,
               M_GIGGLE, M_STAR, M_PUFF, M_BURP } Mood;
static gboolean fun = TRUE, asleep, blinking, sweating;
static Mood mood, mood_next;   /* next: what it thinks of what it just ate */
static int test_mood = -1, nap = NAP;
static guint mood_id, gaze_id, bob_id, home_id;
static int bobs, pokes;
static double gaze_x, gaze_y;
static gint64 mood_at, active_at, moved_at, blink_at, poked_at, huff_until;

static double wob, wob_v;      /* jelly: + is wide and flat, - is tall and thin */
static gboolean flying, homing, huff, caught;
static double fly_x, fly_y, fly_vx, fly_vy;
static int home_cx, home_cy, bounces;
static gboolean falling;       /* flying, with gravity */

/* Sitting on a window. rest is where the pill really lives, and goes back to afterwards. */
static Window perch_win, perch_top; /* the app's window, and the frame around it that moves */
static int perch_dx, rest_x, rest_y;
static guint perch_id;

static Player *buddy;          /* another app that is playing: the second blob */
static int hour_now = -1, test_hour = -1;
static gboolean serving;       /* a local server of yours is running */
static gint64 cape_until;

static GArray *lyrics;         /* of this song */
static int lyric_at = -1;
static char *lyric_track;
static guint lyric_id;

static guint sleep_id;         /* music sleep timer, then the fade */
static gint64 sleep_end;
static int fade_from, fade_step;

static int found[MAX_ROWS], found_n, found_sel = -1; /* copies that match what you type */
static GPtrArray *queue;       /* to paste one after another */
static guint queue_at, queue_id;
static gint64 queue_owned;
static gint64 stepped_at;
static struct { double x, y, vx, vy, life; int hue; } bits[CONFETTI];
static struct { int x, y; Time t; } trail[8]; /* recent drag points, to tell a throw */
static guint trail_n;

static enum { F_OFF, F_WORK, F_BREAK } phase; /* focus timer */
static gint64 focus_end, focus_len;
static guint focus_id;

static gboolean guessing, note_is_guess;
static int guess_left, streak;
static char *guess_title;      /* the song being guessed */
static guint guess_id;
static char *stash;            /* a note draft, put aside while guessing */
static gint64 party_until;
static int test_date;

/* Things to do with a shelf item. */
typedef enum { DO_PHONE, DO_SHRINK, DO_JPG, DO_PNG, DO_MERGE, DO_ZIP } Deed;
static struct { Deed deed; char label[48]; } deeds[6];
static int deed_count;
static GStrv deed_paths, deed_pdfs;
static char *deed_text, *deed_title;
static guint8 qr[QR_SIZE][QR_SIZE];
static guint qr_id;
static gboolean receiving;     /* the code is for sending files here */
static gboolean working;       /* a helper program is running */

/* What pressing Enter in the note box would do. */
static enum { B_NOTE, B_BIRTHDAY, B_CALC, B_TIMER, B_BLOCK, B_UNBLOCK, B_APP, B_SLEEP, B_PASTE, B_HELP } box;
static char *box_label, *box_arg;
static double box_value;
typedef struct { char *name, *low, *path; } Program;
static GPtrArray *programs;    /* only while typing */

static GStrv distractions;
static gboolean distracted, glaring;
static gint64 distracted_at;
static guint guard_id;
static int focus_mins;

static int wiggles, wiggle_x, wiggle_dir;
static gint64 wiggled_at;

static char **child_env;       /* our environment before we trimmed it */

enum { HIT_NONE, HIT_CARD, HIT_PREV, HIT_PLAY, HIT_NEXT, HIT_PAUSE, HIT_CLEAR,
       HIT_ROW, HIT_PIN, HIT_NOTE, HIT_NOTES, HIT_ALERT, HIT_BTN,
       HIT_TAB, HIT_APP, HIT_SLIDER, HIT_PORT, HIT_STOP, HIT_SHELF, HIT_UNSHELF,
       HIT_SCAN, HIT_OFF, HIT_FACE, HIT_GEAR,
       HIT_DONE, HIT_SET, HIT_TIMER, HIT_REVEAL, HIT_MORE, HIT_DEED,
       HIT_PAGE, HIT_SOURCE, HIT_SECS, HIT_FRIEND, HIT_RECEIVE };
typedef struct { int kind, row; } Hit;

static void retarget(void);
static void redraw(void);
static void alert_next(void);
static void hover(gboolean in);
static void note_append(const char *s);
static void mood_set(Mood m, int ms);
static void confetti(void);
static void draw_face(cairo_t *cr, double cx, double cy, double s);
static void wake(void);
static void draw_outfit(cairo_t *cr, double cx, double cy, double s);
static void focus_start(int what);
static void guess_end(gboolean right);
static void tab_refresh(void);
static void tab_open(int t);
static void qr_close(void);
static void guard_check(void);
static void box_update(void);
static void box_set(int kind, char *label, const char *arg);
static void key_grab(void);
static const KeySym shortcuts[] = {NoSymbol, XK_b, XK_j, XK_n, XK_space}; /* as in settings */
static void check_fullscreen(void);
static int index_of(GPtrArray *a, const char *s);
static void wobble(double push);
static void lyric_sync(void);
static void perch_fall(void);
static gboolean perch_follow(gpointer u);
static void bob_start(void);
static void queue_end(void);
static int volume_put(int v);
static void pointer_check(void);
static gboolean do_collapse(gpointer u);

/* ---------- small helpers ---------- */
static void cancel(guint *id) {
    if (*id) g_source_remove(*id);
    *id = 0;
}

static char *config_path(const char *file) {
    return g_build_filename(g_get_user_config_dir(), "hoverpill", file, NULL);
}

static void launch(const char *prog, const char *arg) {
    char *argv[] = {(char *)prog, (char *)arg, NULL};
    g_spawn_async(NULL, argv, child_env, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
                  G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
}

static char *notes_path(void) {
    const char *dir = g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS);
    return g_build_filename(dir ? dir : g_get_home_dir(), "quick-notes.txt", NULL);
}

static void save_file(const char *file, const char *text) {
    g_autofree char *path = config_path(file);
    g_autofree char *dir = g_path_get_dirname(path);
    g_autoptr(GError) err = NULL;
    g_mkdir_with_parents(dir, 0700);
    if (!g_file_set_contents_full(path, text, -1, G_FILE_SET_CONTENTS_CONSISTENT,
                                  0600, &err))
        g_warning("could not save %s: %s", path, err->message);
}

/* One line, whitespace collapsed, short enough to lay out cheaply. */
static char *preview(const char *s) {
    GString *out = g_string_new(NULL);
    gboolean space = FALSE;
    for (int n = 0; *s && n < 160; s = g_utf8_next_char(s)) {
        gunichar c = g_utf8_get_char(s);
        if (g_unichar_isspace(c) || g_unichar_iscntrl(c)) { space = out->len > 0; continue; }
        if (space) g_string_append_c(out, ' ');
        space = FALSE;
        g_string_append_unichar(out, c);
        n++;
    }
    return g_string_free(out, FALSE);
}

static void settings_save(void) {
    GString *out = g_string_new(NULL);
    for (int i = 0; i < S_COUNT; i++) g_string_append_printf(out, "%s=%d\n", spec[i].key, opt[i]);
    save_file("settings", out->str);
    g_string_free(out, TRUE);
}

static gboolean settings_load(void) { /* FALSE: there are none yet */
    g_autofree char *path = config_path("settings"), *text = NULL, *plain = config_path("plain");
    for (int i = 0; i < S_COUNT; i++) opt[i] = spec[i].def;
    if (g_file_get_contents(path, &text, NULL, NULL)) {
        g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
        for (int l = 0; lines[l]; l++) {
            char *eq = strchr(lines[l], '=');
            if (!eq) continue;
            *eq = 0;
            for (int i = 0; i < S_COUNT; i++)
                if (!strcmp(lines[l], spec[i].key)) opt[i] = CLAMP(atoi(eq + 1), 0, spec[i].values - 1);
        }
    }
    if (!g_unlink(plain)) { opt[S_FUN] = 0; settings_save(); } /* how 0.6 stored serious mode */
    opt[S_SECS] = MAX(opt[S_SECS], 5);
    fun = opt[S_FUN];
    scale = (double[]){0.85, 1, 1.25}[opt[S_SIZE]];
    return text != NULL;
}

static int page_x(int i) {
    int x = PAD;
    for (int j = 0; j < i; j++) x += pages[j].width;
    return x;
}
static int page_rows(void) {
    int n = 0;
    while (n < PAGE_ROWS && pages[page].rows[n] != S_COUNT) n++;
    return n;
}

static int tab_x(int i) {
    int x = PAD;
    for (int j = 0; j < i; j++) x += opt[tabs[j].opt] ? tabs[j].width : 0;
    return x;
}

static void tab_fix(void) { /* never sit on a tab that has been switched off */
    if ((tab >= TAB_SETTINGS && tab < TAB_NONE) || (tab < TABS && opt[tabs[tab].opt])) return;
    for (tab = 0; tab < TABS && !opt[tabs[tab].opt]; tab++) {}
    if (tab == TABS) tab = TAB_NONE;
}

static int px(double v) { return lround(v * scale); }

static int all_rows(void) { return pins->len + MIN(hist->len, MAX_HIST); }
static int rows(void) { return found_n ? found_n : all_rows(); }
static int row_at(int i) { return found_n ? found[i] : i; } /* pins first, then copies */
static const char *row_text(int i) {
    i = row_at(i);
    return i < (int)pins->len ? pins->pdata[i] : hist->pdata[i - pins->len];
}
static int alert_h(void) { return alert->btn[0] ? 92 : 60; }
static int list_rows(void) {
    return tab == TAB_SOUND ? (int)apps->len : tab == TAB_PORTS ? (int)ports->len
         : tab == TAB_SHELF ? (int)shelf->len : tab == TAB_SETTINGS ? page_rows()
         : tab == TAB_ACTIONS ? deed_count : tab == TAB_NONE || tab == TAB_QR ? 0 : rows();
}
static int panel_h(void) {
    if (tab == TAB_QR) return LIST_Y + (QR_SIZE + 8) * QR_PX + 30;
    /* searching leaves the size alone: no animation with every key */
    return LIST_Y + MAX(tab == TAB_CLIP ? all_rows() : list_rows(), 1) * ROW_H + PAD - 4;
}

/* ---------- text ---------- */
static PangoLayout *make_layout(cairo_t *cr, const char *text, const char *font, int width) {
    PangoLayout *l = pango_cairo_create_layout(cr);
    PangoFontDescription *d = pango_font_description_from_string(font);
    pango_layout_set_font_description(l, d);
    pango_font_description_free(d);
    pango_layout_set_single_paragraph_mode(l, TRUE);
    pango_layout_set_text(l, text, -1);
    if (width > 0) {
        pango_layout_set_width(l, width * PANGO_SCALE);
        pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    }
    return l;
}

/* Draws text vertically centred on cy. */
static void text_at(cairo_t *cr, const char *s, const char *font, double x, double cy,
                    int width, double alpha) {
    PangoLayout *l = make_layout(cr, s, font, width);
    int h;
    pango_layout_get_pixel_size(l, NULL, &h);
    cairo_set_source_rgba(cr, 1, 1, 1, alpha);
    cairo_move_to(cr, x, round(cy - h / 2.0));
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
}

static int text_width(const char *s, const char *font) {
    cairo_t *cr = cairo_create(surf);
    PangoLayout *l = make_layout(cr, s, font, 0);
    int w;
    pango_layout_get_pixel_size(l, &w, NULL);
    g_object_unref(l);
    cairo_destroy(cr);
    return w;
}

#define F_PILL "Ubuntu, Sans 10"
#define F_TITLE "Ubuntu, Sans Medium 11"
#define F_SMALL "Ubuntu, Sans 9"

/* Drops the likes of - From "Some Film", (feat. Someone) and [Official Video]. */
static char *short_title(const char *title) {
    static const char *clutter[] = {"from ", "feat", "ft.", "with ", "remaster", "live", "official", "lyric",
                                    "audio", "video", "version", "edit", "mono", "stereo", "deluxe",
                                    "soundtrack", "single", "bonus", "acoustic", "visuali", NULL};
    static const char *marks[] = {" - ", " (", " ["};
    char *out = g_strdup(title);
    for (char *c = out + 1; *out && *c; c++) {
        gboolean mark = FALSE;
        for (int i = 0; i < 3; i++) mark |= g_str_has_prefix(c, marks[i]);
        if (!mark) continue;
        g_autofree char *rest = g_utf8_strdown(c + (c[1] == '-' ? 3 : 2), -1);
        for (int i = 0; clutter[i]; i++)
            if (g_str_has_prefix(rest, clutter[i]) ||
                (c[1] != '-' ? strstr(rest, clutter[i]) != NULL
                             : strstr(rest, "remaster") || strstr(rest, "version") || strstr(rest, " edit"))) {
                *c = 0;
                return out;
            }
    }
    return out;
}

static gboolean singing(void) { return lyrics && opt[S_LYRICS] && cur && cur->playing && !guessing; }

static const char *pill_text(void) {
    if (drop_over) return "Drop to keep it here";
    if (toast) return toast;
    if (guessing) return GUESS_LABEL;
    if (singing() && lyric_at >= 0) {
        const char *line = g_array_index(lyrics, Line, lyric_at).text;
        if (*line) return line;
    }
    return cur && cur->title ? cur->brief : NULL;
}

/* ---------- geometry ---------- */
static void monitor_at(int x, int y, int *mx, int *my, int *mw, int *mh) {
    int n = 0;
    XRRMonitorInfo *m = XRRGetMonitors(dpy, root, True, &n);
    *mx = *my = 0;
    *mw = DisplayWidth(dpy, scr);
    *mh = DisplayHeight(dpy, scr);
    int pick = -1;
    for (int i = 0; i < n; i++) {
        if (x >= m[i].x && x < m[i].x + m[i].width && y >= m[i].y && y < m[i].y + m[i].height) {
            pick = i;
            break;
        }
        if (m[i].primary || pick < 0) pick = i;
    }
    if (pick >= 0) {
        *mx = m[pick].x; *my = m[pick].y;
        *mw = m[pick].width; *mh = m[pick].height;
    }
    if (m) XRRFreeMonitors(m);
}

/* Window is always full panel size; only the visible part takes input. */
static void place(gboolean settle) {
    int mx, my, mw, mh;
    monitor_at(pill_cx, pill_y, &mx, &my, &mw, &mh);
    pill_cx = CLAMP(pill_cx, mx + 40, mx + mw - 40);
    pill_y = CLAMP(pill_y, my, my + mh - px(PILL_H));
    if (settle) anchor_bottom = pill_y + px(WIN_H) > my + mh && pill_y > my + mh / 2;
    win_x = CLAMP(pill_cx - px(PANEL_W) / 2, mx, mx + mw - px(PANEL_W)) - px(MARGIN);
    win_y = (anchor_bottom ? pill_y + px(PILL_H) - px(WIN_H) : pill_y) - px(MARGIN);
    XMoveWindow(dpy, win, win_x, win_y);
}

static void visible_rect(double *x, double *y, double *w, double *h) {
    *w = cur_w;
    *h = cur_h;
    *x = CLAMP((pill_cx - win_x) / scale - cur_w / 2, MARGIN, MARGIN + PANEL_W - cur_w);
    *y = MARGIN + (anchor_bottom ? WIN_H - cur_h : 0);
}

/* Beside the pill, on whichever side has room. */
static gboolean friend_spot(double *cx, double *cy) {
    double x, y, w, h;
    if (!buddy || !fun || expanded || alert_on || drop_over || openness > 0.2 || alertness > 0.2) return FALSE;
    visible_rect(&x, &y, &w, &h);
    *cy = y + h - FRIEND_R;
    *cx = x + w + 4 + FRIEND_R;
    if (*cx + FRIEND_R > PANEL_W + 2 * MARGIN - 2) *cx = x - 4 - FRIEND_R;
    return *cx - FRIEND_R > 2;
}
static gboolean over_friend(double x, double y) {
    double cx, cy;
    return friend_spot(&cx, &cy) && hypot(x - cx, y - cy) <= FRIEND_R + 1;
}

static void update_input_shape(void) {
    double x, y, w, h, cx, cy;
    visible_rect(&x, &y, &w, &h);
    XRectangle r[2] = {{floor(x * scale), floor(y * scale), ceil(w * scale), ceil(h * scale)}};
    int n = 1;
    if (friend_spot(&cx, &cy))
        r[n++] = (XRectangle){floor((cx - FRIEND_R) * scale), floor((cy - FRIEND_R) * scale),
                              ceil(2 * FRIEND_R * scale), ceil(2 * FRIEND_R * scale)};
    XShapeCombineRectangles(dpy, win, ShapeInput, 0, 0, r, n, ShapeSet, Unsorted);
}

static void default_position(void) {
    int mx, my, mw, mh;
    monitor_at(-1, -1, &mx, &my, &mw, &mh);
    pill_cx = mx + mw / 2;
    pill_y = my + 8;
    Atom type; int fmt; unsigned long n, left; unsigned char *d = NULL;
    if (XGetWindowProperty(dpy, root, A_WORKAREA, 0, 4, False, XA_CARDINAL, &type, &fmt,
                           &n, &left, &d) == Success && d && n == 4 && fmt == 32) {
        long top = ((long *)d)[1];
        if (top >= my && top < my + mh / 4) pill_y = top + 8;
    }
    if (d) XFree(d);
}

static void load_position(void) {
    g_autofree char *path = config_path("position"), *s = NULL;
    if (!g_file_get_contents(path, &s, NULL, NULL) || sscanf(s, "%d %d", &pill_cx, &pill_y) != 2)
        default_position();
    rest_x = pill_cx; rest_y = pill_y;
}

/* ---------- hit testing ---------- */
static gboolean listed(const Player *p) { return p->title && *p->title; }

/* The apps you can switch between, named above the song when there are two or more.
 * Draws them, or without a cr returns the one at x. */
static int sources(cairo_t *cr, Hit hot, double at) {
    int n = 0;
    for (guint i = 0; i < players->len; i++) n += listed(players->pdata[i]);
    if (n < 2) return -1;
    double x = SOURCE_X;
    for (guint i = 0; i < players->len; i++) {
        Player *p = players->pdata[i];
        if (!listed(p)) continue;
        if (!p->label_w) p->label_w = text_width(p->label, F_SMALL);
        int w = MIN(p->label_w, MAX(SOURCES_W / n - 10, 8));
        if (cr) {
            gboolean on = p == cur || (hot.kind == HIT_SOURCE && hot.row == (int)i);
            text_at(cr, p->label, F_SMALL, x, 12, w, on ? 1 : 0.5);
            if (p == cur) {
                cairo_set_source_rgb(cr, accent[0], accent[1], accent[2]);
                cairo_rectangle(cr, x, 20, w, 1.5);
                cairo_fill(cr);
            }
        } else if (at >= x - 5 && at < x + w + 5) {
            return i;
        }
        x += w + 10;
    }
    return -1;
}

static Hit hit_test(int wx, int wy) {
    double x0, y0, w, h;
    visible_rect(&x0, &y0, &w, &h);
    double x = wx - x0, y = wy - y0;
    if (over_friend(wx, wy)) return (Hit){HIT_FRIEND, 0};
    if (x < 0 || y < 0 || x >= w || y >= h) return (Hit){HIT_NONE, 0};
    if (alert_on) {
        if (alertness < 0.6) return (Hit){HIT_NONE, 0}; /* don't click what isn't there yet */
        for (int i = 0; i < 2 && alert->btn[i]; i++) {
            double bx = w - PAD - (2 - i) * BTN_W - (1 - i) * 8;
            if (x >= bx && x < bx + BTN_W && y >= BTN_Y && y < BTN_Y + BTN_H)
                return (Hit){HIT_BTN, i};
        }
        return (Hit){HIT_ALERT, 0};
    }
    if (openness < 0.6)
        return (Hit){fun && (!pill_text() || x >= w - FACE_W - 4) ? HIT_FACE : HIT_CARD, 0};
    if (y < 22 && x >= PANEL_W - 29) return (Hit){HIT_OFF, 0};
    if (y < 22 && x >= PANEL_W - 51) return (Hit){HIT_GEAR, 0};
    if (y < 22 && x >= PANEL_W - 73) return (Hit){HIT_TIMER, 0};
    if (fun && y < 22 && x >= PANEL_W - 102) return (Hit){HIT_FACE, 0};
    if (guessing && y >= PAD && y < PAD + ART && x < PAD + ART + 4) return (Hit){HIT_REVEAL, 0};
    int source = y < 23 ? sources(NULL, (Hit){HIT_NONE, 0}, x) : -1;
    if (source >= 0) return (Hit){HIT_SOURCE, source};
    if (y < 86) {
        if (cur && y >= 22 && y < 58 && x >= PANEL_W - PAD - 90 && x < PANEL_W - PAD)
            return (Hit){HIT_PREV + (int)((x - (PANEL_W - PAD - 90)) / 30), 0};
        return (Hit){HIT_CARD, 0};
    }
    if (y < NOTE_Y) return (Hit){HIT_NONE, 0};
    if (y < HEAD_Y)
        return (Hit){x >= PANEL_W - 44 ? HIT_SCAN : x >= PANEL_W - 96 ? HIT_NOTES : HIT_NOTE, 0};
    if (y < LIST_Y) {
        for (int i = 0; tab == TAB_SETTINGS && i < (int)G_N_ELEMENTS(pages); i++)
            if (x >= page_x(i) - 8 && x < page_x(i) + pages[i].width - 8) return (Hit){HIT_PAGE, i};
        if (tab >= TAB_SETTINGS && tab < TAB_NONE) return (Hit){x >= PANEL_W - PAD - 44 ? HIT_DONE : HIT_NONE, 0};
        for (int i = 0; i < TABS; i++)
            if (opt[tabs[i].opt] && x >= tab_x(i) - 8 && x < tab_x(i) + tabs[i].width - 8)
                return (Hit){HIT_TAB, i};
        if (tab == TAB_SHELF && x >= PANEL_W - PAD - 72) return (Hit){HIT_RECEIVE, 0};
        if (tab == TAB_CLIP && x >= PANEL_W - PAD - 40) return (Hit){HIT_CLEAR, 0};
        if (tab == TAB_CLIP && x >= PANEL_W - PAD - 100) return (Hit){HIT_PAUSE, 0};
        return (Hit){HIT_NONE, 0};
    }
    int i = (y - LIST_Y) / ROW_H;
    if (i >= list_rows()) return (Hit){HIT_NONE, 0};
    if (tab == TAB_SETTINGS)
        return (Hit){pages[page].rows[i] == S_GUESS && x >= SECS_X && x < SECS_X + 44 ? HIT_SECS : HIT_SET, i};
    if (tab == TAB_ACTIONS) return (Hit){HIT_DEED, i};
    if (tab == TAB_SOUND) return (Hit){x >= SLIDER_X - 8 ? HIT_SLIDER : HIT_APP, i};
    if (tab == TAB_PORTS) {
        Port *p = ports->pdata[i];
        return (Hit){p->pid && x >= PANEL_W - 56 ? HIT_STOP : HIT_PORT, i};
    }
    if (tab == TAB_SHELF) return (Hit){x >= PANEL_W - 36 ? HIT_UNSHELF : x >= PANEL_W - 64 ? HIT_MORE : HIT_SHELF, i};
    if (i < rows()) return (Hit){x >= PANEL_W - 40 ? HIT_PIN : HIT_ROW, i};
    return (Hit){HIT_NONE, 0};
}

/* ---------- drawing ---------- */
static void rrect(cairo_t *cr, double x, double y, double w, double h, double r) {
    r = MIN(r, MIN(w, h) / 2);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI_2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI_2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI_2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI_2);
    cairo_close_path(cr);
}

static void draw_art(cairo_t *cr, double x, double y, double size, double radius) {
    cairo_save(cr);
    rrect(cr, x, y, size, size, radius);
    if (guessing) {
        cairo_set_source_rgba(cr, 1, 1, 1, 0.15);
        cairo_fill(cr);
        const char *font = size > 30 ? "Ubuntu, Sans Bold 22" : "Ubuntu, Sans Bold 10";
        text_at(cr, "?", font, x + (size - text_width("?", font)) / 2, y + size / 2, 0, 0.9);
    } else if (art_surf) {
        cairo_clip(cr);
        cairo_translate(cr, x, y);
        cairo_scale(cr, size / ART, size / ART);
        cairo_set_source_surface(cr, art_surf, 0, 0);
        cairo_paint(cr);
    } else {
        cairo_set_source_rgba(cr, 1, 1, 1, 0.12);
        cairo_fill(cr);
        double s = size / 24; /* a music note */
        cairo_set_source_rgba(cr, 1, 1, 1, 0.7);
        cairo_arc(cr, x + 10 * s, y + 16 * s, 2.6 * s, 0, 2 * G_PI);
        cairo_fill(cr);
        cairo_set_line_width(cr, 1.5 * s);
        cairo_move_to(cr, x + 12 * s, y + 16 * s);
        cairo_line_to(cr, x + 12 * s, y + 7 * s);
        cairo_line_to(cr, x + 16 * s, y + 9 * s);
        cairo_stroke(cr);
    }
    cairo_restore(cr);
}

static void triangle(cairo_t *cr, double cx, double cy, double s, int dir) {
    cairo_move_to(cr, cx - dir * s * 0.8, cy - s);
    cairo_line_to(cr, cx + dir * s * 0.8, cy);
    cairo_line_to(cr, cx - dir * s * 0.8, cy + s);
    cairo_close_path(cr);
    cairo_fill(cr);
}

static void draw_buttons(cairo_t *cr, Hit hot) {
    for (int i = 0; i < 3; i++) {
        double cx = PANEL_W - PAD - 90 + i * 30 + 15, cy = 40;
        gboolean on = hot.kind == HIT_PREV + i;
        if (on) {
            cairo_set_source_rgba(cr, 1, 1, 1, 0.14);
            cairo_arc(cr, cx, cy, 14, 0, 2 * G_PI);
            cairo_fill(cr);
        }
        cairo_set_source_rgba(cr, 1, 1, 1, on ? 1 : 0.8);
        if (i == 1 && cur->playing) {
            cairo_rectangle(cr, cx - 5, cy - 6, 3.5, 12);
            cairo_rectangle(cr, cx + 1.5, cy - 6, 3.5, 12);
            cairo_fill(cr);
        } else if (i == 1) {
            triangle(cr, cx + 1, cy, 7, 1);
        } else {
            int dir = i ? 1 : -1;
            triangle(cr, cx - dir, cy, 5, dir);
            cairo_rectangle(cr, cx + dir * 4.5 - 1, cy - 5, 2, 10);
            cairo_fill(cr);
        }
    }
}

static void draw_pin(cairo_t *cr, double cx, double cy, gboolean pinned, double alpha) {
    if (pinned) cairo_set_source_rgba(cr, accent[0], accent[1], accent[2], alpha);
    else cairo_set_source_rgba(cr, 1, 1, 1, alpha);
    cairo_set_line_width(cr, 1.4);
    cairo_move_to(cr, cx, cy + 1);
    cairo_line_to(cr, cx, cy + 7);
    cairo_stroke(cr);
    cairo_arc(cr, cx, cy - 2, 3.6, 0, 2 * G_PI);
    if (pinned) cairo_fill(cr); else cairo_stroke(cr);
}

static void row_highlight(cairo_t *cr, int i) {
    rrect(cr, 6, LIST_Y + i * ROW_H, PANEL_W - 12, ROW_H, 8);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.1);
    cairo_fill(cr);
}

static void draw_apps(cairo_t *cr, Hit hot) {
    if (!apps->len)
        text_at(cr, "No apps are playing sound", F_PILL, PAD, LIST_Y + ROW_H / 2, 0, 0.5);
    for (int i = 0; i < (int)apps->len; i++) {
        App *a = apps->pdata[i];
        double cy = LIST_Y + i * ROW_H + ROW_H / 2, f = CLAMP(a->vol, 0, 100) / 100.0;
        gboolean on = sliding == i ||
                      (sliding < 0 && (hot.kind == HIT_APP || hot.kind == HIT_SLIDER) && hot.row == i);
        double alpha = a->muted ? 0.4 : 0.95;
        if (on) row_highlight(cr, i);
        text_at(cr, a->name, F_PILL, PAD, cy, SLIDER_X - PAD - 14, alpha);
        rrect(cr, SLIDER_X, cy - 2, SLIDER_W, 4, 2);
        cairo_set_source_rgba(cr, 1, 1, 1, 0.16);
        cairo_fill(cr);
        cairo_set_source_rgba(cr, accent[0], accent[1], accent[2], alpha);
        if (f > 0) { rrect(cr, SLIDER_X, cy - 2, SLIDER_W * f, 4, 2); cairo_fill(cr); }
        cairo_arc(cr, SLIDER_X + SLIDER_W * f, cy, on ? 6 : 4.5, 0, 2 * G_PI);
        cairo_fill(cr);
        g_autofree char *pct = a->muted ? g_strdup("Muted") : g_strdup_printf("%d%%", a->vol);
        text_at(cr, pct, F_SMALL, PANEL_W - PAD - text_width(pct, F_SMALL), cy, 0, 0.7);
    }
}

static void draw_ports(cairo_t *cr, Hit hot) {
    if (!ports->len)
        text_at(cr, "No local servers running", F_PILL, PAD, LIST_Y + ROW_H / 2, 0, 0.5);
    for (int i = 0; i < (int)ports->len; i++) {
        Port *p = ports->pdata[i];
        double cy = LIST_Y + i * ROW_H + ROW_H / 2;
        gboolean on = (hot.kind == HIT_PORT || hot.kind == HIT_STOP) && hot.row == i;
        gboolean sure = p->pid && stop_pid == p->pid;
        if (on) row_highlight(cr, i);
        g_autofree char *num = g_strdup_printf("%d", p->port);
        text_at(cr, num, F_PILL, PAD, cy, 0, 1);
        int right = PANEL_W - PAD - (p->pid && (on || sure) ? 46 : 0), x = PAD + 50;
        int nw = MIN(text_width(p->name, F_PILL) + 2, 120);
        text_at(cr, p->name, F_PILL, x, cy, nw, 0.9);
        const char *where = on && hot.kind == HIT_PORT ? (p->pid ? "open in browser" : "copy address")
                                                       : p->where;
        text_at(cr, where, F_SMALL, x + nw + 10, cy, right - x - nw - 10, 0.55);
        if (!p->pid || !(on || sure)) continue;
        rrect(cr, PANEL_W - 54, cy - 10, 42, 20, 6);
        if (sure) cairo_set_source_rgba(cr, 0.8, 0.25, 0.25, 1);
        else cairo_set_source_rgba(cr, 1, 1, 1, hot.kind == HIT_STOP ? 0.26 : 0.12);
        cairo_fill(cr);
        const char *label = sure ? "Sure?" : "Stop";
        text_at(cr, label, F_SMALL, PANEL_W - 33 - text_width(label, F_SMALL) / 2.0, cy, 0, 1);
    }
}

static void draw_deeds(cairo_t *cr, Hit hot) {
    if (!deed_count) text_at(cr, "Nothing I can do with this one", F_PILL, PAD, LIST_Y + ROW_H / 2, 0, 0.5);
    for (int i = 0; i < deed_count; i++) {
        if (hot.kind == HIT_DEED && hot.row == i) row_highlight(cr, i);
        text_at(cr, deeds[i].label, F_PILL, PAD, LIST_Y + i * ROW_H + ROW_H / 2, 0, 0.95);
    }
}

static void draw_qr(cairo_t *cr) {
    double side = (QR_SIZE + 8) * QR_PX, x0 = (PANEL_W - side) / 2;
    rrect(cr, x0, LIST_Y, side, side, 10);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0, 0, 0);
    for (int y = 0; y < QR_SIZE; y++)
        for (int x = 0; x < QR_SIZE; x++)
            if (qr[y][x]) cairo_rectangle(cr, x0 + (x + 4) * QR_PX, LIST_Y + (y + 4) * QR_PX, QR_PX, QR_PX);
    cairo_fill(cr);
    const char *how = receiving ? "Scan to send files here, on the same Wi-Fi" : "Scan with your phone, on the same Wi-Fi";
    text_at(cr, how, F_SMALL, (PANEL_W - text_width(how, F_SMALL)) / 2, LIST_Y + side + 15, 0, 0.7);
}

static void draw_shelf(cairo_t *cr, Hit hot) {
    if (!shelf->len)
        text_at(cr, "Drag files, links or text onto the pill", F_PILL, PAD, LIST_Y + ROW_H / 2, 0, 0.5);
    for (int i = 0; i < (int)shelf->len; i++) {
        Item *it = shelf->pdata[i];
        double cy = LIST_Y + i * ROW_H + ROW_H / 2;
        gboolean on = (hot.kind == HIT_SHELF || hot.kind == HIT_UNSHELF || hot.kind == HIT_MORE) &&
                      hot.row == i;
        if (on) row_highlight(cr, i);
        text_at(cr, it->label, F_PILL, PAD, cy, PANEL_W - PAD - 84, 0.95);
        if (!on) {
            text_at(cr, it->kind, F_SMALL, PANEL_W - PAD - text_width(it->kind, F_SMALL), cy, 0, 0.5);
            continue;
        }
        cairo_set_source_rgba(cr, 1, 1, 1, hot.kind == HIT_MORE ? 1 : 0.6);
        for (int k = -1; k <= 1; k++) {
            cairo_new_path(cr);
            cairo_arc(cr, PANEL_W - 50 + k * 5, cy, 1.7, 0, 2 * G_PI);
            cairo_fill(cr);
        }
        cairo_set_source_rgba(cr, 1, 1, 1, hot.kind == HIT_UNSHELF ? 1 : 0.6);
        cairo_set_line_width(cr, 1.6);
        cairo_move_to(cr, PANEL_W - 28, cy - 4); cairo_line_to(cr, PANEL_W - 20, cy + 4);
        cairo_move_to(cr, PANEL_W - 20, cy - 4); cairo_line_to(cr, PANEL_W - 28, cy + 4);
        cairo_stroke(cr);
    }
}

/* A T inside viewfinder corners. */
static void draw_scan(cairo_t *cr, double cx, double cy, gboolean on) {
    rrect(cr, cx - 15, cy - 14, 30, 28, 8);
    cairo_set_source_rgba(cr, 1, 1, 1, on ? 0.2 : 0.07);
    cairo_fill(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, on ? 1 : 0.7);
    cairo_set_line_width(cr, 1.4);
    for (int i = 0; i < 4; i++) {
        int sx = i & 1 ? 1 : -1, sy = i & 2 ? 1 : -1;
        cairo_move_to(cr, cx + sx * 8, cy + sy * 4);
        cairo_line_to(cr, cx + sx * 8, cy + sy * 8);
        cairo_line_to(cr, cx + sx * 4, cy + sy * 8);
    }
    cairo_move_to(cr, cx - 3.5, cy - 3.5); cairo_line_to(cr, cx + 3.5, cy - 3.5);
    cairo_move_to(cr, cx, cy - 3.5); cairo_line_to(cr, cx, cy + 4);
    cairo_stroke(cr);
}

static void draw_icons(cairo_t *cr, Hit hot) {
    double cx = PANEL_W - 18, cy = 14;
    g_autofree char *hint = NULL;
    if (hot.kind == HIT_OFF) hint = g_strdup("Turn off");
    if (hot.kind == HIT_GEAR) hint = g_strdup("Settings");
    if (hot.kind == HIT_TIMER && !phase) hint = g_strdup_printf("Focus %d min, scroll to change", opt[S_FOCUS]);
    if (hot.kind == HIT_TIMER && phase) {
        int left = MAX(0, (focus_end - g_get_monotonic_time()) / G_USEC_PER_SEC);
        hint = g_strdup_printf("%d:%02d left, click to stop", left / 60, left % 60);
    }
    if (hint) text_at(cr, hint, F_SMALL, PANEL_W - 78 - text_width(hint, F_SMALL), cy, 0, 0.9);
    else {
        sources(cr, hot, 0);
        if (fun) draw_face(cr, PANEL_W - 88, 13, 0.85);
    }

    cairo_new_path(cr); /* text leaves a current point behind */
    cairo_set_line_width(cr, 1.5);
    cairo_set_source_rgba(cr, 1, 1, 1, hot.kind == HIT_OFF ? 1 : 0.5); /* power */
    cairo_arc(cr, cx, cy, 5, -G_PI_2 + 0.65, -G_PI_2 - 0.65 + 2 * G_PI);
    cairo_stroke(cr);
    cairo_move_to(cr, cx, cy - 6.5); cairo_line_to(cr, cx, cy - 0.5);
    cairo_stroke(cr);

    cx -= 22; /* gear */
    cairo_set_source_rgba(cr, 1, 1, 1, hot.kind == HIT_GEAR || tab == TAB_SETTINGS ? 1 : 0.5);
    cairo_arc(cr, cx, cy, 3.8, 0, 2 * G_PI);
    cairo_stroke(cr);
    for (int i = 0; i < 8; i++) {
        double a = i * G_PI / 4;
        cairo_move_to(cr, cx + cos(a) * 4.5, cy + sin(a) * 4.5);
        cairo_line_to(cr, cx + cos(a) * 6.6, cy + sin(a) * 6.6);
    }
    cairo_stroke(cr);

    cx -= 22; /* stopwatch */
    if (phase) cairo_set_source_rgb(cr, accent[0], accent[1], accent[2]);
    else cairo_set_source_rgba(cr, 1, 1, 1, hot.kind == HIT_TIMER ? 1 : 0.5);
    cairo_arc(cr, cx, cy + 1, 5.2, 0, 2 * G_PI);
    cairo_stroke(cr);
    cairo_move_to(cr, cx, cy + 1); cairo_line_to(cr, cx, cy - 2);
    cairo_move_to(cr, cx - 2, cy - 6.5); cairo_line_to(cr, cx + 2, cy - 6.5);
    cairo_stroke(cr);
}

static void draw_settings(cairo_t *cr, Hit hot) {
    for (int row = 0; row < page_rows(); row++) {
        int i = pages[page].rows[row];
        double cy = LIST_Y + row * ROW_H + ROW_H / 2;
        if ((hot.kind == HIT_SET || hot.kind == HIT_SECS) && hot.row == row) row_highlight(cr, row);
        text_at(cr, spec[i].label, F_PILL, PAD, cy, 0, 0.95);
        if (spec[i].names[0]) {
            const char *v = spec[i].names[opt[i]];
            text_at(cr, v, F_PILL, PANEL_W - PAD - text_width(v, F_PILL), cy, 0, 0.7);
            continue;
        }
        double x = PANEL_W - PAD - 28;
        if (i == S_GUESS) {
            g_autofree char *secs = g_strdup_printf("%d s", opt[S_SECS]);
            text_at(cr, secs, F_PILL, x - 10 - text_width(secs, F_PILL), cy, 0, hot.kind == HIT_SECS ? 1 : 0.7);
            cairo_new_path(cr);
        }
        rrect(cr, x, cy - 8, 28, 16, 8);
        if (opt[i]) cairo_set_source_rgb(cr, accent[0] * 0.75, accent[1] * 0.75, accent[2] * 0.75);
        else cairo_set_source_rgba(cr, 1, 1, 1, 0.18);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_arc(cr, x + (opt[i] ? 20 : 8), cy, 5.5, 0, 2 * G_PI);
        cairo_fill(cr);
    }
}

static void draw_note(cairo_t *cr, Hit hot) {
    gboolean on_note = editing || hot.kind == HIT_NOTE;
    rrect(cr, PAD - 6, NOTE_Y, PANEL_W - PAD - 40, 28, 8);
    cairo_set_source_rgba(cr, 1, 1, 1, on_note ? 0.14 : 0.07);
    cairo_fill(cr);
    int note_w = PANEL_W - 2 * PAD - 92;
    if (!note->len && !editing) {
        text_at(cr, hot.kind == HIT_SCAN ? "Copy text from the screen"
                    : guessing ? "Type your guess…" : "Write a note…", F_PILL, PAD + 2, NOTE_Y + 14, 0, 0.5);
    } else {
        PangoLayout *l = make_layout(cr, note->str, F_PILL, note_w);
        int tw, th;
        pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_START); /* typing happens at the end */
        pango_layout_get_pixel_size(l, &tw, &th);
        cairo_set_source_rgba(cr, 1, 1, 1, editing ? 1 : 0.7);
        cairo_move_to(cr, PAD + 2, NOTE_Y + 14 - th / 2);
        pango_cairo_show_layout(cr, l);
        g_object_unref(l);
        if (editing) {
            cairo_set_source_rgb(cr, accent[0], accent[1], accent[2]);
            cairo_rectangle(cr, PAD + 3 + (note->len ? tw : 0), NOTE_Y + 6, 1.5, 16);
            cairo_fill(cr);
        }
    }
    text_at(cr, editing ? (note_is_guess ? "Guess" : box == B_NOTE ? "Save" : "Go") : "Notes", F_SMALL, PANEL_W - 86, NOTE_Y + 14, 0,
            hot.kind == HIT_NOTES ? 1 : 0.6);
    draw_scan(cr, PANEL_W - 23, NOTE_Y + 14, hot.kind == HIT_SCAN);
}

static void draw_tab(cairo_t *cr, const char *label, int x, gboolean open, gboolean on) {
    text_at(cr, label, F_SMALL, x, HEAD_Y + 13, 0, open || on ? 1 : 0.5);
    if (!open) return;
    cairo_set_source_rgb(cr, accent[0], accent[1], accent[2]);
    cairo_rectangle(cr, x, HEAD_Y + 22, text_width(label, F_SMALL), 1.5);
    cairo_fill(cr);
}

static void draw_panel(cairo_t *cr, Hit hot) {
    draw_art(cr, PAD, PAD, ART, 8);
    draw_icons(cr, hot);
    double tx = PAD + ART + 12;
    if (cur) {
        int tw = PANEL_W - PAD - 96 - tx;
        g_autofree char *wait = g_strdup_printf("%d s, or click the cover", guess_left);
        const char *artist = guessing ? wait : cur->artist;
        gboolean has_artist = artist && *artist;
        text_at(cr, guessing ? GUESS_LABEL : cur->title ? cur->title : "Unknown", F_TITLE, tx, has_artist ? 31 : 40, tw, 1);
        if (has_artist) text_at(cr, artist, F_SMALL, tx, 50, tw, 0.7);
        draw_buttons(cr, hot);
        double w = PANEL_W - 2 * PAD;
        rrect(cr, PAD, 76, w, 3, 1.5);
        cairo_set_source_rgba(cr, 1, 1, 1, 0.16);
        cairo_fill(cr);
        if (cur->length > 0) {
            double f = CLAMP((double)position / cur->length, 0, 1);
            rrect(cr, PAD, 76, MAX(3, w * f), 3, 1.5);
            cairo_set_source_rgb(cr, accent[0], accent[1], accent[2]);
            cairo_fill(cr);
        }
    } else {
        text_at(cr, "Nothing playing", F_TITLE, tx, 40, 0, 0.7);
    }

    if (opt[S_NOTES]) draw_note(cr, hot);
    if (editing && !note_is_guess && box_label) {
        g_autofree char *enter = g_strdup_printf("Enter: %s", found_sel >= 0 ? "copy this" : box_label);
        if (found_n && found_sel < 0) {
            const char *how = "\u2193 picks a copy";
            if (text_width(enter, F_SMALL) < 110) text_at(cr, how, F_SMALL, PAD + 120, HEAD_Y + 13, 0, 0.6);
        }
        text_at(cr, enter, F_SMALL, PAD, HEAD_Y + 13, tab == TAB_CLIP ? 200 : 260, 1);
    } else if (toast) {
        text_at(cr, toast, F_SMALL, PAD, HEAD_Y + 13, tab == TAB_CLIP ? 200 : 260, 0.8);
    } else if (tab == TAB_SETTINGS) {
        for (int i = 0; i < (int)G_N_ELEMENTS(pages); i++)
            draw_tab(cr, pages[i].label, page_x(i), i == page, hot.kind == HIT_PAGE && hot.row == i);
    } else if (tab >= TAB_SETTINGS && tab < TAB_NONE) {
        text_at(cr, deed_title, F_SMALL, PAD, HEAD_Y + 13, 250, 1);
    } else {
        for (int i = 0; i < TABS; i++) {
            if (!opt[tabs[i].opt]) continue;
            gboolean on = hot.kind == HIT_TAB && hot.row == i;
            g_autofree char *label = i == TAB_SHELF && shelf->len
                ? g_strdup_printf("Shelf %u", shelf->len) : g_strdup(tabs[i].label);
            draw_tab(cr, label, tab_x(i), i == tab, on);
        }
    }
    if (tab >= TAB_SETTINGS && tab < TAB_NONE) {
        text_at(cr, "Done", F_SMALL, PANEL_W - PAD - text_width("Done", F_SMALL), HEAD_Y + 13, 0,
                hot.kind == HIT_DONE ? 1 : 0.6);
        if (tab == TAB_SETTINGS) draw_settings(cr, hot);
        else if (tab == TAB_ACTIONS) draw_deeds(cr, hot);
        else draw_qr(cr);
        return;
    }
    if (tab == TAB_NONE) {
        text_at(cr, "Every tab is switched off", F_PILL, PAD, LIST_Y + ROW_H / 2, 0, 0.5);
        return;
    }
    if (tab == TAB_SOUND) { draw_apps(cr, hot); return; }
    if (tab == TAB_PORTS) { draw_ports(cr, hot); return; }
    if (tab == TAB_SHELF) {
        const char *get = "From phone";
        text_at(cr, get, F_SMALL, PANEL_W - PAD - text_width(get, F_SMALL), HEAD_Y + 13, 0, hot.kind == HIT_RECEIVE ? 1 : 0.6);
        draw_shelf(cr, hot);
        return;
    }
    text_at(cr, clip_paused ? "Resume" : "Pause", F_SMALL, PANEL_W - PAD - 88, HEAD_Y + 13, 0,
            hot.kind == HIT_PAUSE || clip_paused ? 1 : 0.6);
    text_at(cr, "Clear", F_SMALL, PANEL_W - PAD - 32, HEAD_Y + 13, 0, hot.kind == HIT_CLEAR ? 1 : 0.6);

    if (!rows())
        text_at(cr, "Copied text will show up here", F_PILL, PAD, LIST_Y + ROW_H / 2, 0, 0.5);
    for (int i = 0; i < rows(); i++) {
        double y = LIST_Y + i * ROW_H;
        gboolean on = (hot.kind == HIT_ROW || hot.kind == HIT_PIN) && hot.row == i;
        gboolean pinned = row_at(i) < (int)pins->len;
        if (on || i == found_sel) row_highlight(cr, i);
        g_autofree char *p = preview(row_text(i));
        text_at(cr, p, F_PILL, PAD, y + ROW_H / 2, PANEL_W - PAD - 44, 0.95);
        if (pinned || on)
            draw_pin(cr, PANEL_W - 24, y + ROW_H / 2 - 2, pinned,
                     on && hot.kind == HIT_PIN ? 1 : 0.65);
    }
}

static void draw_alert(cairo_t *cr, double w, Hit hot) {
    double cx = PAD + 14, cy = 30;
    static const double good[] = {0.35, 0.8, 0.5}, bad[] = {0.95, 0.4, 0.38}, info[] = {0.4, 0.65, 1};
    const double *c = alert->bad ? bad : alert->kind == ALERT_FILE ? info : good;
    cairo_set_source_rgba(cr, c[0], c[1], c[2], 0.25);
    cairo_arc(cr, cx, cy, 14, 0, 2 * G_PI);
    cairo_fill(cr);
    cairo_new_path(cr);
    cairo_set_source_rgb(cr, c[0], c[1], c[2]);
    cairo_set_line_width(cr, 2);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    if (alert->kind == ALERT_HOG) {          /* ! */
        cairo_move_to(cr, cx, cy - 6); cairo_line_to(cr, cx, cy + 1);
        cairo_move_to(cr, cx, cy + 6); cairo_line_to(cr, cx, cy + 6);
    } else if (alert->kind == ALERT_FILE) {  /* down arrow */
        cairo_move_to(cr, cx, cy - 6); cairo_line_to(cr, cx, cy + 5);
        cairo_move_to(cr, cx - 5, cy); cairo_line_to(cr, cx, cy + 5); cairo_line_to(cr, cx + 5, cy);
    } else if (alert->kind == ALERT_FOCUS) { /* clock */
        cairo_arc(cr, cx, cy, 7, 0, 2 * G_PI);
        cairo_move_to(cr, cx, cy - 4); cairo_line_to(cr, cx, cy); cairo_line_to(cr, cx + 3, cy + 2);
    } else if (alert->kind == ALERT_HELLO) { /* a face */
        cairo_new_sub_path(cr); cairo_arc(cr, cx - 4, cy - 3, 0.8, 0, 2 * G_PI);
        cairo_new_sub_path(cr); cairo_arc(cr, cx + 4, cy - 3, 0.8, 0, 2 * G_PI);
        cairo_new_sub_path(cr); cairo_arc(cr, cx, cy + 1, 5, 0.3, G_PI - 0.3);
    } else if (alert->bad) {                 /* cross */
        cairo_move_to(cr, cx - 4, cy - 4); cairo_line_to(cr, cx + 4, cy + 4);
        cairo_move_to(cr, cx + 4, cy - 4); cairo_line_to(cr, cx - 4, cy + 4);
    } else {                                 /* tick */
        cairo_move_to(cr, cx - 5, cy); cairo_line_to(cr, cx - 1, cy + 4); cairo_line_to(cr, cx + 5, cy - 4);
    }
    cairo_stroke(cr);

    double tx = PAD + 40;
    text_at(cr, alert->title, F_TITLE, tx, 21, PANEL_W - PAD - tx, 1);
    text_at(cr, alert->detail, F_SMALL, tx, 40, PANEL_W - PAD - tx, 0.7);
    for (int i = 0; i < 2 && alert->btn[i]; i++) {
        gboolean sure = i == 1 && alert->confirm, on = hot.kind == HIT_BTN && hot.row == i;
        const char *label = sure ? "Sure?" : alert->btn[i];
        double bx = w - PAD - (2 - i) * BTN_W - (1 - i) * 8;
        rrect(cr, bx, BTN_Y, BTN_W, BTN_H, 8);
        if (sure) cairo_set_source_rgba(cr, 0.8, 0.25, 0.25, on ? 1 : 0.85);
        else cairo_set_source_rgba(cr, 1, 1, 1, on ? 0.24 : 0.12);
        cairo_fill(cr);
        text_at(cr, label, F_PILL, bx + (BTN_W - text_width(label, F_PILL)) / 2,
                BTN_Y + BTN_H / 2, 0, 1);
    }
}

static void colours_apply(void) {
    const double *t = art_tint, *a = art_accent;
    if (opt[S_SKIN]) { t = skins[opt[S_SKIN] - 1].top; a = skins[opt[S_SKIN] - 1].accent; }
    memcpy(tint, t, sizeof tint);
    memcpy(accent, a, sizeof accent);
}

static Mood mood_now(void) {
    if (test_mood >= 0) return test_mood;
    if (drop_over) return M_OPEN;
    if (working) return M_CHOMP;
    if (mood == M_GIGGLE) return mood;
    if (glaring) return M_ANNOYED;
    if (mood != M_AWAKE) return mood;
    return sweating ? M_SWEAT : asleep ? M_SLEEP : M_AWAKE;
}

static void draw_face(cairo_t *cr, double cx, double cy, double s) {
    Mood m = mood_now();
    double bite = fabs(sin((g_get_monotonic_time() - mood_at) / 1e6 * 10)); /* chewing */
    cairo_save(cr);
    cairo_translate(cr, cx, cy);
    cairo_scale(cr, s, s);
    cairo_new_path(cr);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_width(cr, 1.5);
    for (int side = -1; side <= 1; side += 2) {
        double ex = side * 5.5, ey = m == M_OPEN || m == M_CHOMP ? -6 : -2.5;
        cairo_set_source_rgb(cr, 1, 1, 1);
        if (m == M_STAR) {
            for (int k = 0; k < 10; k++) {
                double a = k * G_PI / 5 - G_PI_2, rad = k % 2 ? 2 : 4.8;
                cairo_line_to(cr, ex + cos(a) * rad, ey + sin(a) * rad);
            }
            cairo_close_path(cr);
            cairo_set_source_rgb(cr, 1, 0.85, 0.3);
            cairo_fill(cr);
        } else if (m == M_FAINT) {
            cairo_move_to(cr, ex - 2.5, ey - 2.5); cairo_line_to(cr, ex + 2.5, ey + 2.5);
            cairo_move_to(cr, ex + 2.5, ey - 2.5); cairo_line_to(cr, ex - 2.5, ey + 2.5);
            cairo_stroke(cr);
        } else if (m == M_HAPPY || m == M_CHOMP || m == M_GIGGLE || m == M_BURP) {
            cairo_arc(cr, ex, ey + 1.5, 3, G_PI + 0.3, -0.3);
            cairo_stroke(cr);
        } else if (m == M_SLEEP || blinking) {
            cairo_arc(cr, ex, ey - 1, 3, 0.5, G_PI - 0.5);
            cairo_stroke(cr);
        } else {
            cairo_arc(cr, ex, ey, 4, 0, 2 * G_PI);
            cairo_fill(cr);
            cairo_set_source_rgb(cr, 0.08, 0.08, 0.12);
            cairo_arc(cr, ex + gaze_x * 1.9, ey + gaze_y * 1.9, 2.1, 0, 2 * G_PI);
            cairo_fill(cr);
        }
        if (m == M_ANNOYED) { /* brows */
            cairo_set_source_rgb(cr, 1, 1, 1);
            cairo_set_line_width(cr, 2);
            cairo_move_to(cr, side * 1.8, ey - 3); cairo_line_to(cr, side * 9, ey - 6.5);
            cairo_stroke(cr);
            cairo_set_line_width(cr, 1.5);
        }
    }
    cairo_set_source_rgb(cr, 1, 1, 1);
    if (m == M_PUFF) { /* full cheeks, mouth shut */
        cairo_set_source_rgb(cr, 1, 0.62, 0.62);
        cairo_arc(cr, -8, 4.5, 4.4, 0, 2 * G_PI);
        cairo_fill(cr);
        cairo_arc(cr, 8, 4.5, 4.4, 0, 2 * G_PI);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_move_to(cr, -2, 5); cairo_line_to(cr, 2, 5);
        cairo_stroke(cr);
    } else if (m == M_OPEN || m == M_CHOMP || m == M_BURP) {
        double gape = m == M_OPEN ? 6.5 : m == M_BURP ? 5 : 1 + 4.5 * bite;
        cairo_save(cr);
        cairo_translate(cr, 0, 5.5);
        cairo_scale(cr, 7, gape);
        cairo_arc(cr, 0, 0, 1, 0, 2 * G_PI);
        cairo_restore(cr);
        cairo_set_source_rgb(cr, 0.1, 0.03, 0.06);
        cairo_fill_preserve(cr);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_stroke(cr);
    } else if (m == M_GIGGLE) { /* a big laugh that shakes */
        cairo_arc(cr, 0, 2 + bite, 4.8, 0, G_PI);
        cairo_close_path(cr);
        cairo_fill(cr);
    } else if (m == M_SLEEP) {
        cairo_arc(cr, 0, 5, 1.3, 0, 2 * G_PI);
        cairo_stroke(cr);
        cairo_set_line_width(cr, 1.1); /* z */
        cairo_move_to(cr, 9, -9.5); cairo_line_to(cr, 12.5, -9.5);
        cairo_line_to(cr, 9, -5.5); cairo_line_to(cr, 12.5, -5.5);
        cairo_stroke(cr);
    } else if (m == M_FAINT || m == M_SWEAT) {
        cairo_move_to(cr, -4, 6);
        cairo_curve_to(cr, -2, 3.5, -1.5, 8, 0, 5.5);
        cairo_curve_to(cr, 1.5, 3.5, 2, 8, 4, 5.5);
        cairo_stroke(cr);
    } else if (m == M_ANNOYED) {
        cairo_arc(cr, 0, 8.5, 3.2, G_PI + 0.4, -0.4);
        cairo_stroke(cr);
    } else {
        cairo_arc(cr, 0, 3, m == M_HAPPY || m == M_STAR ? 4 : 2.8, 0.35, G_PI - 0.35);
        cairo_stroke(cr);
    }
    if (m == M_SWEAT) {
        cairo_set_source_rgb(cr, 0.45, 0.8, 1);
        cairo_move_to(cr, 12.5, -11);
        cairo_curve_to(cr, 18, -1.5, 7, -1.5, 12.5, -11);
        cairo_fill(cr);
    }
    cairo_restore(cr);
}

/* Where a hat goes: the middle of the brim is at 0, -8. */
static void draw_hat(cairo_t *cr, int hat) {
    switch (hat) {
    case 0: /* wizard */
        cairo_move_to(cr, -7, -8);
        cairo_curve_to(cr, -4, -14, -2, -20, 5, -23);
        cairo_curve_to(cr, 3, -18, 5, -13, 7, -8);
        cairo_close_path(cr);
        cairo_set_source_rgb(cr, 0.36, 0.28, 0.8);
        cairo_fill_preserve(cr);
        cairo_new_path(cr);
        rrect(cr, -12, -10, 24, 3.4, 1.7);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 1, 0.85, 0.3);
        cairo_arc(cr, -1, -13, 1.2, 0, 2 * G_PI); cairo_fill(cr);
        cairo_arc(cr, 3, -16.5, 1, 0, 2 * G_PI); cairo_fill(cr);
        break;
    case 1: /* pirate */
        cairo_move_to(cr, -13, -8);
        cairo_curve_to(cr, -11, -13, -6, -12, 0, -19);
        cairo_curve_to(cr, 6, -12, 11, -13, 13, -8);
        cairo_curve_to(cr, 6, -10.5, -6, -10.5, -13, -8);
        cairo_close_path(cr);
        cairo_set_source_rgb(cr, 0.12, 0.12, 0.16);
        cairo_fill_preserve(cr);
        cairo_set_source_rgb(cr, 1, 0.82, 0.35);
        cairo_set_line_width(cr, 1);
        cairo_stroke(cr);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_arc(cr, 0, -13.5, 2, 0, 2 * G_PI); cairo_fill(cr);
        cairo_rectangle(cr, -1.2, -12.5, 2.4, 2); cairo_fill(cr);
        break;
    case 2: /* crown */
        cairo_move_to(cr, -8, -8); cairo_line_to(cr, -9, -17); cairo_line_to(cr, -4.5, -13);
        cairo_line_to(cr, 0, -19); cairo_line_to(cr, 4.5, -13); cairo_line_to(cr, 9, -17);
        cairo_line_to(cr, 8, -8);
        cairo_close_path(cr);
        cairo_set_source_rgb(cr, 1, 0.8, 0.25);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 0.9, 0.25, 0.4);
        cairo_arc(cr, 0, -11, 1.5, 0, 2 * G_PI); cairo_fill(cr);
        cairo_set_source_rgb(cr, 0.3, 0.6, 1);
        cairo_arc(cr, -5, -10.6, 1.1, 0, 2 * G_PI); cairo_fill(cr);
        cairo_arc(cr, 5, -10.6, 1.1, 0, 2 * G_PI); cairo_fill(cr);
        break;
    case 3: /* chef */
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_arc(cr, -5.5, -16, 4.5, 0, 2 * G_PI); cairo_fill(cr);
        cairo_arc(cr, 5.5, -16, 4.5, 0, 2 * G_PI); cairo_fill(cr);
        cairo_arc(cr, 0, -18, 5.2, 0, 2 * G_PI); cairo_fill(cr);
        cairo_rectangle(cr, -7, -15, 14, 7); cairo_fill(cr);
        cairo_set_source_rgb(cr, 0.78, 0.8, 0.86);
        cairo_rectangle(cr, -7, -10.5, 14, 1); cairo_fill(cr);
        break;
    case 4: /* cowboy */
        cairo_set_source_rgb(cr, 0.62, 0.4, 0.2);
        cairo_move_to(cr, -7, -9);
        cairo_curve_to(cr, -7, -20, -3, -19, 0, -17);
        cairo_curve_to(cr, 3, -19, 7, -20, 7, -9);
        cairo_close_path(cr);
        cairo_fill(cr);
        cairo_move_to(cr, -15, -12);
        cairo_curve_to(cr, -8, -8, 8, -8, 15, -12);
        cairo_curve_to(cr, 10, -5, -10, -5, -15, -12);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 0.3, 0.17, 0.08);
        cairo_rectangle(cr, -7, -11.5, 14, 2); cairo_fill(cr);
        break;
    case 5: /* detective: a deerstalker */
        cairo_set_source_rgb(cr, 0.6, 0.5, 0.36);
        cairo_arc(cr, 0, -9, 8.5, G_PI, 2 * G_PI); cairo_fill(cr);
        cairo_move_to(cr, -8, -10); cairo_line_to(cr, -14, -7); cairo_line_to(cr, -7, -7.5);
        cairo_move_to(cr, 8, -10); cairo_line_to(cr, 14, -7); cairo_line_to(cr, 7, -7.5);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 0.36, 0.28, 0.18);
        cairo_set_line_width(cr, 1);
        cairo_move_to(cr, 0, -17.5); cairo_line_to(cr, 0, -9);
        cairo_move_to(cr, -8, -12); cairo_line_to(cr, 8, -12);
        cairo_stroke(cr);
        cairo_arc(cr, 0, -18, 1.6, 0, 2 * G_PI); cairo_fill(cr);
        break;
    default: /* hard hat */
        cairo_set_source_rgb(cr, 1, 0.76, 0.15);
        cairo_arc(cr, 0, -9, 8.8, G_PI, 2 * G_PI); cairo_fill(cr);
        rrect(cr, -11.5, -10, 23, 3, 1.5); cairo_fill(cr);
        cairo_set_source_rgb(cr, 0.85, 0.58, 0.05);
        rrect(cr, -1.6, -19, 3.2, 8.5, 1.5); cairo_fill(cr);
    }
}

/* Hats stick out above the pill, so this is drawn on top of everything, unclipped. What's
 * happening decides first, then the hat you chose, then the season or the music. */
static void draw_outfit(cairo_t *cr, double cx, double cy, double s) {
    if (!fun || !opt[S_OUTFITS]) return;
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    int date = test_date ? test_date : g_date_time_get_month(now) * 100 + g_date_time_get_day_of_month(now);
    gint64 mono = g_get_monotonic_time();
    gboolean party = date == opt[S_BIRTHDAY] || mono < party_until;
    gboolean nap_time = mood_now() == M_SLEEP, music = cur && cur->playing;
    gboolean late = hour_now >= 1 && hour_now < 5; /* pyjamas */
    int hat = opt[S_OUTFITS] == 2 ? date % 100 % 6 : opt[S_OUTFITS] - 3;
    if (serving) hat = 6;
    cairo_save(cr);
    cairo_translate(cr, cx, cy);
    cairo_scale(cr, s, s);
    cairo_new_path(cr);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    if (mono < cape_until && mood_now() != M_OPEN) {
        cairo_move_to(cr, -8, 9);
        cairo_curve_to(cr, -4, 13, 4, 13, 8, 9);
        cairo_curve_to(cr, 11, 15, 12, 20, 15, 26);
        cairo_curve_to(cr, 9, 23, 5, 29, 0, 25);
        cairo_curve_to(cr, -5, 29, -9, 23, -15, 26);
        cairo_curve_to(cr, -12, 20, -11, 15, -8, 9);
        cairo_set_source_rgb(cr, 0.88, 0.16, 0.22);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 1, 0.82, 0.3);
        cairo_arc(cr, 0, 12.5, 1.8, 0, 2 * G_PI);
        cairo_fill(cr);
    }
    if (phase == F_WORK && mood_now() != M_ANNOYED) { /* reading glasses; off for a good glare */
        cairo_set_source_rgb(cr, 1, 0.78, 0.35);
        cairo_set_line_width(cr, 1.4);
        for (int side = -1; side <= 1; side += 2) {
            cairo_new_sub_path(cr);
            cairo_arc(cr, side * 5.7, -2.5, 5, 0, 2 * G_PI);
        }
        cairo_stroke(cr);
    }
    if (party) {
        cairo_move_to(cr, -5.5, -8); cairo_line_to(cr, 5.5, -8); cairo_line_to(cr, 0, -20);
        cairo_close_path(cr);
        cairo_set_source_rgb(cr, 0.95, 0.35, 0.6);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 1, 0.85, 0.3);
        cairo_set_line_width(cr, 1.6);
        cairo_move_to(cr, -3.6, -11); cairo_line_to(cr, 3, -13);
        cairo_stroke(cr);
        cairo_arc(cr, 0, -20, 2.1, 0, 2 * G_PI);
        cairo_fill(cr);
    } else if (nap_time || late || (hat < 0 && !music && date / 100 == 12)) { /* nightcap, or a Santa hat */
        gboolean bed = nap_time || late;
        if (late) { /* a striped collar */
            for (int i = -3; i <= 3; i++) {
                cairo_set_source_rgb(cr, i % 2 ? 1 : 0.4, i % 2 ? 1 : 0.5, i % 2 ? 1 : 0.95);
                cairo_rectangle(cr, i * 2.6 - 1.3, 10.5 - abs(i) * 0.6, 2.6, 4);
                cairo_fill(cr);
            }
        }
        if (bed) cairo_scale(cr, -1, 1); /* the nightcap flops away from the z */
        cairo_move_to(cr, -7, -8);
        cairo_curve_to(cr, -6, -17, 2, -20, 11, -12);
        cairo_curve_to(cr, 8, -13, 7, -12, 7, -8);
        cairo_close_path(cr);
        if (bed) cairo_set_source_rgb(cr, 0.4, 0.5, 0.95);
        else cairo_set_source_rgb(cr, 0.88, 0.2, 0.22);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 1, 1, 1);
        rrect(cr, -8, -10, 16, 3.4, 1.7);
        cairo_fill(cr);
        cairo_arc(cr, 11, -11.5, 2.4, 0, 2 * G_PI);
        cairo_fill(cr);
    } else {
        if (hat >= 0) draw_hat(cr, hat);
        if (music) { /* headphones; under a hat, only the ears show */
            cairo_set_source_rgb(cr, accent[0], accent[1], accent[2]);
            cairo_set_line_width(cr, 2);
            cairo_new_path(cr);
            if (hat < 0) cairo_arc(cr, 0, -1, 11.5, G_PI, 2 * G_PI);
            cairo_stroke(cr);
            rrect(cr, -14, -3, 4.5, 8, 2);
            rrect(cr, 9.5, -3, 4.5, 8, 2);
            cairo_fill(cr);
        }
    }
    cairo_restore(cr);
}

static void draw_friend(cairo_t *cr) {
    double cx, cy;
    if (!friend_spot(&cx, &cy)) return;
    cy -= fabs(wob) * 7;       /* hops along while the pill wobbles */
    cairo_new_path(cr);
    cairo_arc(cr, cx, cy, FRIEND_R, 0, 2 * G_PI);
    cairo_set_source_rgb(cr, accent[1] * 0.5, accent[2] * 0.4, accent[0] * 0.6); /* a cousin of the pill's colour */
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, inside && over_friend(mouse_x, mouse_y) ? 0.8 : 0.2);
    cairo_set_line_width(cr, 1.2);
    cairo_stroke(cr);
    draw_face(cr, cx, cy + 0.5, 0.68);
}

static void draw_pill(cairo_t *cr, double w, double h) {
    const char *t = pill_text();
    if (!t && fun) {
        draw_face(cr, w / 2, h / 2, 1);
        return;
    }
    if (!t) {
        for (int i = -1; i <= 1; i++) {
            cairo_arc(cr, w / 2 + i * 8, h / 2, 2, 0, 2 * G_PI);
            cairo_set_source_rgba(cr, 1, 1, 1, 0.6);
            cairo_fill(cr);
        }
        return;
    }
    draw_art(cr, 5, h / 2 - 11, 22, 11);
    int room = MAX(1, (int)w - 35 - 12 - (fun ? FACE_W : 0));
    gboolean small = singing() && !toast && text_width(t, F_PILL) > room; /* long lines */
    text_at(cr, t, small ? F_SMALL : F_PILL, 35, h / 2, room,
            cur && !cur->playing && !toast ? 0.6 : 0.95);
    if (fun) draw_face(cr, w - 22, h / 2, 1 + CLAMP((h - PILL_H) / 60, 0, 0.3));
}

static void draw_confetti(cairo_t *cr) {
    static const double hue[][3] = {{1, 0.35, 0.4}, {1, 0.8, 0.25}, {0.35, 0.85, 0.5},
                                    {0.35, 0.65, 1}, {0.8, 0.5, 1}};
    for (int i = 0; i < CONFETTI; i++) {
        if (bits[i].life <= 0) continue;
        const double *c = hue[bits[i].hue];
        cairo_save(cr);
        cairo_translate(cr, bits[i].x, bits[i].y);
        cairo_rotate(cr, bits[i].life * 7 + i);
        cairo_set_source_rgba(cr, c[0], c[1], c[2], MIN(1, bits[i].life * 2));
        cairo_rectangle(cr, -3, -2, 6, 4);
        cairo_fill(cr);
        cairo_restore(cr);
    }
}

static void draw(void) {
    if (hidden) return;
    double x, y, w, h;
    visible_rect(&x, &y, &w, &h);
    Hit hot = inside ? hit_test(mouse_x, mouse_y) : (Hit){HIT_NONE, 0};

    double glass = (double[]){0.9, 0.78, 0.55}[opt[S_GLASS]];
    cairo_t *cr = cairo_create(surf);
    cairo_push_group(cr);
    cairo_scale(cr, scale, scale);
    cairo_save(cr);
    /* only the outline wobbles: rescaling the text every frame would be costly */
    rrect(cr, x - wob * 11, y + wob * 4.5, w + wob * 22, h - wob * 9, 16 + 2 * MAX(openness, alertness));
    cairo_clip_preserve(cr);
    double solid = glass + (0.92 - glass) * MAX(openness, alertness);
    if (opt[S_SKIN]) {
        const double *t = tint, *b = skins[opt[S_SKIN] - 1].bottom;
        cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
        cairo_pattern_add_color_stop_rgba(g, 0, t[0], t[1], t[2], solid);
        cairo_pattern_add_color_stop_rgba(g, 1, b[0], b[1], b[2], solid);
        cairo_set_source(cr, g);
        cairo_pattern_destroy(g);
    } else {
        cairo_set_source_rgba(cr, tint[0], tint[1], tint[2], solid);
    }
    cairo_fill_preserve(cr);
    if (opt[S_SKIN] == 3) { /* stars, in the same places every time */
        cairo_path_t *edge = cairo_copy_path(cr);
        for (guint32 i = 1; i <= 130; i++) {
            guint32 mix = i * 2654435761u; /* scatters them */
            double sx = x + (mix >> 9) % PANEL_W, sy = y + (mix * 48271u >> 11) % 640;
            if (sx > x + w || sy > y + h) continue;
            cairo_new_path(cr);
            cairo_arc(cr, sx, sy, i % 5 ? 0.6 : 1.1, 0, 2 * G_PI);
            cairo_set_source_rgba(cr, 1, 1, 1, 0.25 + i % 4 * 0.12);
            cairo_fill(cr);
        }
        cairo_new_path(cr);
        cairo_append_path(cr, edge);
        cairo_path_destroy(edge);
    }
    if (drop_over) cairo_set_source_rgb(cr, accent[0], accent[1], accent[2]);
    else cairo_set_source_rgba(cr, 1, 1, 1, 0.16);
    cairo_set_line_width(cr, drop_over ? 4 : 2);
    cairo_stroke(cr);
    if (phase) { /* the border is the clock: it drains as time runs out */
        double ow = w + wob * 22, oh = h - wob * 9;
        double rad = MIN(16 + 2 * MAX(openness, alertness), MIN(ow, oh) / 2);
        double around = 2 * (ow + oh) - 8 * rad + 2 * G_PI * rad;
        double left = CLAMP((double)(focus_end - g_get_monotonic_time()) / focus_len, 0, 1);
        double dash[] = {around * left, around};
        rrect(cr, x - wob * 11, y + wob * 4.5, ow, oh, rad);
        cairo_set_dash(cr, dash, 2, 0);
        cairo_set_line_width(cr, 5);
        if (phase == F_WORK) cairo_set_source_rgb(cr, accent[0], accent[1], accent[2]);
        else cairo_set_source_rgb(cr, 0.4, 0.85, 0.55);
        if (left > 0) cairo_stroke(cr);
        cairo_new_path(cr);
        cairo_set_dash(cr, NULL, 0, 0);
    }

    cairo_translate(cr, x, y);
    double big = MAX(openness, alertness);
    if (big < 0.5) {
        cairo_push_group(cr);
        draw_pill(cr, w, h);
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, 1 - big * 2);
    }
    if (alert && alertness > 0.3) {
        cairo_push_group(cr);
        draw_alert(cr, w, hot);
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, (alertness - 0.3) / 0.7);
    }
    if (openness > 0.3) {
        cairo_translate(cr, (w - PANEL_W) / 2, 0);
        cairo_push_group(cr);
        draw_panel(cr, hot);
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, (openness - 0.3) / 0.7);
    }
    cairo_restore(cr);
    if (big < 0.2)
        draw_outfit(cr, pill_text() ? x + w - 22 : x + w / 2, y + h / 2, 1 + CLAMP((h - PILL_H) / 60, 0, 0.3));
    else if (openness > 0.9 && hot.kind != HIT_OFF && hot.kind != HIT_GEAR && hot.kind != HIT_TIMER)
        draw_outfit(cr, x + w - 88, y + 13, 0.85);
    draw_friend(cr);
    if (perch_win && big < 0.2 && !flying && !homing && !dragging) { /* feet, over the window's edge */
        cairo_set_source_rgb(cr, accent[0] * 0.7, accent[1] * 0.7, accent[2] * 0.7);
        for (int side = -1; side <= 1; side += 2) {
            rrect(cr, x + w / 2 + side * 9 - 5, y + h - 2, 10, 7, 3.5);
            cairo_fill(cr);
        }
    }
    draw_confetti(cr);
    cairo_pop_group_to_source(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_flush(surf);
    XFlush(dpy);
}

static gboolean redraw_cb(gpointer u) {
    (void)u;
    redraw_id = 0;
    draw();
    return G_SOURCE_REMOVE;
}
static void redraw(void) {
    if (!redraw_id && !hidden) redraw_id = g_idle_add(redraw_cb, NULL);
}

/* ---------- animation ---------- */
static void targets(double *w, double *h) {
    if (expanded) { *w = PANEL_W; *h = panel_h(); return; }
    if (alert_on) { *w = PANEL_W; *h = alert_h(); return; }
    const char *t = pill_text();
    *h = drop_over && fun ? 46 : PILL_H; /* open wide */
    *w = t ? (fun ? FACE_W : 0) + 35 + MIN(text_width(t, F_PILL) + 2, toast ? PILL_TOAST_MAX : PILL_TEXT_MAX) + 12
           : PILL_EMPTY_W;
    if (singing() && !toast && !drop_over) *w = PILL_LYRIC_W;
    *w = MIN(*w, PANEL_W); /* the window is no wider than this */
}

static double target_w, target_h;
static void save_position(void) {
    rest_x = pill_cx; rest_y = pill_y;
    g_autofree char *s = g_strdup_printf("%d %d\n", pill_cx, pill_y);
    save_file("position", s);
}

static gboolean go_home(gpointer u) {
    (void)u;
    home_id = 0;
    homing = TRUE;
    wake();
    return G_SOURCE_REMOVE;
}

static void landed(void) {
    flying = homing = falling = FALSE;
    place(TRUE);
    update_input_shape();
    if (huff) { /* it comes back once it has calmed down */
        huff = FALSE;
        home_id = g_timeout_add(1500, go_home, NULL);
        return;
    }
    if (bounces >= 3) mood_set(M_FAINT, 2000);
    if (perch_win) perch_follow(NULL);
    else save_position();
    inside = FALSE; /* so the panel opens if it came to rest under the mouse */
    pointer_check();
    alert_next();
}

/* Moves everything that isn't layout. Returns whether anything is still moving. */
static gboolean fx_step(void) {
    gint64 now = g_get_monotonic_time();
    double dt = CLAMP((now - stepped_at) / 1e6, 0.001, 0.033);
    gboolean busy = mood == M_CHOMP || mood == M_GIGGLE || (working && fun);
    stepped_at = now;

    wob_v += (-420 * wob - 15 * wob_v) * dt;
    wob = CLAMP(wob + wob_v * dt, -1, 1);
    if (fabs(wob) < 0.02 && fabs(wob_v) < 0.4) wob = wob_v = 0;
    else busy = TRUE;

    for (int i = 0; i < CONFETTI; i++) {
        if (bits[i].life <= 0) continue;
        bits[i].life -= dt;
        bits[i].vy += 420 * dt;
        bits[i].vx *= 1 - 1.2 * dt;
        bits[i].x += bits[i].vx * dt;
        bits[i].y += bits[i].vy * dt;
        busy = TRUE;
    }

    if (flying) {
        int mx, my, mw, mh;
        monitor_at(pill_cx, pill_y, &mx, &my, &mw, &mh);
        double half = MAX(cur_w / 2 * scale, 40), slow = exp(-1.8 * dt);
        double l = mx + half, rt = mx + mw - half, t = my, b = my + mh - px(PILL_H);
        fly_x += fly_vx * dt;
        fly_y += fly_vy * dt;
        fly_vx *= slow;
        fly_vy = falling ? fly_vy + 2400 * dt : fly_vy * slow;
        if (fly_x < l || fly_x > rt) {
            fly_x = CLAMP(fly_x, l, rt);
            wob_v -= MIN(fabs(fly_vx) / 60, 22);
            fly_vx *= -0.75;
            bounces++;
        }
        if (fly_y < t || fly_y > b) {
            fly_y = CLAMP(fly_y, t, b);
            wob_v += MIN(fabs(fly_vy) / 60, 22);
            fly_vy *= falling ? -0.4 : -0.75;
            bounces++;
        }
        pill_cx = round(fly_x);
        pill_y = round(fly_y);
        if (falling ? fly_y >= b && fabs(fly_vy) < 90 : hypot(fly_vx, fly_vy) < 40) landed();
        else place(FALSE);
        busy = TRUE;
    } else if (homing) {
        int d = home_cx - pill_cx, v = home_cy - pill_y;
        pill_cx += abs(d) < 8 ? (d > 0) - (d < 0) : d / 8;
        pill_y += abs(v) < 8 ? (v > 0) - (v < 0) : v / 8;
        if (!d && !v) landed();
        else place(FALSE);
        busy = TRUE;
    }
    return busy;
}

/* Drops every effect at once: going fullscreen, or fun switched off. */
static void fx_stop(void) {
    cancel(&bob_id);
    if (huff || homing || home_id) { pill_cx = home_cx; pill_y = home_cy; }
    if ((flying || homing) && !perch_win) save_position();
    flying = homing = huff = falling = FALSE;
    cancel(&home_id);
    wob = wob_v = 0;
    memset(bits, 0, sizeof bits);
    place(TRUE);
}

static gboolean anim_cb(gpointer u) {
    (void)u;
    double to = expanded ? 1 : 0, to_alert = alert_on ? 1 : 0;
    cur_w += (target_w - cur_w) * 0.28;
    cur_h += (target_h - cur_h) * 0.28;
    openness += (to - openness) * 0.28;
    alertness += (to_alert - alertness) * 0.28;
    gboolean moving = fx_step();
    gboolean done = !moving && fabs(target_w - cur_w) < 0.5 && fabs(target_h - cur_h) < 0.5 &&
                    fabs(to - openness) < 0.01 &&
                    fabs(to_alert - alertness) < 0.01;
    if (done) { cur_w = target_w; cur_h = target_h; openness = to; alertness = to_alert; }
    update_input_shape();
    draw();
    if (done) anim_id = 0;
    return done ? G_SOURCE_REMOVE : G_SOURCE_CONTINUE;
}

static void wake(void) {
    if (anim_id || hidden) return;
    stepped_at = g_get_monotonic_time();
    anim_id = g_timeout_add(16, anim_cb, NULL);
}

static void retarget(void) {
    targets(&target_w, &target_h);
    if (hidden) {
        cancel(&anim_id);
        cur_w = target_w; cur_h = target_h; openness = expanded ? 1 : 0;
        alertness = alert_on ? 1 : 0;
        update_input_shape();
    } else {
        wake();
    }
}

static gboolean toast_end(gpointer u) {
    (void)u;
    toast_id = 0;
    g_clear_pointer(&toast, g_free);
    retarget();
    return G_SOURCE_REMOVE;
}
static void show_toast(char *text, int ms) { /* takes text */
    g_free(toast);
    toast = text;
    cancel(&toast_id);
    toast_id = g_timeout_add(ms, toast_end, NULL);
    retarget();
}

/* ---------- the blob ---------- */

static void stir(void) { /* something happened: stay awake */
    active_at = g_get_monotonic_time();
    if (asleep) { asleep = FALSE; redraw(); }
}

static gboolean mood_over(gpointer u) {
    (void)u;
    mood_id = 0;
    mood = M_AWAKE;
    if (mood_next) {
        Mood m = mood_next;
        mood_set(m, 2400);
        if (m == M_BURP) { wobble(18); show_toast(g_strdup("Buuurp"), 1800); }
    }
    redraw();
    return G_SOURCE_REMOVE;
}
static void mood_set(Mood m, int ms) {
    if (!fun) return;
    stir();
    mood = m;
    mood_next = M_AWAKE;
    mood_at = g_get_monotonic_time();
    cancel(&mood_id);
    mood_id = g_timeout_add(ms, mood_over, NULL);
    if (m == M_CHOMP) wake();
    redraw();
}

static void wobble(double push) {
    if (!fun || hidden) return;
    wob_v = CLAMP(wob_v + push, -22, 22);
    wake();
}

static gboolean bob(gpointer u) {
    (void)u;
    wobble(bobs % 2 ? -6 : 6);
    if (--bobs > 0) return G_SOURCE_CONTINUE;
    bob_id = 0;
    return G_SOURCE_REMOVE;
}
static void bob_start(void) { /* a few beats, not the whole song */
    if (!fun || hidden) return;
    bobs = 10;
    if (!bob_id) bob_id = g_timeout_add(480, bob, NULL);
    mood_set(M_HAPPY, 5000);
}

static void confetti(void) {
    if (!fun || hidden) return;
    double x, y, w, h;
    visible_rect(&x, &y, &w, &h);
    for (int i = 0; i < CONFETTI; i++) {
        bits[i].x = MARGIN + 40 + (PANEL_W - 80) * g_random_double();
        bits[i].y = anchor_bottom ? WIN_H - 70 : MARGIN + 50;
        bits[i].vx = g_random_double_range(-130, 130);
        bits[i].vy = anchor_bottom ? g_random_double_range(-520, -250) : g_random_double_range(-200, 60);
        bits[i].life = g_random_double_range(1, 2);
        bits[i].hue = g_random_int_range(0, 5);
    }
    wake();
}

/* Is a server of yours running? Counts as on the Ports tab, but without looking up whose it is. */
static void outfit_check(void) {
    g_autoptr(GDateTime) t = g_date_time_new_now_local();
    int hour = test_hour >= 0 ? test_hour : g_date_time_get_hour(t);
    gboolean found_one = FALSE;
    const char *tables[] = {"/proc/net/tcp", "/proc/net/tcp6"};
    for (int i = 0; i < 2 && !found_one; i++) {
        FILE *in = fopen(tables[i], "re");
        char line[256];
        unsigned port, state, uid;
        while (in && !found_one && fgets(line, sizeof line, in))
            found_one = sscanf(line, " %*d: %*[0-9A-Fa-f]:%x %*s %x %*s %*s %*s %u", &port, &state, &uid) == 3 &&
                        state == 0x0A && uid == getuid() && port >= 1024 && port < 32768;
        if (in) fclose(in);
    }
    if (found_one != serving || hour != hour_now) redraw();
    serving = found_one;
    hour_now = hour;
}

/* Where to look, when to blink, when to nap. Asks for the pointer rarely unless it's close by. */
static gboolean gaze(gpointer u) {
    (void)u;
    static int last_x, last_y;
    gint64 now = g_get_monotonic_time();
    Window rw, cw; int rx, ry, wx, wy; unsigned mask;
    XQueryPointer(dpy, root, &rw, &cw, &rx, &ry, &wx, &wy, &mask);
    if (rx != last_x || ry != last_y) moved_at = now;
    last_x = rx; last_y = ry;

    double x, y, w, h;
    visible_rect(&x, &y, &w, &h);
    double dx = rx - (win_x + (x + w - (expanded ? 88 : 22)) * scale);
    double dy = ry - (win_y + (y + 14) * scale);
    double dist = hypot(dx, dy), gx = 0, gy = 0;
    gboolean close = dist < 350;
    if (close && now - moved_at < 1000000) stir();
    if (close && dist > 1) {
        double pull = MIN(1, dist / 40);
        gx = round(dx / dist * pull * 4) / 4; /* quarter steps: fewer repaints */
        gy = round(dy / dist * pull * 4) / 4;
    }
    gboolean doze = !(cur && cur->playing) && now - active_at > nap * G_USEC_PER_SEC;
    gboolean shut = !blinking && !doze && now > blink_at;
    if (gx != gaze_x || gy != gaze_y || doze != asleep || shut != blinking) redraw();
    gaze_x = gx; gaze_y = gy; asleep = doze; blinking = shut;
    static gint64 checked;     /* what it wears follows these, so a slow look is enough */
    if (opt[S_OUTFITS] && (!checked || now - checked > 30 * G_USEC_PER_SEC)) {
        checked = now;
        outfit_check();
    }
    if (shut) blink_at = now + g_random_int_range(4, 10) * G_USEC_PER_SEC;

    gint64 still = now - moved_at;
    int ms = shut ? 130 : still < 1500000 ? (close ? 50 : 250) : still < 60000000 ? 500 : 1500;
    gaze_id = g_timeout_add(ms, gaze, NULL);
    return G_SOURCE_REMOVE;
}
static void gaze_start(void) {
    cancel(&gaze_id);
    if (fun && !hidden) gaze(NULL);
}

static void fly(double vx, double vy) {
    fly_x = pill_cx; fly_y = pill_y;
    fly_vx = vx; fly_vy = vy;
    bounces = 0;
    flying = TRUE;
    wobble(fabs(vx) > fabs(vy) ? 8 : -8);
    wake();
}

static void poke(void) {
    gint64 now = g_get_monotonic_time();
    pokes = now - poked_at < 2 * G_USEC_PER_SEC ? pokes + 1 : 1;
    poked_at = now;
    wobble(14);
    if (pokes < 5) { mood_set(M_HAPPY, 900); return; }
    pokes = 0;
    mood_set(M_ANNOYED, 3800);
    huff_until = now + 3500000;
    int mx, my, mw, mh;
    monitor_at(pill_cx, pill_y, &mx, &my, &mw, &mh);
    home_cx = pill_cx; home_cy = pill_y;
    huff = TRUE;
    fly(pill_cx < mx + mw / 2 ? 900 : -900, 0);
    inside = FALSE;
    cancel(&hover_id);
    if (expanded) do_collapse(NULL);
}

static void fun_set(gboolean on) {
    fun = opt[S_FUN] = on;
    if (!on) {
        cancel(&mood_id);
        mood = M_AWAKE;
        fx_stop();
        if (perch_win) { perch_fall(); save_position(); }
    }
    else stir();
    settings_save();
    gaze_start();
    show_toast(g_strdup(on ? "Fun is on" : "Serious mode"), 1500);
}

/* ---------- pop-ups ---------- */
static void alert_free(Alert *a) {
    if (!a) return;
    g_free(a->title); g_free(a->detail); g_free(a->path); g_free(a->name);
    g_free(a);
}

static gboolean alert_end(gpointer u) {
    (void)u;
    alert_id = 0;
    alert_on = FALSE;
    if (alert->kind == ALERT_CMD || alert->kind == ALERT_FOCUS) mood_set(alert->bad ? M_FAINT : M_HAPPY, 4000);
    retarget();
    alert_next();
    return G_SOURCE_REMOVE;
}
static void alert_timer(void) {
    cancel(&alert_id);
    if (alert_on && !inside) alert_id = g_timeout_add(alert->ms, alert_end, NULL);
}
static void alert_dismiss(void) {
    cancel(&alert_id);
    alert_end(NULL);
}

static gboolean same_process(int pid, guint64 start);

/* Waits while the panel is open, another pop-up is up, or an app is fullscreen. */
static void alert_next(void) {
    if (alert_on || expanded || hidden || dragging || flying || homing) return;
    Alert *a;
    while ((a = g_queue_pop_head(&alerts)) && a->pid && !same_process(a->pid, a->start))
        alert_free(a); /* it quit while waiting its turn */
    if (!a) return;
    alert_free(alert);
    alert = a;
    alert_on = TRUE;
    alertness = 0;
    cancel(&hover_id);
    alert_timer();
    retarget();
    if (a->party) { party_until = g_get_monotonic_time() + 60 * G_USEC_PER_SEC; confetti(); }
}

static void alert_push(Alert *a) { /* takes a */
    if (g_queue_get_length(&alerts) >= MAX_ALERTS) alert_free(g_queue_pop_head(&alerts));
    g_queue_push_tail(&alerts, a);
    alert_next();
}

/* ---------- finished commands ---------- */
static char *socket_path(void) {
    const char *d = g_getenv("DISPLAY");
    g_autofree char *name = g_strdup_printf("hoverpill%s.sock", d ? d : "");
    char *dot = strchr(name, '.'); /* ":0.0" and ":0" are the same display */
    if (dot && strcmp(dot, ".sock")) strcpy(dot, ".sock");
    g_strdelimit(name, "/", '_');
    return g_build_filename(g_get_user_runtime_dir(), name, NULL);
}

static int open_socket(struct sockaddr_un *a) {
    g_autofree char *path = socket_path();
    *a = (struct sockaddr_un){.sun_family = AF_UNIX};
    if (g_strlcpy(a->sun_path, path, sizeof a->sun_path) >= sizeof a->sun_path) return -1;
    return socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
}

/* ---------- on and off ---------- */
/* Off means gone: the program quits, and stays off at login until turned on again. */
static void mark_off(gboolean off) {
    g_autofree char *path = config_path("off");
    if (off) save_file("off", "");
    else unlink(path);
}

static gboolean is_off(void) {
    g_autofree char *path = config_path("off");
    return g_file_test(path, G_FILE_TEST_EXISTS);
}

static void turn_off(void) {
    if (fade_step) volume_put(fade_from);
    g_autofree char *path = socket_path();
    mark_off(TRUE);
    unlink(path);
    exit(0); /* X drops our windows and grabs */
}

/* Asks the running pill to quit. FALSE if there is none. */
static gboolean send_word(const char *word) {
    struct sockaddr_un a;
    int fd = open_socket(&a);
    return fd >= 0 && sendto(fd, word, strlen(word), 0, (struct sockaddr *)&a, sizeof a) > 0;
}

/* hoverpill --done STATUS SECONDS COMMAND, called by the shell hook */
static int send_done(char **argv) {
    struct sockaddr_un a;
    int fd = open_socket(&a);
    g_autofree char *msg = g_strdup_printf("%s\n%s\n%.500s", argv[0], argv[1], argv[2]);
    if (fd >= 0) sendto(fd, msg, strlen(msg), 0, (struct sockaddr *)&a, sizeof a);
    return 0; /* no pill running is fine */
}

static char *duration(int s) {
    if (s < 60) return g_strdup_printf("%d s", s);
    if (s < 3600) return g_strdup_printf("%d min %d s", s / 60, s % 60);
    return g_strdup_printf("%d h %d min", s / 3600, s / 60 % 60);
}

static void box_open(Time t);

static gboolean on_done(int fd, GIOCondition c, gpointer u) {
    (void)c; (void)u;
    char buf[1024];
    ssize_t n = recv(fd, buf, sizeof buf - 1, 0);
    if (n <= 0) return G_SOURCE_CONTINUE;
    buf[n] = 0;
    if (!strcmp(buf, "off")) turn_off();
    if (!strcmp(buf, "type")) { box_open(CurrentTime); return G_SOURCE_CONTINUE; }
    if (!opt[S_COMMANDS]) return G_SOURCE_CONTINUE;
    g_auto(GStrv) f = g_strsplit(buf, "\n", 3);
    if (g_strv_length(f) != 3) return G_SOURCE_CONTINUE;
    int status = atoi(f[0]);
    g_autofree char *valid = g_utf8_make_valid(f[2], -1), *took = duration(MAX(0, atoi(f[1])));
    Alert *a = g_new0(Alert, 1);
    a->kind = ALERT_CMD;
    static gboolean failed_before;
    a->bad = status != 0;
    a->party = !status && (failed_before || atoi(f[1]) >= 60); /* worth celebrating */
    failed_before = status != 0;
    a->ms = 8000;
    a->title = preview(valid);
    a->detail = status ? g_strdup_printf("Failed with code %d after %s", status, took)
                       : g_strdup_printf("Finished in %s", took);
    alert_push(a);
    return G_SOURCE_CONTINUE;
}

static void box_open(Time t);

static void commands_init(void) {
    struct sockaddr_un a;
    int fd = open_socket(&a);
    if (fd < 0) return;
    unlink(a.sun_path); /* left by an earlier run; we hold the single-instance lock */
    if (bind(fd, (struct sockaddr *)&a, sizeof a)) { g_warning("no command alerts: cannot bind socket"); return; }
    g_unix_fd_add(fd, G_IO_IN, on_done, NULL);
}

/* ---------- downloads ---------- */
static char *dl_dir, *dl_last;
static GHashTable *dl_new;     /* files being created right now */
static int dl_count;
static guint dl_id;
static guint32 dl_cookie;

static gboolean is_partial(const char *n) {
    return g_str_has_suffix(n, ".crdownload") || g_str_has_suffix(n, ".part") ||
           g_str_has_suffix(n, ".partial") || g_str_has_suffix(n, ".opdownload");
}

static gboolean dl_flush(gpointer u) {
    (void)u;
    dl_id = 0;
    int count = dl_count;
    dl_count = 0;
    g_autofree char *path = g_build_filename(dl_dir, dl_last, NULL);
    GStatBuf st;
    if (count == 1 && (g_stat(path, &st) || !S_ISREG(st.st_mode) || !st.st_size))
        return G_SOURCE_REMOVE;
    Alert *a = g_new0(Alert, 1);
    a->kind = ALERT_FILE;
    a->ms = 10000;
    a->path = g_steal_pointer(&path);
    if (count == 1) {
        g_autofree char *size = g_format_size(st.st_size), *shown = g_filename_display_name(dl_last);
        a->title = preview(shown);
        a->detail = g_strdup_printf("Downloaded, %s", size);
        a->btn[0] = "Folder";
        a->btn[1] = "Open";
    } else {
        a->title = g_strdup_printf("%d new files", count);
        a->detail = g_strdup("In your downloads folder");
        a->btn[0] = "Dismiss";
        a->btn[1] = "Folder";
    }
    alert_push(a);
    return G_SOURCE_REMOVE;
}

static void dl_found(const char *name) {
    g_free(dl_last);
    dl_last = g_strdup(name);
    dl_count++;
    cancel(&dl_id);
    dl_id = g_timeout_add(500, dl_flush, NULL); /* group bursts, like unzipping */
}

static gboolean on_inotify(int fd, GIOCondition c, gpointer u) {
    (void)c; (void)u;
    char buf[8192] __attribute__((aligned(__alignof__(struct inotify_event))));
    ssize_t n = read(fd, buf, sizeof buf);
    for (char *p = buf; n > 0 && p < buf + n;) {
        struct inotify_event *e = (struct inotify_event *)p;
        p += sizeof *e + e->len;
        if (!e->len || e->mask & IN_ISDIR) continue;
        /* Browsers rename a partial file when done; other tools write it in place.
         * Plain moves, renames and edits are not downloads. */
        if (e->mask & IN_MOVED_FROM) {
            dl_cookie = is_partial(e->name) ? e->cookie : 0;
            g_hash_table_remove(dl_new, e->name);
        } else if (e->mask & IN_MOVED_TO) {
            g_hash_table_remove(dl_new, e->name);
            if (dl_cookie && e->cookie == dl_cookie && !is_partial(e->name)) dl_found(e->name);
        } else if (e->name[0] == '.' || is_partial(e->name)) {
            continue;
        } else if (e->mask & IN_CREATE) {
            if (g_hash_table_size(dl_new) > 256) g_hash_table_remove_all(dl_new);
            g_hash_table_add(dl_new, g_strdup(e->name));
        } else if (e->mask & IN_CLOSE_WRITE && g_hash_table_contains(dl_new, e->name)) {
            g_autofree char *path = g_build_filename(dl_dir, e->name, NULL);
            GStatBuf st;
            if (g_stat(path, &st) || !st.st_size) continue; /* Firefox's empty placeholder */
            g_hash_table_remove(dl_new, e->name);
            dl_found(e->name);
        }
    }
    return G_SOURCE_CONTINUE;
}

static void downloads_watch(gboolean on) {
    static int fd = -1;
    static guint id;
    cancel(&id);
    cancel(&dl_id);
    if (fd >= 0) close(fd);
    fd = -1;
    if (!on) return;
    if (!dl_dir) {
        const char *d = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD);
        dl_dir = d ? g_strdup(d) : g_build_filename(g_get_home_dir(), "Downloads", NULL);
        dl_new = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    }
    dl_count = 0;
    g_hash_table_remove_all(dl_new);
    fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd < 0 || inotify_add_watch(fd, dl_dir, IN_CREATE | IN_CLOSE_WRITE | IN_MOVED_FROM |
                                    IN_MOVED_TO | IN_ONLYDIR) < 0) {
        g_warning("not watching downloads in %s", dl_dir);
        if (fd >= 0) close(fd);
        fd = -1;
        return;
    }
    id = g_unix_fd_add(fd, G_IO_IN, on_inotify, NULL);
}

static void show_in_folder(const char *path) {
    g_autofree char *uri = g_filename_to_uri(path, NULL, NULL);
    if (!bus || !uri) return;
    const char *uris[] = {uri, NULL};
    g_dbus_connection_call(bus, "org.freedesktop.FileManager1", "/org/freedesktop/FileManager1",
                           "org.freedesktop.FileManager1", "ShowItems",
                           g_variant_new("(^ass)", uris, ""), NULL, G_DBUS_CALL_FLAGS_NONE,
                           -1, NULL, NULL, NULL);
}

/* ---------- resource hogs ---------- */
typedef struct { int pid, ppid; char comm[32]; guint64 ticks, start, mem; } Proc;
typedef struct { guint64 start, ticks; int looks; } Seen;

static GHashTable *seen;       /* pid -> Seen, only while the machine is busy */
static GHashTable *told;       /* "pid:start" already mentioned, and ignored names */
static guint64 busy_before;
static gint64 looked_at;
static gboolean mem_told;
static int hog_poll = HOG_POLL, low_mem = LOW_MEM;
static const char *hog_only;   /* tests: never look at any other program */

static gboolean read_proc(int pid, Proc *p) {
    char path[64], buf[1024];
    g_snprintf(path, sizeof path, "/proc/%d/stat", pid);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return FALSE;
    ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) return FALSE;
    buf[n] = 0;
    char *l = strchr(buf, '('), *r = strrchr(buf, ')');
    if (!l || !r) return FALSE;
    *r = 0;
    unsigned long long ut, st, start, vsize;
    long rss;
    if (sscanf(r + 1, " %*c %d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu %*d %*d %*d %*d "
               "%*d %*d %llu %llu %ld", &p->ppid, &ut, &st, &start, &vsize, &rss) != 6 || !vsize)
        return FALSE; /* kernel threads have no memory of their own */
    p->pid = pid;
    p->ticks = ut + st;
    p->start = start;
    p->mem = rss;
    g_strlcpy(p->comm, l + 1, sizeof p->comm);
    return TRUE;
}

static gboolean same_process(int pid, guint64 start) {
    Proc p;
    return read_proc(pid, &p) && p.start == start;
}

static char *nice_name(const Proc *p) {
    g_autofree char *exe = g_strdup_printf("/proc/%d/exe", p->pid);
    g_autofree char *target = g_file_read_link(exe, NULL);
    char *name = target ? g_path_get_basename(target) : g_strdup(p->comm);
    char *gone = strstr(name, " (deleted)");
    if (gone) *gone = 0;
    if (g_str_has_prefix(name, "python") || !strcmp(name, "node")) { /* name the script instead */
        g_autofree char *cl = g_strdup_printf("/proc/%d/cmdline", p->pid), *args = NULL;
        gsize len;
        if (g_file_get_contents(cl, &args, &len, NULL)) {
            char *a1 = args + strlen(args) + 1;
            if (a1 < args + len && !strcmp(a1, "-m")) a1 += 3; /* python -m http.server */
            if (a1 < args + len && *a1 && *a1 != '-') {
                g_free(name);
                name = g_path_get_basename(a1);
            }
        }
    }
    char *valid = g_utf8_make_valid(name, -1);
    g_free(name);
    return valid;
}

/* Only the user's own apps, and never the desktop itself. */
static gboolean closable(const Proc *p) {
    static const char *keep[] = {"gnome-shell", "gnome-session-b", "Xorg", "Xwayland", "systemd",
                                 "dbus-daemon", "gdm-x-session", "pulseaudio", "pipewire",
                                 "wireplumber", "hoverpill", NULL};
    g_autofree char *dir = g_strdup_printf("/proc/%d", p->pid);
    GStatBuf st;
    return !g_strv_contains(keep, p->comm) && !g_stat(dir, &st) && st.st_uid == getuid();
}

static void hog_alert(const Proc *p, char *name, char *title, char *detail) { /* takes strings */
    Alert *a = g_new0(Alert, 1);
    a->kind = ALERT_HOG;
    a->bad = TRUE;
    a->ms = 20000;
    a->pid = p->pid;
    a->start = p->start;
    a->name = name;
    a->title = title;
    a->detail = detail;
    gboolean can = closable(p);
    a->btn[0] = can ? "Ignore" : "Dismiss";
    a->btn[1] = can ? "Close" : "Ignore";
    alert_push(a);
}

static void check_cpu(GArray *procs, double secs) {
    double hz = sysconf(_SC_CLK_TCK);
    GHashTable *now = g_hash_table_new_full(NULL, NULL, NULL, g_free);
    for (guint i = 0; i < procs->len; i++) {
        Proc *p = &g_array_index(procs, Proc, i);
        Seen *old = g_hash_table_lookup(seen, GINT_TO_POINTER(p->pid)), *s = g_new0(Seen, 1);
        s->start = p->start;
        s->ticks = p->ticks;
        g_hash_table_insert(now, GINT_TO_POINTER(p->pid), s);
        if (!old || old->start != p->start) continue;
        double cores = (p->ticks - old->ticks) / hz / secs;
        if (cores < HOG_CORES) continue;
        s->looks = old->looks + 1;
        if (s->looks != HOG_LOOKS) continue;
        char *name = nice_name(p);
        if (g_hash_table_contains(told, name) || /* ignored, or this process was mentioned */
            !g_hash_table_add(told, g_strdup_printf("%d:%" G_GUINT64_FORMAT, p->pid, p->start))) {
            g_free(name);
            continue;
        }
        g_autofree char *took = duration(HOG_LOOKS * hog_poll);
        hog_alert(p, name, g_strdup_printf("%s is working hard", name),
                  g_strdup_printf("Using %.1f CPU cores for over %s", cores, took));
    }
    g_hash_table_unref(seen);
    seen = now;
}

/* Finds the app using most memory, counting its same-named child processes. */
static void check_memory(GArray *procs, int percent) {
    long page = sysconf(_SC_PAGESIZE);
    g_autoptr(GHashTable) by_pid = g_hash_table_new(NULL, NULL);
    g_autofree guint64 *sum = g_new0(guint64, procs->len + 1);
    for (guint i = 0; i < procs->len; i++) {
        Proc *p = &g_array_index(procs, Proc, i);
        g_hash_table_insert(by_pid, GINT_TO_POINTER(p->pid), p);
        char path[64];
        g_autofree char *statm = NULL;
        unsigned long rss, shared;
        g_snprintf(path, sizeof path, "/proc/%d/statm", p->pid);
        if (g_file_get_contents(path, &statm, NULL, NULL) &&
            sscanf(statm, "%*u %lu %lu", &rss, &shared) == 2)
            p->mem = rss > shared ? rss - shared : 0;
    }
    int best = -1;
    for (guint i = 0; i < procs->len; i++) {
        Proc *p = &g_array_index(procs, Proc, i), *top = p, *up;
        for (int hops = 0; hops < 64 && (up = g_hash_table_lookup(by_pid, GINT_TO_POINTER(top->ppid))) &&
                           !strcmp(up->comm, top->comm); hops++) top = up;
        int t = top - (Proc *)(void *)procs->data;
        sum[t] += p->mem * page;
        if (best < 0 || sum[t] > sum[best]) best = t;
    }
    if (best < 0) return;
    Proc *p = &g_array_index(procs, Proc, best);
    char *name = nice_name(p);
    if (g_hash_table_contains(told, name)) { g_free(name); return; }
    g_autofree char *size = g_format_size(sum[best]);
    hog_alert(p, name, g_strdup_printf("Memory is low, %d%% left", percent),
              g_strdup_printf("%s is using the most, %s", name, size));
}

static gboolean look(gpointer u) {
    (void)u;
    g_autofree char *stat = NULL, *mem = NULL;
    unsigned long long us, ni, sy, irq, sirq, total = 0, avail = 0;
    if (!g_file_get_contents("/proc/stat", &stat, NULL, NULL) ||
        sscanf(stat, "cpu %llu %llu %llu %*u %*u %llu %llu", &us, &ni, &sy, &irq, &sirq) != 5 ||
        !g_file_get_contents("/proc/meminfo", &mem, NULL, NULL)) return G_SOURCE_CONTINUE;
    char *m = strstr(mem, "MemAvailable:");
    sscanf(mem, "MemTotal: %llu", &total);
    if (m) sscanf(m, "MemAvailable: %llu", &avail);

    guint64 busy = us + ni + sy + irq + sirq;
    gint64 t = g_get_monotonic_time();
    double secs = (t - looked_at) / 1e6;
    gboolean cpu = busy_before &&
                   (busy - busy_before) / (double)sysconf(_SC_CLK_TCK) / secs >= HOG_CORES;
    gboolean hot = busy_before && (busy - busy_before) / (double)sysconf(_SC_CLK_TCK) / secs >
                                  0.6 * g_get_num_processors();
    if (hot != sweating) { sweating = hot; redraw(); }
    busy_before = busy;
    looked_at = t;

    int percent = total && m ? avail * 100 / total : 100;
    gboolean low = percent < low_mem && !mem_told;
    if (percent >= low_mem + 5) mem_told = FALSE;
    if (!cpu) g_hash_table_remove_all(seen);
    if (!cpu && !low) return G_SOURCE_CONTINUE; /* the usual case: two small reads */

    g_autoptr(GArray) procs = g_array_new(FALSE, FALSE, sizeof(Proc));
    GDir *d = g_dir_open("/proc", 0, NULL);
    for (const char *n; d && (n = g_dir_read_name(d));) {
        Proc p;
        if (g_ascii_isdigit(*n) && read_proc(atoi(n), &p) &&
            (!hog_only || !strcmp(hog_only, p.comm))) g_array_append_val(procs, p);
    }
    if (d) g_dir_close(d);
    if (cpu) check_cpu(procs, secs);
    if (low) { mem_told = TRUE; check_memory(procs, percent); }
    return G_SOURCE_CONTINUE;
}

static void hogs_init(void) {
    const char *e;
    if ((e = g_getenv("HOVERPILL_TEST_POLL"))) hog_poll = MAX(1, atoi(e));
    if ((e = g_getenv("HOVERPILL_TEST_LOW_MEM"))) low_mem = atoi(e);
    hog_only = g_getenv("HOVERPILL_TEST_ONLY");
    seen = g_hash_table_new_full(NULL, NULL, NULL, g_free);
    told = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
}

static void hogs_watch(gboolean on) {
    static guint id;
    cancel(&id);
    busy_before = 0;
    sweating = FALSE;
    g_hash_table_remove_all(seen);
    if (on) id = g_timeout_add_seconds(hog_poll, look, NULL);
}

/* A few words when it's new here, or when you type "tips". */
static void hello(int step) {
    static const struct { const char *title, *detail; } tips[] = {
        {"Hi! I live here now", "Hover over me for music, notes and copies"},
        {"Feed me", "Drop files or text on me and I'll keep them"},
        {"Tell me things", NULL},
        {"Play with me", "Throw me, or sit me on top of a window"},
        {"That's it", "The gear has hats, colours and off switches"}};
    Alert *a = g_new0(Alert, 1);
    a->kind = ALERT_HELLO;
    a->step = step;
    a->ms = 120000;
    a->title = g_strdup(tips[step].title);
    a->detail = tips[step].detail ? g_strdup(tips[step].detail)
              : opt[S_KEY] ? g_strdup_printf("%s, then 12*7, 25m or a note", spec[S_KEY].names[opt[S_KEY]])
                           : g_strdup("Click the note box: 12*7, 25m or a note");
    gboolean last = step == G_N_ELEMENTS(tips) - 1;
    a->btn[0] = last ? "Again" : "Skip";
    a->btn[1] = last ? "Done" : "Next";
    g_queue_push_head(&alerts, a);
    alert_next();
}

static void alert_button(int i) {
    Alert *a = alert;
    const char *b = a->btn[i];
    if (!strcmp(b, "Open")) {
        launch("xdg-open", a->path);
    } else if (!strcmp(b, "Folder")) {
        show_in_folder(a->path);
    } else if (!strcmp(b, "Ignore")) {
        g_hash_table_add(told, g_strdup(a->name)); /* until hoverpill restarts */
    } else if (!strcmp(b, "Break")) {
        focus_start(F_BREAK);
    } else if (!strcmp(b, "Focus")) {
        focus_start(F_WORK);
    } else if (!strcmp(b, "Next") || !strcmp(b, "Again")) {
        int step = *b == 'N' ? a->step + 1 : 0;
        cancel(&alert_id);
        alert_on = FALSE;
        hello(step);           /* straight on to it */
        alertness = 1;
        wobble(10);
        return;
    } else if (!strcmp(b, "Close")) {
        if (!a->confirm) { a->confirm = TRUE; return; } /* unsaved work may be lost */
        if (same_process(a->pid, a->start) && !kill(a->pid, SIGTERM))
            show_toast(g_strdup_printf("Asked %s to close", a->name), 2000);
    }
    alert_dismiss();
}

/* ---------- app volume ---------- */
static void app_free(gpointer p) {
    App *a = p;
    g_free(a->name);
    g_array_unref(a->ids);
    g_free(a);
}

/* Reads `pactl list sink-inputs`: one block per stream, merged here per app. */
static GPtrArray *parse_apps(const char *text) {
    GPtrArray *out = g_ptr_array_new_with_free_func(app_free);
    g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
    guint id = 0;
    int vol = 0;
    gboolean muted = FALSE, open = FALSE;
    for (int i = 0; lines[i]; i++) {
        char *l = g_strstrip(lines[i]), *pct;
        if (sscanf(l, "Sink Input #%u", &id) == 1) { open = TRUE; vol = 0; muted = FALSE; }
        else if (g_str_has_prefix(l, "Mute:")) muted = strstr(l, "yes") != NULL;
        else if (g_str_has_prefix(l, "Volume:") && (pct = strchr(l, '%'))) {
            while (pct > l && g_ascii_isdigit(pct[-1])) pct--;
            vol = atoi(pct);
        } else if (open && g_str_has_prefix(l, "application.name = \"")) {
            open = FALSE;
            char *v = l + strlen("application.name = \""), *end = strrchr(v, '"');
            if (end) *end = 0;
            g_autofree char *valid = g_utf8_make_valid(v, -1), *name = preview(valid);
            App *a = NULL;
            for (guint j = 0; j < out->len && !a; j++)
                if (!strcmp(((App *)out->pdata[j])->name, name)) a = out->pdata[j];
            if (!a) {
                if (out->len == MAX_ROWS) continue;
                a = g_new0(App, 1);
                a->name = g_steal_pointer(&name);
                a->ids = g_array_new(FALSE, FALSE, sizeof(guint));
                a->vol = vol;
                a->muted = muted;
                g_ptr_array_add(out, a);
            }
            g_array_append_val(a->ids, id);
        }
    }
    return out;
}

static void got_apps(GObject *src, GAsyncResult *res, gpointer gen) {
    g_autofree char *out = NULL;
    if (!g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, &out, NULL, NULL) || !out ||
        sliding >= 0 || app_vol_id || GPOINTER_TO_UINT(gen) != app_gen)
        return; /* older than a change made here */
    GPtrArray *fresh = parse_apps(out);
    g_ptr_array_unref(apps);
    apps = fresh;
    if (tab == TAB_SOUND) { retarget(); redraw(); }
}

static void apps_refresh(void) {
    if (sliding >= 0) return;
    g_autoptr(GSubprocessLauncher) l = g_subprocess_launcher_new(
        G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE);
    g_subprocess_launcher_setenv(l, "LC_ALL", "C", TRUE); /* we read its English output */
    g_autoptr(GSubprocess) sp =
        g_subprocess_launcher_spawn(l, NULL, "pactl", "list", "sink-inputs", NULL);
    if (sp) g_subprocess_communicate_utf8_async(sp, NULL, NULL, got_apps, GUINT_TO_POINTER(app_gen));
}

static void app_send(App *a, const char *cmd, const char *value) {
    app_gen++;
    for (guint i = 0; i < a->ids->len; i++) {
        g_autofree char *id = g_strdup_printf("%u", g_array_index(a->ids, guint, i));
        char *argv[] = {"pactl", (char *)cmd, id, (char *)value, NULL};
        g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL,
                      NULL, NULL, NULL);
    }
}

static gboolean app_flush(gpointer u) {
    (void)u;
    app_vol_id = 0;
    for (guint i = 0; i < apps->len; i++) {
        App *a = apps->pdata[i];
        if (g_strcmp0(a->name, app_dirty)) continue;
        g_autofree char *v = g_strdup_printf("%d%%", a->vol);
        app_send(a, "set-sink-input-volume", v);
    }
    return G_SOURCE_REMOVE;
}

static void app_volume(int row, int vol) {
    App *a = apps->pdata[row];
    vol = CLAMP(vol, 0, 100);
    if (vol == a->vol) return;
    a->vol = vol;
    if (app_vol_id && g_strcmp0(app_dirty, a->name)) { cancel(&app_vol_id); app_flush(NULL); }
    g_free(app_dirty);
    app_dirty = g_strdup(a->name);
    if (!app_vol_id) app_vol_id = g_timeout_add(50, app_flush, NULL);
    redraw();
}

static void slide_to(int wx) {
    double x, y, w, h;
    visible_rect(&x, &y, &w, &h);
    app_volume(sliding, round((wx - x - SLIDER_X) * 100 / SLIDER_W));
}

static void app_mute(int row) {
    App *a = apps->pdata[row];
    a->muted = !a->muted;
    app_send(a, "set-sink-input-mute", a->muted ? "1" : "0");
}

/* ---------- local servers ---------- */
static void port_free(gpointer p) {
    Port *q = p;
    g_free(q->name);
    g_free(q->where);
    g_free(q);
}

static int port_order(gconstpointer a, gconstpointer b) {
    const Port *p = *(Port *const *)a, *q = *(Port *const *)b;
    if (!p->pid != !q->pid) return !p->pid - !q->pid; /* your own first */
    return p->port - q->port;
}

static const char *service_name(int port) {
    static const struct { int port; const char *name; } known[] = {
        {80, "Web server"}, {443, "Web server"}, {3306, "MySQL"}, {5432, "PostgreSQL"},
        {5672, "RabbitMQ"}, {6379, "Redis"}, {9200, "Elasticsearch"}, {11211, "Memcached"},
        {11434, "Ollama"}, {27017, "MongoDB"}};
    for (guint i = 0; i < G_N_ELEMENTS(known); i++)
        if (known[i].port == port) return known[i].name;
    return port >= 1024 ? "Service" : NULL; /* ssh, printing, DNS: not interesting */
}

static void ports_refresh(void) {
    int low = 32768; /* ports from here up are handed out at random, for apps' private use */
    g_autofree char *range = NULL;
    if (g_file_get_contents("/proc/sys/net/ipv4/ip_local_port_range", &range, NULL, NULL))
        sscanf(range, "%d", &low);

    g_autoptr(GHashTable) mine = g_hash_table_new(NULL, NULL); /* socket inode -> port */
    g_autoptr(GHashTable) listed = g_hash_table_new(NULL, NULL);
    GPtrArray *out = g_ptr_array_new_with_free_func(port_free);
    const char *tables[] = {"/proc/net/tcp", "/proc/net/tcp6"};
    g_autoptr(GHashTable) others = g_hash_table_new(NULL, NULL);
    for (int t = 0; t < 2; t++) {
        g_autofree char *text = NULL;
        if (!g_file_get_contents(tables[t], &text, NULL, NULL)) continue;
        for (char *l = strchr(text, '\n'); l; l = strchr(l + 1, '\n')) {
            unsigned port, state, uid;
            unsigned long inode;
            if (sscanf(l + 1, " %*d: %*[0-9A-Fa-f]:%x %*s %x %*s %*s %*s %u %*d %lu", &port, &state,
                       &uid, &inode) != 4 || state != 0x0A || (int)port >= low) continue;
            if (uid == getuid()) g_hash_table_insert(mine, GSIZE_TO_POINTER(inode), GINT_TO_POINTER(port));
            else g_hash_table_add(others, GINT_TO_POINTER(port));
        }
    }

    GDir *d = g_hash_table_size(mine) ? g_dir_open("/proc", 0, NULL) : NULL;
    for (const char *n; d && (n = g_dir_read_name(d));) {
        if (!g_ascii_isdigit(*n)) continue;
        g_autofree char *fds = g_strdup_printf("/proc/%s/fd", n);
        GDir *f = g_dir_open(fds, 0, NULL); /* fails for other users' programs */
        for (const char *m; f && (m = g_dir_read_name(f));) {
            char path[96], link[64];
            unsigned long inode;
            g_snprintf(path, sizeof path, "%s/%s", fds, m);
            ssize_t len = readlink(path, link, sizeof link - 1);
            if (len <= 0) continue;
            link[len] = 0;
            if (sscanf(link, "socket:[%lu]", &inode) != 1) continue;
            int port = GPOINTER_TO_INT(g_hash_table_lookup(mine, GSIZE_TO_POINTER(inode)));
            Proc p;
            /* workers share their parent's socket; /proc is in pid order, so the parent wins */
            if (!port || g_hash_table_contains(listed, GINT_TO_POINTER(port)) ||
                !read_proc(atoi(n), &p) || (hog_only && strcmp(hog_only, p.comm)) || !closable(&p))
                continue;
            g_hash_table_add(listed, GINT_TO_POINTER(port));
            Port *q = g_new0(Port, 1);
            q->port = port;
            q->pid = p.pid;
            q->start = p.start;
            q->name = nice_name(&p);
            g_autofree char *cwd = g_strdup_printf("/proc/%d/cwd", p.pid);
            g_autofree char *dir = g_file_read_link(cwd, NULL);
            g_autofree char *base = dir ? g_path_get_basename(dir) : g_strdup("");
            q->where = g_utf8_make_valid(base, -1); /* usually the project's folder */
            g_ptr_array_add(out, q);
        }
        if (f) g_dir_close(f);
    }
    if (d) g_dir_close(d);

    GHashTableIter it;
    gpointer key;
    g_hash_table_iter_init(&it, others);
    while (!hog_only && g_hash_table_iter_next(&it, &key, NULL)) {
        int port = GPOINTER_TO_INT(key);
        const char *name = service_name(port);
        if (!name || g_hash_table_contains(listed, key)) continue;
        Port *q = g_new0(Port, 1);
        q->port = port;
        q->name = g_strdup(name);
        q->where = g_strdup("system service");
        g_ptr_array_add(out, q);
    }
    g_ptr_array_sort(out, port_order);
    if (out->len > MAX_ROWS) g_ptr_array_set_size(out, MAX_ROWS);
    g_ptr_array_unref(ports);
    ports = out;
    retarget();
    redraw();
}

static void port_stop(int row) {
    Port *p = ports->pdata[row];
    if (stop_pid != p->pid) { stop_pid = p->pid; return; } /* ask first */
    stop_pid = 0;
    if (same_process(p->pid, p->start) && !kill(p->pid, SIGTERM))
        show_toast(g_strdup_printf("Asked %s to stop", p->name), 1500);
}

static void tab_refresh(void) {
    if (tab == TAB_SOUND) apps_refresh();
    else if (tab == TAB_PORTS) ports_refresh();
}

/* ---------- focus timer ---------- */
static gboolean focus_tick(gpointer u) {
    (void)u;
    gint64 left = focus_end - g_get_monotonic_time();
    focus_id = 0;
    redraw();
    if (left > 0) { /* the border only moves about a pixel in this time */
        focus_id = g_timeout_add(CLAMP(left / 1000 + 5, 5, 5000), focus_tick, NULL);
        return G_SOURCE_REMOVE;
    }
    gboolean worked = phase == F_WORK;
    if (worked && focus_mins >= CAPE_MINS) cape_until = g_get_monotonic_time() + CAPE_TIME * G_USEC_PER_SEC;
    phase = F_OFF;
    guard_check();
    Alert *a = g_new0(Alert, 1);
    a->kind = ALERT_FOCUS;
    a->ms = 60000;
    a->party = worked;
    a->title = g_strdup(worked ? "Nice work, take a break" : "Break's over");
    a->detail = worked ? g_strdup_printf("%d minutes of focus done", focus_mins)
                       : g_strdup("Ready for another round?");
    a->btn[0] = "Stop";
    a->btn[1] = worked ? "Break" : "Focus";
    alert_push(a);
    return G_SOURCE_REMOVE;
}

static void focus_start(int what) {
    if (!focus_mins) focus_mins = opt[S_FOCUS];
    const char *test = g_getenv("HOVERPILL_TEST_FOCUS"); /* seconds */
    int secs = test ? atoi(test) : what == F_WORK ? focus_mins * 60 : focus_mins >= 50 ? 600 : 300;
    phase = what;
    focus_len = (gint64)MAX(1, secs) * G_USEC_PER_SEC; /* 36 minutes overflows an int */
    focus_end = g_get_monotonic_time() + focus_len;
    cancel(&focus_id);
    focus_tick(NULL);
    guard_check();
}

static void focus_toggle(void) {
    if (!phase) {
        focus_mins = opt[S_FOCUS];
        focus_start(F_WORK);
        show_toast(g_strdup_printf("Focusing for %d minutes", opt[S_FOCUS]), 2500);
        return;
    }
    cancel(&focus_id);
    phase = F_OFF;
    guard_check();
    show_toast(g_strdup("Focus stopped"), 1500);
}

/* ---------- focus guard ---------- */
static void distractions_load(void) {
    static const char *usual[] = {"youtube", "netflix", "instagram", "reddit", "twitter", "tiktok",
                                  "twitch", "facebook", "primevideo", "prime video", "hotstar", NULL};
    g_autofree char *path = config_path("distractions"), *text = NULL;
    if (distractions) return;
    if (g_file_get_contents(path, &text, NULL, NULL) && g_utf8_validate(text, -1, NULL))
        distractions = g_strsplit(g_strchomp(text), "\n", -1);
    else distractions = g_strdupv((char **)usual);
}

static void distraction_set(const char *word, gboolean on) {
    distractions_load();
    g_autoptr(GPtrArray) keep = g_ptr_array_new();
    for (int i = 0; distractions[i]; i++)
        if (*distractions[i] && strcmp(distractions[i], word)) g_ptr_array_add(keep, distractions[i]);
    if (on) g_ptr_array_add(keep, (char *)word);
    g_ptr_array_add(keep, NULL);
    GStrv fresh = g_strdupv((char **)keep->pdata);
    g_strfreev(distractions);
    distractions = fresh;
    g_autofree char *text = g_strjoinv("\n", distractions);
    save_file("distractions", text);
    guard_check();
}

/* The title and program name of the window in use, in lower case. Never stored. */
static char *active_text(void) {
    Atom type; int fmt; unsigned long n, left; unsigned char *d = NULL;
    g_autofree char *title = NULL;
    XClassHint ch = {0};
    if (!active_win) return g_strdup("");
    if (XGetWindowProperty(dpy, active_win, A_WMNAME, 0, 256, False, A_UTF8, &type, &fmt, &n, &left,
                           &d) == Success && d && n) title = g_utf8_make_valid((char *)d, n);
    if (d) XFree(d);
    if (!title) {
        char *old = NULL;
        if (XFetchName(dpy, active_win, &old) && old) title = g_utf8_make_valid(old, -1);
        if (old) XFree(old);
    }
    XGetClassHint(dpy, active_win, &ch);
    g_autofree char *cls = g_utf8_make_valid(ch.res_class ? ch.res_class : "", -1);
    if (ch.res_class) XFree(ch.res_class);
    if (ch.res_name) XFree(ch.res_name);
    g_autofree char *both = g_strconcat(title ? title : "", "\n", cls, NULL);
    return g_utf8_strdown(both, -1);
}

static void stomp(void) {
    if (!fun || hidden || expanded || alert_on || dragging || flying || homing || home_id) return;
    int mx, my, mw, mh;
    monitor_at(pill_cx, pill_y, &mx, &my, &mw, &mh);
    home_cx = pill_cx; home_cy = pill_y;
    huff = TRUE;
    fly(pill_cx < mx + mw / 2 ? 1300 : -1300, 0);
}

static gboolean guard_tick(gpointer u) {
    (void)u;
    int secs = (g_get_monotonic_time() - distracted_at) / G_USEC_PER_SEC;
    if (secs >= GLARE_AFTER && !glaring) {
        glaring = TRUE;
        check_fullscreen(); /* it comes out even over a fullscreen video */
        stir();
        wobble(14);
        int left = (focus_end - g_get_monotonic_time()) / G_USEC_PER_SEC;
        show_toast(g_strdup_printf("Hey! %d min of focus left", left / 60 + 1), 4000);
    } else if (secs >= STOMP_AFTER && (secs - STOMP_AFTER) % 30 == 0) {
        stomp();
    }
    return G_SOURCE_CONTINUE;
}

static void guard_check(void) {
    gboolean now = FALSE;
    if (phase == F_WORK && opt[S_GUARD]) {
        distractions_load();
        g_autofree char *text = active_text();
        for (int i = 0; distractions[i] && !now; i++)
            now = *distractions[i] && strstr(text, distractions[i]);
    }
    if (now == distracted) return;
    distracted = now;
    cancel(&guard_id);
    if (now) {
        distracted_at = g_get_monotonic_time();
        guard_id = g_timeout_add_seconds(1, guard_tick, NULL);
    } else if (glaring) {
        glaring = FALSE;
        check_fullscreen();
        if (phase == F_WORK) { mood_set(M_HAPPY, 3000); show_toast(g_strdup("Back to it. Good choice"), 2500); }
        redraw();
    }
}

/* ---------- guess the song ---------- */
static gboolean guess_tick(gpointer u) {
    (void)u;
    /* no rush while typing, and you can't guess what isn't playing */
    if ((editing && note_is_guess) || !cur || !cur->playing) return G_SOURCE_CONTINUE;
    redraw();
    if (--guess_left > 0) return G_SOURCE_CONTINUE;
    guess_id = 0;
    guess_end(FALSE);
    return G_SOURCE_REMOVE;
}

static void guess_start(void) {
    if (!cur) return;
    g_free(guess_title);
    guess_title = g_strdup(cur->title);
    guessing = TRUE;
    guess_left = opt[S_SECS];
    cancel(&guess_id);
    guess_id = g_timeout_add_seconds(1, guess_tick, NULL);
}

static void guess_stop(void) {
    cancel(&guess_id);
    guessing = FALSE;
    lyric_sync();              /* they had to keep quiet */
}

static void guess_secs(int secs) {
    opt[S_SECS] = CLAMP(secs, 5, 120);
    if (guessing) guess_left = opt[S_SECS];
    settings_save();
    redraw();
}

static void guess_end(gboolean right) {
    guess_stop();
    if (cur) { g_free(cur->asked); cur->asked = g_strdup(cur->title); }
    streak = right ? streak + 1 : 0;
    if (right) { mood_set(M_HAPPY, 4000); confetti(); }
    const char *title = cur ? cur->title : "";
    show_toast(!right ? g_strdup_printf("It was %s", title)
               : streak > 1 ? g_strdup_printf("Yes! %d in a row  ·  %s", streak, title)
                            : g_strdup_printf("Yes!  ·  %s", title), 4000);
    redraw();
}

/* ---------- media players (MPRIS) ---------- */
static void player_free(gpointer p) {
    Player *pl = p;
    g_free(pl->name); g_free(pl->owner); g_free(pl->title); g_free(pl->brief);
    g_free(pl->artist); g_free(pl->art); g_free(pl->label); g_free(pl->asked);
    g_free(pl);
}

static Player *find_player(const char *name, const char *owner) {
    for (guint i = 0; i < players->len; i++) {
        Player *p = players->pdata[i];
        if ((name && !strcmp(p->name, name)) || (owner && !g_strcmp0(p->owner, owner))) return p;
    }
    return NULL;
}

static void clear_art(void) {
    g_clear_pointer(&art_surf, cairo_surface_destroy);
    art_tint[0] = art_tint[1] = 0.09; art_tint[2] = 0.11;
    art_accent[0] = art_accent[1] = 0.85; art_accent[2] = 0.9;
    colours_apply();
}

static void set_art(GBytes *bytes) {
    g_autoptr(GInputStream) in = g_memory_input_stream_new_from_bytes(bytes);
    g_autoptr(GdkPixbuf) pb = gdk_pixbuf_new_from_stream_at_scale(in, -1, ART, TRUE, NULL, NULL);
    if (!pb) return;
    int pw = gdk_pixbuf_get_width(pb), ph = gdk_pixbuf_get_height(pb);
    int nc = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
    const guchar *px = gdk_pixbuf_read_pixels(pb);

    cairo_surface_t *full = cairo_image_surface_create(CAIRO_FORMAT_RGB24, pw, ph);
    guchar *dst = cairo_image_surface_get_data(full);
    int ds = cairo_image_surface_get_stride(full);
    double sum[3] = {0}, total = 0;
    for (int y = 0; y < ph; y++) {
        guint32 *row = (guint32 *)(dst + y * ds);
        for (int x = 0; x < pw; x++) {
            const guchar *p = px + y * rs + x * nc;
            row[x] = p[0] << 16 | p[1] << 8 | p[2];
            /* colourful pixels decide the tint */
            double weight = MAX(p[0], MAX(p[1], p[2])) - MIN(p[0], MIN(p[1], p[2])) + 4;
            for (int c = 0; c < 3; c++) sum[c] += p[c] * weight;
            total += weight;
        }
    }
    cairo_surface_mark_dirty(full);

    clear_art();
    art_surf = cairo_image_surface_create(CAIRO_FORMAT_RGB24, ART, ART);
    cairo_t *cr = cairo_create(art_surf);
    double s = MAX((double)ART / pw, (double)ART / ph); /* crop to a square */
    cairo_translate(cr, (ART - pw * s) / 2, (ART - ph * s) / 2);
    cairo_scale(cr, s, s);
    cairo_set_source_surface(cr, full, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(full);

    double peak = MAX(sum[0], MAX(sum[1], sum[2])) / total;
    for (int c = 0; c < 3 && peak > 1; c++) {
        double v = sum[c] / total / peak; /* hue at full brightness */
        art_tint[c] = 0.05 + 0.2 * v;         /* dark, so white text stays readable */
        art_accent[c] = 0.35 + 0.65 * v;
    }
    colours_apply();
    redraw();
}

static void art_done(GObject *src, GAsyncResult *res, gpointer url) {
    g_autoptr(GBytes) out = NULL;
    g_autofree char *for_url = url;
    GSubprocess *sp = G_SUBPROCESS(src);
    if (g_subprocess_communicate_finish(sp, res, &out, NULL, NULL) &&
        g_subprocess_get_successful(sp) && out && !g_strcmp0(for_url, art_url))
        set_art(out);
    g_clear_pointer(&out, g_bytes_unref);
    malloc_trim(0);
}

static void load_art(const char *url) {
    if (!g_strcmp0(url, art_url)) return;
    g_free(art_url);
    art_url = g_strdup(url);
    clear_art();
    if (!url) return;
    if (g_str_has_prefix(url, "file://")) {
        g_autofree char *path = g_filename_from_uri(url, NULL, NULL), *data = NULL;
        GStatBuf st;
        gsize len;
        if (path && !g_stat(path, &st) && S_ISREG(st.st_mode) && st.st_size < MAX_ART &&
            g_file_get_contents(path, &data, &len, NULL)) {
            g_autoptr(GBytes) b = g_bytes_new_take(g_steal_pointer(&data), len);
            set_art(b);
        }
        malloc_trim(0);
    } else if (g_str_has_prefix(url, "https://")) {
        /* curl lives for a moment; linking a TLS stack would cost memory forever */
        g_autoptr(GSubprocess) sp = g_subprocess_new(
            G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL, "curl",
            "-qsfgL", "--proto", "=https", "--proto-redir", "=https", "--max-time", "10",
            "--max-filesize", G_STRINGIFY(8388608), "--url", url, NULL);
        if (sp) g_subprocess_communicate_async(sp, NULL, NULL, art_done, g_strdup(url));
    }
}

static void got_position(GObject *src, GAsyncResult *res, gpointer from) {
    g_autoptr(GVariant) r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);
    if (!r || from != cur) return; /* switched since */
    g_autoptr(GVariant) v = NULL;
    g_variant_get(r, "(v)", &v);
    if (g_variant_is_of_type(v, G_VARIANT_TYPE_INT64)) position = g_variant_get_int64(v);
    redraw();
}

static gboolean tick(gpointer u) {
    if (cur)
        g_dbus_connection_call(bus, cur->name, MPRIS_PATH, PROPS, "Get",
                               g_variant_new("(ss)", MPRIS_PLAYER, "Position"),
                               G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000,
                               NULL, got_position, cur);
    if (u) tab_refresh();
    if (phase) redraw();
    return G_SOURCE_CONTINUE;
}

/* ---------- lyrics ---------- */
static void lyric_show(int at) {
    if (at == lyric_at) return;
    lyric_at = at;
    if (!expanded && !toast) redraw();
}

static gboolean lyric_due(gpointer u) {
    (void)u;
    lyric_id = 0;
    lyric_sync();
    return G_SOURCE_REMOVE;
}

/* Asking where the song is for each line costs next to nothing, and survives any skipping about. */
static void lyric_pos(GObject *src, GAsyncResult *res, gpointer from) {
    g_autoptr(GVariant) r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL), v = NULL;
    if (!r || from != cur || !singing() || hidden) return;
    g_variant_get(r, "(v)", &v);
    if (!g_variant_is_of_type(v, G_VARIANT_TYPE_INT64)) return;
    int now = g_variant_get_int64(v) / 1000 + 200, at = -1; /* a moment early reads better */
    while (at + 1 < (int)lyrics->len && g_array_index(lyrics, Line, at + 1).ms <= now) at++;
    lyric_show(at);
    cancel(&lyric_id);
    if (at + 1 < (int)lyrics->len)
        lyric_id = g_timeout_add(CLAMP(g_array_index(lyrics, Line, at + 1).ms - now + 20, 150, 30000), lyric_due, NULL);
}

static void lyric_sync(void) {
    if (!lyrics) return;       /* lyric_id may be about to fetch them */
    cancel(&lyric_id);
    if (!singing() || hidden) return;
    g_dbus_connection_call(bus, cur->name, MPRIS_PATH, PROPS, "Get",
                           g_variant_new("(ss)", MPRIS_PLAYER, "Position"), G_VARIANT_TYPE("(v)"),
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000, NULL, lyric_pos, cur);
}

static void lyrics_drop(void) {
    cancel(&lyric_id);
    g_clear_pointer(&lyrics, g_array_unref);
    g_clear_pointer(&lyric_track, g_free);
    lyric_at = -1;
}

static void lyrics_got(const char *json, const char *track) {
    if (g_strcmp0(track, lyric_track) || lyrics || !cur) return; /* on to another song */
    lyrics = lyrics_pick(json, cur->length / 1e6);
    lyric_sync();
    retarget();
}

static void lyrics_done(GObject *src, GAsyncResult *res, gpointer u) {
    g_autofree char *track = u, *json = NULL;
    GSubprocess *sp = G_SUBPROCESS(src);
    if (g_subprocess_communicate_utf8_finish(sp, res, &json, NULL, NULL) && json && g_subprocess_get_successful(sp))
        lyrics_got(json, track);
    g_clear_pointer(&json, g_free);
    malloc_trim(0);
}

static gboolean lyrics_fetch(gpointer u) {
    (void)u;
    lyric_id = 0;
    if (!cur) return G_SOURCE_REMOVE;
    const char *test = g_getenv("HOVERPILL_TEST_LYRICS");
    g_autofree char *json = NULL, *url = lyrics_url(cur->brief, cur->artist);
    if (test) {
        if (g_file_get_contents(test, &json, NULL, NULL)) lyrics_got(json, lyric_track);
        return G_SOURCE_REMOVE;
    }
    g_autoptr(GSubprocess) sp = g_subprocess_new(
        G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL, "curl", "-qsfg",
        "-A", "hoverpill", "--proto", "=https", "--max-time", "15", "--max-filesize", "4000000", "--url", url, NULL);
    if (sp) g_subprocess_communicate_utf8_async(sp, NULL, NULL, lyrics_done, g_strdup(lyric_track));
    return G_SOURCE_REMOVE;
}

static void lyrics_want(const char *track) {
    if (!opt[S_LYRICS] || !cur || (lyric_track && g_strcmp0(track, lyric_track))) lyrics_drop();
    if (!opt[S_LYRICS] || !cur || !cur->playing) { if (lyrics) lyric_sync(); return; }
    if (lyric_track) { lyric_sync(); return; }
    lyric_track = g_strdup(track);
    if (cur->length > 12 * 60 * (gint64)G_USEC_PER_SEC) return; /* not a song */
    lyric_id = g_timeout_add(1200, lyrics_fetch, NULL); /* not for songs you skip past */
}

static void lyrics_toggle(void) {
    g_autofree char *track = cur ? g_strconcat(cur->title, "\n", cur->artist, NULL) : NULL;
    lyrics_want(track);
}

static void choose_player(void) {
    Player *best = NULL;
    for (guint i = 0; i < players->len; i++) {
        Player *p = players->pdata[i];
        if (!listed(p)) continue;
        if (!best || p->playing > best->playing ||
            (p->playing == best->playing && p->stamp > best->stamp))
            best = p;
    }
    if (picked && listed(picked)) best = picked;
    static Player *before;     /* only compared, never read */
    gboolean switched = best != before;
    cur = before = best;
    load_art(cur ? cur->art : NULL);
    g_autofree char *track = cur ? g_strconcat(cur->title, "\n", cur->artist, NULL) : NULL;
    /* Browsers change the song in pieces: paused, the new title, then the artist, then playing.
     * So a title is hidden the moment it changes, but only announced once it plays. */
    static char *announced;
    if (switched || g_strcmp0(track, shown_track)) {
        position = 0;
        g_free(shown_track);
        shown_track = g_strdup(track);
        /* when only the artist changed, the guess goes on */
        if (!cur || !guessing || g_strcmp0(cur->title, guess_title)) {
            guess_stop();
            /* don't ask about something that was sitting there paused */
            if (cur && opt[S_GUESS] && (cur->playing || !switched) && g_strcmp0(cur->title, cur->asked))
                guess_start();
        }
    }
    if (cur && cur->playing && g_strcmp0(track, announced)) {
        g_free(announced);
        announced = g_strdup(track);
        bob_start();
        if (!guessing && !expanded)
            show_toast(cur->artist && *cur->artist
                           ? g_strdup_printf("%s  ·  %s", cur->brief, cur->artist)
                           : g_strdup(cur->brief), 3500);
    }
    Player *had = buddy;
    buddy = NULL;
    for (guint i = 0; cur && cur->playing && i < players->len && !buddy; i++) {
        Player *p = players->pdata[i];
        if (p != cur && p->playing && listed(p)) buddy = p;
    }
    if (buddy && !had) bob_start();
    lyrics_want(track);
    if (expanded) tick(NULL);
    retarget();
    redraw();
}

static void apply_props(Player *p, GVariant *dict) {
    const char *status;
    if (g_variant_lookup(dict, "PlaybackStatus", "&s", &status)) {
        gboolean now = !strcmp(status, "Playing");
        if (now && !p->playing) {
            p->stamp = ++stamp_counter;
            if (picked && picked != p && !picked->playing && !expanded) picked = NULL;
        }
        p->playing = now;
    }
    g_autoptr(GVariant) md = g_variant_lookup_value(dict, "Metadata", G_VARIANT_TYPE_VARDICT);
    if (!md) return;
    g_clear_pointer(&p->title, g_free);
    g_clear_pointer(&p->artist, g_free);
    g_clear_pointer(&p->art, g_free);
    p->length = 0;
    g_autofree char *title = NULL;
    g_clear_pointer(&p->brief, g_free);
    if (g_variant_lookup(md, "xesam:title", "s", &title)) {
        p->title = preview(title);
        p->brief = short_title(p->title);
    }
    g_auto(GStrv) artists = NULL;
    if (g_variant_lookup(md, "xesam:artist", "^as", &artists)) {
        g_autofree char *joined = g_strjoinv(", ", artists);
        p->artist = preview(joined);
    }
    g_variant_lookup(md, "mpris:artUrl", "s", &p->art);
    if (p->art && !*p->art) g_clear_pointer(&p->art, g_free);
    /* the spec says int64, Spotify has used uint64 */
    g_autoptr(GVariant) len = g_variant_lookup_value(md, "mpris:length", NULL);
    if (len && g_variant_is_of_type(len, G_VARIANT_TYPE_INT64)) p->length = g_variant_get_int64(len);
    else if (len && g_variant_is_of_type(len, G_VARIANT_TYPE_UINT64)) p->length = g_variant_get_uint64(len);
}

static void got_all(GObject *src, GAsyncResult *res, gpointer u) {
    g_autofree char *name = u;
    g_autoptr(GVariant) r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);
    Player *p = find_player(name, NULL);
    if (!r || !p) return;
    g_autoptr(GVariant) dict = g_variant_get_child_value(r, 0);
    apply_props(p, dict);
    choose_player();
}

/* "Brave" for org.mpris.MediaPlayer2.brave.instance4102, until the app gives a better name. */
static void player_label(Player *p, const char *name) {
    g_autofree char *base = g_strndup(name, strcspn(name, "."));
    *base = g_ascii_toupper(*base);
    g_clear_pointer(&p->label, g_free);
    char *label = g_strdup(base);
    for (int n = 2; ; n++) {   /* two copies of one app get a number */
        gboolean taken = FALSE;
        for (guint i = 0; i < players->len; i++)
            taken |= !g_strcmp0(((Player *)players->pdata[i])->label, label);
        if (!taken) break;
        g_free(label);
        label = g_strdup_printf("%s %d", base, n);
    }
    p->label = label;
    p->label_w = 0;
}

static void got_identity(GObject *src, GAsyncResult *res, gpointer u) {
    g_autofree char *name = u;
    g_autoptr(GVariant) r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);
    g_autoptr(GVariant) v = NULL;
    Player *p = find_player(name, NULL);
    if (!r || !p) return;
    g_variant_get(r, "(v)", &v);
    if (!g_variant_is_of_type(v, G_VARIANT_TYPE_STRING)) return;
    g_autofree char *id = preview(g_variant_get_string(v, NULL));
    if (*id) { player_label(p, id); redraw(); }
}

static void set_player_owner(const char *name, const char *owner) {
    if (!g_str_has_prefix(name, MPRIS ".") || !strcmp(name, MPRIS ".playerctld")) return;
    Player *p = find_player(name, NULL);
    if (!owner || !*owner) {
        if (!p) return;
        if (p == cur) cur = NULL;
        if (p == picked) picked = NULL;
        if (p == buddy) buddy = NULL;
        g_ptr_array_remove(players, p);
        choose_player();
        return;
    }
    if (!p) {
        p = g_new0(Player, 1);
        p->name = g_strdup(name);
        g_ptr_array_add(players, p);
        player_label(p, name + strlen(MPRIS "."));
        g_dbus_connection_call(bus, name, MPRIS_PATH, PROPS, "Get", g_variant_new("(ss)", MPRIS, "Identity"),
                               G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, NULL,
                               got_identity, g_strdup(name));
    }
    g_free(p->owner);
    p->owner = g_strdup(owner);
    g_dbus_connection_call(bus, name, MPRIS_PATH, PROPS, "GetAll",
                           g_variant_new("(s)", MPRIS_PLAYER), G_VARIANT_TYPE("(a{sv})"),
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, NULL, got_all, g_strdup(name));
}

static void on_name(GDBusConnection *c, const char *s, const char *o, const char *i,
                    const char *sig, GVariant *args, gpointer u) {
    (void)c; (void)s; (void)o; (void)i; (void)sig; (void)u;
    const char *name, *old, *new;
    g_variant_get(args, "(&s&s&s)", &name, &old, &new);
    set_player_owner(name, new);
}

static void on_props(GDBusConnection *c, const char *sender, const char *o, const char *i,
                     const char *sig, GVariant *args, gpointer u) {
    (void)c; (void)o; (void)i; (void)sig; (void)u;
    Player *p = find_player(NULL, sender);
    if (!p || !g_variant_is_of_type(args, G_VARIANT_TYPE("(sa{sv}as)"))) return;
    g_autoptr(GVariant) dict = g_variant_get_child_value(args, 1);
    apply_props(p, dict);
    choose_player();
}

static void on_seeked(GDBusConnection *c, const char *sender, const char *o, const char *i,
                      const char *sig, GVariant *args, gpointer u) {
    (void)c; (void)o; (void)i; (void)sig; (void)args; (void)u;
    if (cur && !g_strcmp0(cur->owner, sender)) lyric_sync();
}

static void call_player(const Player *p, const char *method) {
    if (p)
        g_dbus_connection_call(bus, p->name, MPRIS_PATH, MPRIS_PLAYER, method, NULL, NULL,
                               G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, NULL, NULL, NULL);
}

static void player_call(const char *method) { call_player(cur, method); }

static void players_init(void) {
    g_autoptr(GError) err = NULL;
    players = g_ptr_array_new_with_free_func(player_free);
    bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
    if (!bus) { g_warning("no session bus, music disabled: %s", err->message); return; }
    g_dbus_connection_signal_subscribe(bus, "org.freedesktop.DBus", "org.freedesktop.DBus",
        "NameOwnerChanged", "/org/freedesktop/DBus", MPRIS,
        G_DBUS_SIGNAL_FLAGS_MATCH_ARG0_NAMESPACE, on_name, NULL, NULL);
    g_dbus_connection_signal_subscribe(bus, NULL, PROPS, "PropertiesChanged", MPRIS_PATH,
        MPRIS_PLAYER, G_DBUS_SIGNAL_FLAGS_NONE, on_props, NULL, NULL);
    g_dbus_connection_signal_subscribe(bus, NULL, MPRIS_PLAYER, "Seeked", MPRIS_PATH, NULL,
        G_DBUS_SIGNAL_FLAGS_NONE, on_seeked, NULL, NULL);
    g_autoptr(GVariant) r = g_dbus_connection_call_sync(bus, "org.freedesktop.DBus",
        "/org/freedesktop/DBus", "org.freedesktop.DBus", "ListNames", NULL,
        G_VARIANT_TYPE("(as)"), G_DBUS_CALL_FLAGS_NONE, 3000, NULL, NULL);
    if (!r) return;
    g_autofree const char **names = NULL;
    g_variant_get(r, "(^a&s)", &names);
    for (int i = 0; names[i]; i++) {
        if (!g_str_has_prefix(names[i], MPRIS ".")) continue;
        g_autoptr(GVariant) o = g_dbus_connection_call_sync(bus, "org.freedesktop.DBus",
            "/org/freedesktop/DBus", "org.freedesktop.DBus", "GetNameOwner",
            g_variant_new("(s)", names[i]), G_VARIANT_TYPE("(s)"), G_DBUS_CALL_FLAGS_NONE,
            3000, NULL, NULL);
        const char *owner;
        if (o) { g_variant_get(o, "(&s)", &owner); set_player_owner(names[i], owner); }
    }
}

/* ---------- system volume ---------- */
static int volume_get(void) { /* percent, or -1 */
    g_autofree char *out = NULL;
    char *get[] = {"pactl", "get-sink-volume", "@DEFAULT_SINK@", NULL};
    if (!g_spawn_sync(NULL, get, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL,
                      NULL, &out, NULL, NULL, NULL) || !out) return -1;
    char *pct = strchr(out, '%');
    if (!pct) return -1;
    while (pct > out && g_ascii_isdigit(pct[-1])) pct--;
    return atoi(pct);
}

static int volume_put(int v) {
    g_autofree char *arg = g_strdup_printf("%d%%", v);
    char *set[] = {"pactl", "set-sink-volume", "@DEFAULT_SINK@", arg, NULL};
    g_spawn_async(NULL, set, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
    return v;
}

static void sleep_cancel(void) {
    cancel(&sleep_id);
    sleep_end = 0;
    if (fade_step) volume_put(fade_from);
    fade_step = 0;
}

static gboolean volume_flush(gpointer u) {
    (void)u;
    vol_id = 0;
    int steps = vol_steps;
    vol_steps = 0;
    gboolean fading = fade_step;
    if (fading) sleep_cancel(); /* you're awake after all */
    int now = fading ? fade_from : volume_get(), v = now + steps * 5;
    if (now < 0) return G_SOURCE_REMOVE;
    v = steps > 0 ? MIN(v, MAX(now, 100)) : MAX(v, 0); /* never boosts past 100% */
    show_toast(g_strdup_printf("Volume %d%%", volume_put(v)), 1200);
    return G_SOURCE_REMOVE;
}

/* ---------- music sleep timer ---------- */
static gboolean fade(gpointer u) { /* quieter and quieter, pause, then the old volume for tomorrow */
    (void)u;
    fade_step++;
    if (fade_step <= FADE_STEPS) volume_put(fade_from * (FADE_STEPS - fade_step) / FADE_STEPS);
    if (fade_step == FADE_STEPS)
        for (guint i = 0; i < players->len; i++)
            if (((Player *)players->pdata[i])->playing) call_player(players->pdata[i], "Pause");
    if (fade_step <= FADE_STEPS + 1) return G_SOURCE_CONTINUE;
    sleep_id = 0;
    sleep_cancel();
    return G_SOURCE_REMOVE;
}

static gboolean sleep_due(gpointer u) {
    (void)u;
    sleep_id = 0;
    sleep_end = 0;
    gboolean any = FALSE;
    for (guint i = 0; i < players->len; i++) any |= ((Player *)players->pdata[i])->playing;
    fade_from = any ? volume_get() : -1;
    if (fade_from < 0) { if (any) player_call("Pause"); return G_SOURCE_REMOVE; }
    show_toast(g_strdup("Good night"), 4000);
    sleep_id = g_timeout_add(700, fade, NULL);
    return G_SOURCE_REMOVE;
}

static void sleep_start(int mins) {
    const char *test = g_getenv("HOVERPILL_TEST_SLEEP"); /* seconds */
    int secs = test ? atoi(test) : mins * 60;
    sleep_cancel();
    sleep_end = g_get_monotonic_time() + secs * G_USEC_PER_SEC;
    sleep_id = g_timeout_add_seconds(secs, sleep_due, NULL);
}

/* ---------- clipboard ---------- */
static int index_of(GPtrArray *a, const char *s) {
    for (guint i = 0; i < a->len; i++)
        if (!strcmp(a->pdata[i], s)) return i;
    return -1;
}

static void hist_add(const char *s) {
    if (!opt[S_CLIP]) return;
    int i = index_of(hist, s);
    if (i >= 0) g_ptr_array_remove_index(hist, i);
    g_ptr_array_insert(hist, 0, g_strdup(s));
    if (hist->len > KEEP_HIST) g_ptr_array_set_size(hist, KEEP_HIST);
    found_n = 0;               /* the rows just moved */
    found_sel = -1;
}

static void pins_load(void) {
    g_autofree char *path = config_path("pins"), *s = NULL;
    if (!g_file_get_contents(path, &s, NULL, NULL)) return;
    g_auto(GStrv) lines = g_strsplit(s, "\n", -1);
    for (int i = 0; lines[i] && pins->len < MAX_PINS; i++) {
        if (!*lines[i]) continue;
        char *t = g_strcompress(lines[i]);
        if (g_utf8_validate(t, -1, NULL)) g_ptr_array_add(pins, t);
        else g_free(t);
    }
}

static void pins_save(void) { /* one snippet per line, backslash-escaped */
    GString *out = g_string_new(NULL);
    for (guint i = 0; i < pins->len; i++) {
        g_autofree char *e = g_strescape(pins->pdata[i], NULL);
        g_string_append_printf(out, "%s\n", e);
    }
    save_file("pins", out->str);
    g_string_free(out, TRUE);
}

static void toggle_pin(int row) {
    g_autofree char *s = g_strdup(row_text(row));
    row = row_at(row);
    if (row < (int)pins->len) {
        g_ptr_array_remove_index(pins, row);
        hist_add(s);
    } else if (pins->len >= MAX_PINS) {
        show_toast(g_strdup_printf("Only %d pins fit, unpin one first", MAX_PINS), 2000);
        return;
    } else {
        g_ptr_array_remove_index(hist, row - pins->len);
        g_ptr_array_add(pins, g_strdup(s));
    }
    pins_save();
    retarget();
}

/* ---------- paste in order ---------- */
static void queue_end(void) {
    cancel(&queue_id);
    g_clear_pointer(&queue, g_ptr_array_unref);
}

static void queue_load(void) {
    const char *s = queue->pdata[queue_at];
    g_autofree char *p = preview(s);
    g_free(owned_text);
    owned_text = g_strdup(s);
    XSetSelectionOwner(dpy, A_CLIPBOARD, win, CurrentTime);
    queue_owned = g_get_monotonic_time();
    show_toast(g_strdup_printf("Paste %u of %u  ·  %s", queue_at + 1, queue->len, p), 4000);
}

static gboolean queue_next(gpointer u) { /* a moment after a paste, as apps may ask more than once */
    (void)u;
    queue_id = 0;
    if (++queue_at < queue->len) { queue_load(); return G_SOURCE_REMOVE; }
    queue_end();
    show_toast(g_strdup("That was the last one"), 2000);
    return G_SOURCE_REMOVE;
}

static void queue_start(int n) { /* the last n copies, in the order you copied them */
    queue = g_ptr_array_new_with_free_func(g_free);
    for (int i = MIN(n, (int)hist->len) - 1; i >= 0; i--) g_ptr_array_add(queue, g_strdup(hist->pdata[i]));
    queue_at = 0;
    queue_load();
}

static void copy_text(const char *s, Time t) {
    queue_end();
    g_free(owned_text);
    owned_text = g_strdup(s);
    XSetSelectionOwner(dpy, A_CLIPBOARD, win, t);
    if (XGetSelectionOwner(dpy, A_CLIPBOARD) == win) show_toast(g_strdup("Copied"), 1200);
}

static Item *out;              /* being dragged off the shelf */

static int item_types(const Item *it, Atom *t) {
    if (it->uris) { t[0] = A_URIS; return 1; }
    t[0] = A_UTF8; t[1] = A_TEXT_UTF8; t[2] = A_PLAIN;
    return 3;
}

static void serve_selection(XSelectionRequestEvent *r) {
    XSelectionEvent e = {.type = SelectionNotify, .requestor = r->requestor,
                         .selection = r->selection, .target = r->target,
                         .property = None, .time = r->time};
    Atom prop = r->property ? r->property : r->target, types[4] = {A_TARGETS};
    int n = 1;
    const char *text = owned_text;
    if (r->selection == D_SELECTION) {
        text = out ? out->data : NULL;
        n += out ? item_types(out, types + 1) : 0;
    } else {
        types[n++] = A_UTF8;
        types[n++] = A_TEXT_UTF8;
    }
    for (int i = 0; text && i < n; i++) {
        if (r->target != types[i]) continue;
        if (i == 0) XChangeProperty(dpy, r->requestor, prop, XA_ATOM, 32, PropModeReplace,
                                    (unsigned char *)types, n);
        else XChangeProperty(dpy, r->requestor, prop, r->target, 8, PropModeReplace,
                             (unsigned char *)text, strlen(text));
        e.property = prop;
        if (i && queue && !queue_id && r->selection == A_CLIPBOARD &&
            g_get_monotonic_time() - queue_owned > PASTE_GRACE * 1000)
            queue_id = g_timeout_add(250, queue_next, NULL);
    }
    XSendEvent(dpy, r->requestor, False, 0, (XEvent *)&e);
}

static void drop_received(XSelectionEvent *e);

static void receive_selection(XSelectionEvent *e) {
    if (e->selection == D_SELECTION) { drop_received(e); return; }
    if (e->property == None) return;
    gboolean paste = e->property == A_NOTE;
    Atom type; int fmt; unsigned long n, left; unsigned char *d = NULL;
    if (XGetWindowProperty(dpy, win, e->property, 0, MAX_CLIP / 4, False, AnyPropertyType, &type,
                           &fmt, &n, &left, &d) != Success || !d) return;
    if (paste) {
        XDeleteProperty(dpy, win, A_NOTE);
        if (editing && type == A_UTF8 && fmt == 8 && g_utf8_validate((char *)d, n, NULL)) {
            g_autofree char *p = g_strdup((char *)d);
            note_append(g_strdelimit(p, "\n\r\t", ' '));
            box_update();
            redraw();
        }
    } else if (e->target == A_TARGETS && type == XA_ATOM && fmt == 32) {
        gboolean text = FALSE, secret = FALSE;
        for (unsigned long i = 0; i < n; i++) {
            Atom a = ((Atom *)d)[i];
            text |= a == A_UTF8;
            secret |= a == A_PWHINT; /* set by password managers */
        }
        XDeleteProperty(dpy, win, A_PROP);
        if (text && !secret) XConvertSelection(dpy, A_CLIPBOARD, A_UTF8, A_PROP, win, e->time);
    } else if (e->target == A_UTF8 && type == A_UTF8 && fmt == 8) {
        XDeleteProperty(dpy, win, A_PROP);
        g_autofree char *p = NULL;
        /* skip huge, invalid or blank copies */
        if (!left && n && g_utf8_validate((char *)d, n, NULL) && *(p = preview((char *)d)) &&
            index_of(pins, (char *)d) < 0 && index_of(hist, (char *)d) != 0) {
            hist_add((char *)d);
            mood_set(M_HAPPY, 1600);
            show_toast(g_strdup_printf("Copied  ·  %s", p), 1600);
            redraw();
        }
    }
    XFree(d);
}

/* ---------- mouse ---------- */
static gboolean do_expand(gpointer u) {
    (void)u;
    hover_id = 0;
    if (over_friend(mouse_x, mouse_y)) return G_SOURCE_REMOVE; /* it has a click of its own */
    if (alert_on || dragging || flying || homing || g_get_monotonic_time() < huff_until)
        return G_SOURCE_REMOVE;
    expanded = TRUE;
    tick(GINT_TO_POINTER(1));
    if (!tick_id) tick_id = g_timeout_add_seconds(1, tick, GINT_TO_POINTER(1));
    retarget();
    return G_SOURCE_REMOVE;
}
static gboolean do_collapse(gpointer u) {
    (void)u;
    hover_id = 0;
    expanded = FALSE;
    if (tab == TAB_QR) qr_close();
    cancel(&tick_id);
    retarget();
    alert_next();
    return G_SOURCE_REMOVE;
}
static void hover(gboolean in) {
    inside = in;
    cancel(&hover_id);
    if (alert_on) alert_timer(); /* stays up while the mouse is on it */
    else if (in != expanded && !editing && !(expanded && tab == TAB_QR))
        hover_id = g_timeout_add(in ? EXPAND_DELAY : COLLAPSE_DELAY, in ? do_expand : do_collapse, NULL);
    redraw();
}

/* ---------- quick note ---------- */
static void pointer_check(void) {
    Window r, c; int rx, ry, wx, wy; unsigned m;
    XQueryPointer(dpy, win, &r, &c, &rx, &ry, &wx, &wy, &m);
    wx /= scale; wy /= scale;
    mouse_x = wx; mouse_y = wy;
    double x, y, w, h;
    visible_rect(&x, &y, &w, &h);
    gboolean in = wx >= x && wx < x + w && wy >= y && wy < y + h;
    if (in != inside || !in) hover(in);
    redraw();
}

static void note_stop(void) { /* keeps the draft */
    if (!editing) return;
    editing = FALSE;
    if (note_is_guess) { g_string_assign(note, stash ? stash : ""); g_clear_pointer(&stash, g_free); }
    note_is_guess = FALSE;
    g_clear_pointer(&programs, g_ptr_array_unref);
    box_set(B_NOTE, NULL, NULL);
    found_n = 0;
    found_sel = -1;
    malloc_trim(0);
    cancel(&note_id);
    XUngrabKeyboard(dpy, CurrentTime);
    XUngrabPointer(dpy, CurrentTime);
    if (xic) XDestroyIC(xic);
    if (xim) XCloseIM(xim);
    xic = NULL; xim = NULL;
    pointer_check();
}
static gboolean note_idle(gpointer u) {
    (void)u;
    note_id = 0;
    note_stop();
    return G_SOURCE_REMOVE;
}
/* A held keyboard would also stop the screen from locking, so never hold it long. */
static void note_touch(void) {
    cancel(&note_id);
    note_id = g_timeout_add_seconds(NOTE_IDLE, note_idle, NULL);
}

static void program_free(gpointer p) {
    Program *q = p;
    g_free(q->name); g_free(q->low); g_free(q->path);
    g_free(q);
}

/* Reads the apps menu when you start typing; forgotten again when you stop. */
static void programs_load(void) {
    g_autoptr(GPtrArray) dirs = g_ptr_array_new_with_free_func(g_free);
    g_autoptr(GHashTable) ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    g_ptr_array_add(dirs, g_build_filename(g_get_user_data_dir(), "applications", NULL));
    for (const char *const *d = g_get_system_data_dirs(); *d; d++)
        g_ptr_array_add(dirs, g_build_filename(*d, "applications", NULL));
    programs = g_ptr_array_new_with_free_func(program_free);
    for (guint i = 0; i < dirs->len; i++) {
        GDir *d = g_dir_open(dirs->pdata[i], 0, NULL);
        for (const char *n; d && (n = g_dir_read_name(d));) {
            if (!g_str_has_suffix(n, ".desktop") || !g_hash_table_add(ids, g_strdup(n))) continue;
            g_autofree char *path = g_build_filename(dirs->pdata[i], n, NULL);
            g_autoptr(GKeyFile) kf = g_key_file_new();
            if (!g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL) ||
                g_key_file_get_boolean(kf, "Desktop Entry", "NoDisplay", NULL) ||
                g_key_file_get_boolean(kf, "Desktop Entry", "Hidden", NULL)) continue;
            char *name = g_key_file_get_string(kf, "Desktop Entry", "Name", NULL);
            if (!name) continue;
            Program *p = g_new0(Program, 1);
            p->name = name;
            p->low = g_utf8_casefold(name, -1);
            p->path = g_steal_pointer(&path);
            g_ptr_array_add(programs, p);
        }
        if (d) g_dir_close(d);
    }
}

/* The whole text has to match the start of the app's name, or of a word in it. */
static Program *program_find(const char *text) {
    g_autofree char *low = g_utf8_casefold(text, -1);
    Program *best = NULL;
    int best_score = 0;
    if (g_utf8_strlen(low, -1) < 2) return NULL;
    for (guint i = 0; programs && i < programs->len; i++) {
        Program *p = programs->pdata[i];
        char *at = strstr(p->low, low);
        int score = !strcmp(p->low, low) ? 3 : at == p->low ? 2 : 0;
        for (; at && !score; at = strstr(at + 1, low)) score = at[-1] == ' ';
        if (score > best_score || (score && score == best_score && strlen(p->low) < strlen(best->low))) {
            best = p;
            best_score = score;
        }
    }
    return best;
}

static void box_set(int kind, char *label, const char *arg) { /* takes label */
    g_free(box_label);
    g_free(box_arg);
    box = kind;
    box_label = label;
    box_arg = g_strdup(arg);
}

static gboolean note_birthday(const char *s, gboolean save);

/* Copies and pins that contain what you've typed. */
static void found_update(void) {
    found_n = 0;
    found_sel = -1;
    g_autofree char *t = g_strstrip(g_strdup(note->str)), *want = g_utf8_casefold(t, -1);
    if (!editing || note_is_guess || tab != TAB_CLIP || g_utf8_strlen(want, -1) < 2) return;
    int total = pins->len + hist->len, most = MIN(all_rows(), MAX_ROWS);
    for (int i = 0; i < total && found_n < most; i++) {
        const char *s = i < (int)pins->len ? pins->pdata[i] : hist->pdata[i - pins->len];
        g_autofree char *low = g_utf8_casefold(s, -1);
        if (strstr(low, want)) found[found_n++] = i;
    }
}

static void found_copy(int row, Time t) {
    g_autofree char *s = g_strdup(row_text(row));
    g_string_truncate(note, 0);
    note_stop();
    copy_text(s, t);
}

/* "25m", "25 min", "1h"; plain numbers are minutes if bare is set. 0 if it's none of these. */
static int minutes_in(const char *low, gboolean bare) {
    char unit[8] = "", *end;
    long n = strtol(low, &end, 10);
    if (end == low || n <= 0 || n > 600) return 0;
    while (*end == ' ') end++;
    if (bare && !*end) return n;
    if (sscanf(end, "%7[a-z]", unit) != 1 || end[strlen(unit)]) return 0;
    gboolean hours = !strcmp(unit, "h") || !strcmp(unit, "hr") || !strcmp(unit, "hour") || !strcmp(unit, "hours");
    gboolean mins = !strcmp(unit, "m") || !strcmp(unit, "min") || !strcmp(unit, "mins") || !strcmp(unit, "minutes");
    n *= hours ? 60 : 1;
    return (hours || mins) && n <= 600 ? n : 0;
}

static void box_update(void) {
    found_update();
    g_autofree char *t = g_strstrip(g_strdup(note->str)), *low = g_utf8_strdown(t, -1);
    Program *p;
    if (!*t) { box_set(B_NOTE, NULL, NULL); return; }
    if (g_str_has_prefix(low, "note ")) { box_set(B_NOTE, g_strdup("save note"), NULL); return; }
    if (note_birthday(t, FALSE)) { box_set(B_BIRTHDAY, g_strdup("remember your birthday"), NULL); return; }
    if (calc(t, &box_value)) {
        char num[40];
        g_ascii_formatd(num, sizeof num, "%.12g", box_value);
        box_set(B_CALC, g_strdup_printf("copy %s", num), num);
        return;
    }
    int mins = minutes_in(low, FALSE);
    if (mins) {
        box_value = mins;
        box_set(B_TIMER, g_strdup_printf("focus for %d minutes", mins), NULL);
        return;
    }
    if (!strcmp(low, "tips") || !strcmp(low, "help")) { box_set(B_HELP, g_strdup("show the tips"), NULL); return; }
    if (!strcmp(low, "sleep off") || !strcmp(low, "paste off")) {
        box_value = 0;
        box_set(*low == 's' ? B_SLEEP : B_PASTE, g_strdup(*low == 's' ? "cancel the sleep timer" : "stop pasting in order"), NULL);
        return;
    }
    if (!strcmp(low, "sleep") && sleep_end) {
        box_value = -1;
        box_set(B_SLEEP, g_strdup_printf("music stops in %d min", (int)((sleep_end - g_get_monotonic_time()) / 60000000) + 1), NULL);
        return;
    }
    if (g_str_has_prefix(low, "sleep ") && (mins = minutes_in(low + 6, TRUE))) {
        box_value = mins;
        box_set(B_SLEEP, g_strdup_printf("stop the music in %d min", mins), NULL);
        return;
    }
    if (g_str_has_prefix(low, "paste ") && strspn(low + 6, "0123456789") == strlen(low + 6) &&
        (box_value = MIN(atoi(low + 6), (int)hist->len)) >= 2) {
        box_set(B_PASTE, g_strdup_printf("paste the last %d in order", (int)box_value), NULL);
        return;
    }
    gboolean un = g_str_has_prefix(low, "unblock ");
    if (un || g_str_has_prefix(low, "block ")) {
        const char *word = low + (un ? 8 : 6);
        if (strlen(word) >= 3 && !strchr(word, ' ')) {
            box_set(un ? B_UNBLOCK : B_BLOCK, g_strdup_printf(un ? "allow %s while focusing"
                    : "guard against %s", word), word);
            return;
        }
    }
    if ((p = program_find(t))) { box_set(B_APP, g_strdup_printf("open %s", p->name), p->path); return; }
    box_set(B_NOTE, g_strdup("save note"), NULL);
}

static void box_run(void) {
    if (box == B_BIRTHDAY) note_birthday(note->str, TRUE);
    if (box == B_CALC) {
        copy_text(box_arg, CurrentTime);
        show_toast(g_strdup_printf("%s copied", box_arg), 3000);
    }
    if (box == B_TIMER) {
        focus_mins = box_value;
        focus_start(F_WORK);
        show_toast(g_strdup_printf("Focusing for %d minutes", focus_mins), 2500);
    }
    if (box == B_SLEEP && box_value >= 0) {
        if (box_value) sleep_start(box_value);
        else sleep_cancel();
        show_toast(box_value ? g_strdup_printf("Music stops in %d min", (int)box_value) : g_strdup("The music plays on"), 2500);
    }
    if (box == B_HELP) hello(0); /* once the panel closes */
    if (box == B_PASTE) {
        queue_end();
        if (box_value) queue_start(box_value);
        else show_toast(g_strdup("Back to normal pasting"), 2000);
    }
    if (box == B_BLOCK || box == B_UNBLOCK) {
        distraction_set(box_arg, box == B_BLOCK);
        show_toast(g_strdup_printf(box == B_BLOCK ? "I'll watch out for %s" : "%s is fine now", box_arg), 2500);
    }
    if (box == B_APP) {
        char *argv[] = {"gio", "launch", box_arg, NULL};
        g_spawn_async(g_get_home_dir(), argv, child_env, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
                      G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
        show_toast(g_strdup_printf("O%s", box_label + 1), 2000);
    }
    g_string_truncate(note, 0);
}

static void note_start(Time t);
static guint grab_id;
static int grab_tries;
static gboolean grab_again(gpointer u) {
    (void)u;
    grab_id = 0;
    if (expanded && !hidden) note_start(CurrentTime);
    else grab_tries = 0;
    redraw();
    return G_SOURCE_REMOVE;
}

static void note_start(Time t) {
    if (editing) return;
    /* The pill never takes window focus, so borrow the keyboard while typing. */
    if (XGrabKeyboard(dpy, win, False, GrabModeAsync, GrabModeAsync, t) != GrabSuccess) {
        if (grab_tries++ < 20) { /* a menu or pop-up has it; that is usually over in a moment */
            if (!grab_id) grab_id = g_timeout_add(60, grab_again, NULL);
            return;
        }
        grab_tries = 0;
        show_toast(g_strdup("Can't type right now, try again"), 2000);
        pointer_check(); /* closes the panel if the mouse isn't on it */
        return;
    }
    grab_tries = 0;
    cancel(&grab_id);
    XGrabPointer(dpy, win, True, ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
                 EnterWindowMask | LeaveWindowMask, GrabModeAsync, GrabModeAsync, None, None, t);
    xim = XOpenIM(dpy, NULL, NULL, NULL);
    if (xim) xic = XCreateIC(xim, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
                             XNClientWindow, win, XNFocusWindow, win, NULL);
    if (xic) XSetICFocus(xic);
    editing = TRUE;
    note_is_guess = guessing;
    if (guessing) { g_free(stash); stash = g_strdup(note->str); g_string_truncate(note, 0); }
    if (!note_is_guess) programs_load();
    box_update();
    note_touch();
}

static void note_append(const char *s) {
    for (; *s; s = g_utf8_next_char(s)) {
        gunichar c = g_utf8_get_char(s);
        if (note->len + 6 > NOTE_MAX) return;
        if (!g_unichar_iscntrl(c)) g_string_append_unichar(note, c);
    }
}

/* "birthday 14 march" or "birthday march 14" in the note box */
static gboolean note_birthday(const char *s, gboolean save) {
    static const char *months[] = {"jan", "feb", "mar", "apr", "may", "jun",
                                   "jul", "aug", "sep", "oct", "nov", "dec"};
    g_autofree char *low = g_ascii_strdown(s, -1);
    g_auto(GStrv) w = g_strsplit(low, " ", -1);
    if (g_strv_length(w) != 3 || strcmp(w[0], "birthday")) return FALSE;
    int day = 0, month = 0;
    for (int i = 1; i < 3; i++) {
        if (g_ascii_isdigit(*w[i])) day = atoi(w[i]);
        else for (int m = 0; m < 12; m++) if (g_str_has_prefix(w[i], months[m])) month = m + 1;
    }
    if (day < 1 || day > 31 || !month) return FALSE;
    if (!save) return TRUE;
    opt[S_BIRTHDAY] = month * 100 + day;
    settings_save();
    show_toast(g_strdup("I'll wear my party hat that day"), 2500);
    return TRUE;
}

static void note_save(void) {
    if (found_n && found_sel >= 0) { found_copy(found_sel, CurrentTime); return; }
    g_strstrip(note->str);
    note->len = strlen(note->str);
    if (note_is_guess) {
        if (guessing && note->len && !(cur && guess_right(note->str, cur->title, cur->brief, cur->artist))) {
            g_string_truncate(note, 0);
            wobble(-12);
            show_toast(g_strdup("Nope, try again"), 1500);
            return;
        }
        gboolean right = guessing && note->len;
        note_stop();
        if (right) guess_end(TRUE);
        return;
    }
    box_update();
    if (box != B_NOTE) {
        box_run();
    } else if (note->len) {
        if (!g_ascii_strncasecmp(note->str, "note ", 5)) g_string_erase(note, 0, 5);
        g_autofree char *path = notes_path();
        g_autoptr(GDateTime) now = g_date_time_new_now_local();
        g_autofree char *when = g_date_time_format(now, "%Y-%m-%d %H:%M");
        int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
        g_autofree char *line = g_strdup_printf("%s  %s\n", when, note->str);
        gboolean ok = fd >= 0 && write(fd, line, strlen(line)) == (ssize_t)strlen(line);
        if (fd >= 0 && close(fd)) ok = FALSE;
        show_toast(g_strdup(ok ? "Note saved" : "Couldn't save the note"), 2000);
        if (ok) g_string_truncate(note, 0); /* otherwise keep the draft */
    }
    note_stop();
}

static void note_key(XKeyEvent *e) {
    char buf[128];
    KeySym k = 0;
    int n;
    if (xic) {
        Status st;
        n = Xutf8LookupString(xic, e, buf, sizeof buf - 1, &k, &st);
        if (st == XBufferOverflow || st == XLookupNone) return;
        if (st == XLookupChars) k = 0;
        if (st == XLookupKeySym) n = 0;
    } else {
        n = XLookupString(e, buf, sizeof buf - 1, &k, NULL);
    }
    buf[MAX(n, 0)] = 0;
    note_touch();
    if (k == XK_Return || k == XK_KP_Enter) note_save();
    else if (k == XK_Escape || (opt[S_KEY] && XLookupKeysym(e, 0) == shortcuts[opt[S_KEY]] && e->state & ControlMask && e->state & Mod1Mask)) note_stop();
    else if (k == XK_BackSpace) {
        if (note->len) g_string_truncate(note, g_utf8_prev_char(note->str + note->len) - note->str);
    } else if ((k == XK_Down || k == XK_Up) && found_n) {
        found_sel = CLAMP(found_sel + (k == XK_Down ? 1 : -1), -1, found_n - 1);
        redraw();
        return;                /* typing again starts over */
    } else if (e->state & ControlMask) {
        if (k == XK_v) XConvertSelection(dpy, A_CLIPBOARD, A_UTF8, A_NOTE, win, e->time);
        else if (k == XK_u) g_string_truncate(note, 0);
    } else if (!(e->state & Mod1Mask) && g_utf8_validate(buf, -1, NULL)) {
        note_append(buf);
    }
    if (editing) box_update();
    redraw();
}

static gboolean single_click(gpointer u) {
    (void)u;
    click_id = 0;
    player_call("PlayPause");
    return G_SOURCE_REMOVE;
}

/* ---------- shelf ---------- */
static void item_free(gpointer p) {
    Item *it = p;
    g_free(it->data);
    g_free(it->label);
    g_free(it);
}

static void shelf_save(void) { /* oldest first; u for files and links, t for text */
    g_autoptr(GString) out = g_string_new(NULL);
    for (int i = shelf->len - 1; i >= 0; i--) {
        Item *it = shelf->pdata[i];
        g_autofree char *e = g_strescape(it->data, NULL);
        g_string_append_printf(out, "%c%s\n", it->uris ? 'u' : 't', e);
    }
    save_file("shelf", out->str);
}

static gboolean shelf_add(const char *data, gboolean uris) {
    Item *it = g_new0(Item, 1);
    it->uris = uris;
    if (uris) {
        GString *clean = g_string_new(NULL);
        g_auto(GStrv) lines = g_strsplit(data, "\n", -1);
        int n = 0;
        for (int i = 0; lines[i]; i++) {
            char *u = g_strstrip(lines[i]);
            if (!*u || *u == '#') continue;
            g_string_append_printf(clean, "%s\r\n", u);
            if (n++) continue;
            g_autofree char *path = g_filename_from_uri(u, NULL, NULL);
            g_autofree char *base = path ? g_filename_display_basename(path) : g_strdup(u);
            it->label = preview(base);
            it->kind = path ? g_file_test(path, G_FILE_TEST_IS_DIR) ? "folder" : "file" : "link";
        }
        it->data = g_string_free(clean, FALSE);
        if (n > 1) {
            char *one = it->label;
            it->label = g_strdup_printf("%d files: %s…", n, one);
            it->kind = "files";
            g_free(one);
        }
    } else {
        it->data = g_strdup(data);
        it->label = preview(data);
        it->kind = "text";
    }
    if (!it->label || !*it->label) { item_free(it); return FALSE; }
    g_ptr_array_insert(shelf, 0, it);
    return TRUE;
}

static void shelf_load(void) {
    g_autofree char *path = config_path("shelf"), *s = NULL;
    if (!g_file_get_contents(path, &s, NULL, NULL)) return;
    g_auto(GStrv) lines = g_strsplit(s, "\n", -1);
    for (int i = 0; lines[i] && shelf->len < MAX_ROWS; i++) {
        g_autofree char *t = g_strcompress(*lines[i] ? lines[i] + 1 : "");
        if (*t && g_utf8_validate(t, -1, NULL)) shelf_add(t, *lines[i] == 'u');
    }
}

static void shelf_open(int row, Time t) {
    Item *it = shelf->pdata[row];
    if (!it->uris) { copy_text(it->data, t); return; }
    g_autofree char *first = g_strndup(it->data, strcspn(it->data, "\r\n"));
    if (g_str_has_prefix(first, "file://") || g_str_has_prefix(first, "http://") ||
        g_str_has_prefix(first, "https://")) launch("xdg-open", first);
}

/* ---------- things to do with a shelf item ---------- */
static gboolean has_ext(const char *path, const char *exts) { /* ".a.b.c." */
    const char *dot = strrchr(path, '.');
    if (!dot || strchr(dot, '/')) return FALSE;
    g_autofree char *low = g_ascii_strdown(dot, -1), *want = g_strconcat(low, ".", NULL);
    return strstr(exts, want) != NULL;
}

static GStrv item_paths(const Item *it) { /* local files only */
    GPtrArray *out_paths = g_ptr_array_new();
    g_auto(GStrv) uris = g_strsplit(it->uris ? it->data : "", "\r\n", -1);
    for (int i = 0; uris[i]; i++) {
        char *path = *uris[i] ? g_filename_from_uri(uris[i], NULL, NULL) : NULL;
        if (path) g_ptr_array_add(out_paths, path);
    }
    g_ptr_array_add(out_paths, NULL);
    return (GStrv)g_ptr_array_free(out_paths, FALSE);
}

static void deed_add(Deed d, const char *label) {
    deeds[deed_count].deed = d;
    g_strlcpy(deeds[deed_count++].label, label, sizeof deeds[0].label);
}

static void deeds_open(int row) {
    Item *it = shelf->pdata[row];
    g_strfreev(deed_paths);
    g_strfreev(deed_pdfs);
    g_free(deed_text);
    g_free(deed_title);
    deed_paths = item_paths(it);
    deed_title = g_strdup(it->label);
    deed_text = *deed_paths ? NULL : g_strchomp(g_strdup(it->data));
    deed_count = 0;

    int n = g_strv_length(deed_paths), images = 0, pdfs = 0, dirs = 0;
    gboolean all_jpg = TRUE, all_png = TRUE;
    for (int i = 0; i < n; i++) {
        dirs += g_file_test(deed_paths[i], G_FILE_TEST_IS_DIR);
        images += has_ext(deed_paths[i], ".jpg.jpeg.png.webp.heic.gif.bmp.tif.tiff.");
        pdfs += has_ext(deed_paths[i], ".pdf.");
        all_jpg &= has_ext(deed_paths[i], ".jpg.jpeg.");
        all_png &= has_ext(deed_paths[i], ".png.");
    }
    GPtrArray *all = g_ptr_array_new(); /* every PDF on the shelf, oldest first */
    for (int i = shelf->len - 1; pdfs && i >= 0; i--) {
        g_auto(GStrv) p = item_paths(shelf->pdata[i]);
        for (int j = 0; p[j]; j++) if (has_ext(p[j], ".pdf.")) g_ptr_array_add(all, g_strdup(p[j]));
    }
    int pdf_total = all->len;
    g_ptr_array_add(all, NULL);
    deed_pdfs = (GStrv)g_ptr_array_free(all, FALSE);

    if (!dirs) deed_add(DO_PHONE, "Send to phone");
    if (n && images == n) {
        deed_add(DO_SHRINK, "Make smaller");
        if (!all_jpg) deed_add(DO_JPG, "Convert to JPG");
        if (!all_png) deed_add(DO_PNG, "Convert to PNG");
    }
    if (pdf_total > 1) {
        g_autofree char *l = g_strdup_printf("Merge the %d PDFs on the shelf", pdf_total);
        deed_add(DO_MERGE, l);
    }
    if (n) deed_add(DO_ZIP, "Zip it up");
    tab_before = TAB_SHELF;
    tab_open(TAB_ACTIONS);
}

static gboolean phone_got_it(gpointer u) {
    (void)u;
    mood_set(M_HAPPY, 3000);
    show_toast(g_strdup("Your phone has it"), 3000);
    return G_SOURCE_REMOVE;
}

static void qr_close(void) {
    cancel(&qr_id);
    share_stop();
    tab = TAB_SHELF;
    tab_fix();
}
static gboolean qr_timeout(gpointer u) {
    (void)u;
    qr_id = 0;
    if (tab != TAB_QR) return G_SOURCE_REMOVE;
    qr_close();
    retarget();
    pointer_check();
    return G_SOURCE_REMOVE;
}

static void qr_open(void) {
    tab_open(TAB_QR);
    cancel(&qr_id);
    qr_id = g_timeout_add_seconds(QR_TIME, qr_timeout, NULL);
}

static gboolean phone_gave(gpointer p) {
    g_autofree char *path = p, *uri = g_filename_to_uri(path, NULL, NULL);
    if (!uri) return G_SOURCE_REMOVE;
    if (shelf->len >= MAX_ROWS) g_ptr_array_set_size(shelf, MAX_ROWS - 1);
    shelf_add(uri, TRUE);
    shelf_save();
    mood_set(M_CHOMP, 900);
    show_toast(g_strdup_printf("From your phone  ·  %s", ((Item *)shelf->pdata[0])->label), 4000);
    if (tab == TAB_QR && receiving) { cancel(&qr_id); qr_id = g_timeout_add_seconds(QR_TIME, qr_timeout, NULL); }
    return G_SOURCE_REMOVE;
}

static void phone_receive(void) {
    const char *dir = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD), *test = g_getenv("HOVERPILL_TEST_URL");
    g_autofree char *into = g_build_filename(dir ? dir : g_get_home_dir(), "From phone", NULL);
    g_autofree char *url = share_start(NULL, NULL, into, phone_gave);
    if (!url || !qr_encode(url, qr)) {
        share_stop();
        show_toast(g_strdup("Connect to Wi-Fi first"), 3000);
        return;
    }
    if (test) g_file_set_contents(test, url, -1, NULL);
    receiving = TRUE;
    g_free(deed_title);
    deed_title = g_strdup("From phone");
    qr_open();
}

static void phone_send(void) {
    receiving = FALSE;
    gboolean link = deed_text && (g_str_has_prefix(deed_text, "http://") || g_str_has_prefix(deed_text, "https://"));
    if (!link || !qr_encode(deed_text, qr)) { /* a short link needs no server at all */
        g_autofree char *url = share_start(deed_paths, deed_text, NULL, phone_got_it);
        if (!url || !qr_encode(url, qr)) {
            share_stop();
            show_toast(g_strdup("Connect to Wi-Fi first"), 3000);
            return;
        }
        const char *test = g_getenv("HOVERPILL_TEST_URL");
        if (test) g_file_set_contents(test, url, -1, NULL);
    }
    qr_open();
}

/* One helper program at a time. It reads and writes open files, so odd names can't confuse it. */
typedef struct {
    Deed deed;
    GStrv in;
    int at;
    char *path;                /* being made now */
    GString *made;             /* as a uri list */
    goffset before, after;
} Job;

static int output_open(const char *dir, const char *stem, const char *ext, char **path) {
    for (int i = 1; i < 100; i++) { /* never over an existing file */
        g_autofree char *num = i > 1 ? g_strdup_printf("-%d", i) : g_strdup("");
        g_autofree char *name = g_strconcat(stem, num, ext, NULL);
        *path = g_build_filename(dir, name, NULL);
        int fd = open(*path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
        if (fd >= 0 || errno != EEXIST) return fd;
        g_clear_pointer(path, g_free);
    }
    return -1;
}

static void job_next(Job *j);

static void job_end(Job *j, char *message) { /* takes both */
    working = FALSE;
    if (j->made->len) {
        if (shelf->len >= MAX_ROWS) g_ptr_array_set_size(shelf, MAX_ROWS - 1);
        shelf_add(j->made->str, TRUE);
        shelf_save();
        mood_set(M_HAPPY, 2500);
    } else {
        mood_set(M_FAINT, 2500);
    }
    show_toast(message, 4000);
    g_strfreev(j->in);
    g_free(j->path);
    g_string_free(j->made, TRUE);
    g_free(j);
    retarget();
    redraw();
}

static void job_done(GObject *src, GAsyncResult *res, gpointer p) {
    Job *j = p;
    GStatBuf st = {0};
    gboolean ok = g_subprocess_wait_check_finish(G_SUBPROCESS(src), res, NULL) &&
                  !g_stat(j->path, &st) && st.st_size > 0;
    if (!ok) {
        g_unlink(j->path); /* only ever the file made for this job */
        job_end(j, g_strdup("That didn't work, sorry"));
        return;
    }
    g_autofree char *uri = g_filename_to_uri(j->path, NULL, NULL);
    g_string_append_printf(j->made, "%s\n", uri);
    j->after += st.st_size;
    job_next(j);
}

static void job_next(Job *j) {
    gboolean each = j->deed == DO_SHRINK || j->deed == DO_JPG || j->deed == DO_PNG;
    if (j->at > 0 && (!each || !j->in[j->at])) {
        g_autofree char *base = g_filename_display_basename(j->path);
        g_autofree char *a = g_format_size(j->before), *b = g_format_size(j->after);
        job_end(j, j->deed == DO_SHRINK ? g_strdup_printf("%s is now %s", a, b)
                                        : g_strdup_printf("Made %s", base));
        return;
    }
    const char *in = j->in[j->at++];
    g_autofree char *dir = g_path_get_dirname(in), *base = g_path_get_basename(in);
    g_autofree char *stem = g_strdup(base);
    gboolean folder = g_file_test(in, G_FILE_TEST_IS_DIR);
    char *dot = strrchr(stem, '.');
    if (dot && dot > stem && !folder) *dot = 0;
    gboolean png = j->deed == DO_PNG || (j->deed == DO_SHRINK && has_ext(in, ".png."));
    GStatBuf st;
    if (g_stat(in, &st)) { job_end(j, g_strdup_printf("Can't find %s any more", base)); return; }
    j->before += st.st_size;

    g_clear_pointer(&j->path, g_free);
    g_autofree char *small = g_strconcat(stem, "-small", NULL);
    int fd = j->deed == DO_ZIP ? output_open(dir, j->in[1] ? "files" : stem, ".zip", &j->path)
           : j->deed == DO_MERGE ? output_open(dir, "merged", ".pdf", &j->path)
           : output_open(dir, j->deed == DO_SHRINK ? small : stem, png ? ".png" : ".jpg", &j->path);
    if (fd < 0) { job_end(j, g_strdup("Can't write in that folder")); return; }

    g_autoptr(GSubprocessLauncher) l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDERR_SILENCE);
    g_autoptr(GPtrArray) argv = g_ptr_array_new_with_free_func(g_free);
#define ARG(x) g_ptr_array_add(argv, g_strdup(x))
    g_subprocess_launcher_set_environ(l, child_env);
    if (each) {
        g_subprocess_launcher_set_stdin_file_path(l, in);
        ARG("convert"); ARG("-[0]"); ARG("-auto-orient");
        if (j->deed == DO_SHRINK) { ARG("-resize"); ARG("1600x1600>"); ARG("-strip"); }
        if (!png) { ARG("-background"); ARG("white"); ARG("-flatten"); ARG("-quality"); ARG("82"); }
        ARG(png ? "png:-" : "jpg:-");
    } else if (j->deed == DO_ZIP) {
        ARG("zip"); ARG("-q");
        if (j->in[1] || !folder) ARG("-j");
        else { ARG("-r"); ARG("-y"); g_subprocess_launcher_set_cwd(l, dir); }
        ARG("-");
        if (folder && !j->in[1]) g_ptr_array_add(argv, g_strconcat("./", base, NULL));
        else for (int i = 0; j->in[i]; i++) ARG(j->in[i]);
    } else {
        ARG("pdfunite");
        for (int i = 0; j->in[i]; i++) ARG(j->in[i]);
        ARG(j->path);
    }
#undef ARG
    g_ptr_array_add(argv, NULL);
    if (j->deed == DO_MERGE) close(fd);
    else g_subprocess_launcher_take_stdout_fd(l, fd);
    g_autoptr(GSubprocess) sp = g_subprocess_launcher_spawnv(l, (const char *const *)argv->pdata, NULL);
    if (sp) { g_subprocess_wait_check_async(sp, NULL, job_done, j); return; }
    g_unlink(j->path);
    job_end(j, g_strdup_printf("Needs the %s program", (char *)argv->pdata[0]));
}

static void deed_do(int i) {
    Deed d = deeds[i].deed;
    if (d == DO_PHONE) { phone_send(); return; }
    if (working) { show_toast(g_strdup("Still chewing on the last one"), 2000); return; }
    Job *j = g_new0(Job, 1);
    j->deed = d;
    j->in = g_strdupv(d == DO_MERGE ? deed_pdfs : deed_paths);
    j->made = g_string_new(NULL);
    working = TRUE;
    mood_at = g_get_monotonic_time();
    wake();
    tab_open(TAB_SHELF);
    show_toast(g_strdup("Chewing…"), 2000);
    job_next(j);
}

static void drag_send(Window to, Atom type, long l1, long l2, long l3, long l4) {
    XEvent e = {.xclient = {.type = ClientMessage, .window = to, .message_type = type, .format = 32,
                            .data.l = {win, l1, l2, l3, l4}}};
    XSendEvent(dpy, to, False, NoEventMask, &e);
}

/* Dropping onto the pill (XDND target). */
static Window in_src;
static int in_ver;
static Atom in_type;
static guint in_id;

static void drop_show(gboolean on) {
    if (drop_over == on) return;
    drop_over = on;
    retarget();
    redraw();
}
static gboolean drop_reset(gpointer u) { /* left, finished, or the other app went quiet */
    (void)u;
    cancel(&in_id);
    in_src = None;
    drop_show(FALSE);
    return G_SOURCE_REMOVE;
}

static void drop_enter(XClientMessageEvent *e) {
    Atom offered[64];
    unsigned long n = 0, left;
    in_src = e->data.l[0];
    in_ver = e->data.l[1] >> 24 & 0xff;
    in_type = None;
    if (e->data.l[1] & 1) {
        Atom type; int fmt; unsigned char *d = NULL;
        if (XGetWindowProperty(dpy, in_src, D_TYPES, 0, G_N_ELEMENTS(offered), False, XA_ATOM, &type,
                               &fmt, &n, &left, &d) == Success && d && fmt == 32)
            memcpy(offered, d, n * sizeof(Atom));
        else n = 0;
        if (d) XFree(d);
    } else {
        for (; n < 3; n++) offered[n] = e->data.l[2 + n];
    }
    Atom want[] = {A_URIS, A_UTF8, A_TEXT_UTF8}; /* best first */
    for (guint w = 0; w < G_N_ELEMENTS(want) && !in_type; w++)
        for (unsigned long i = 0; i < n; i++)
            if (offered[i] == want[w]) in_type = want[w];
    cancel(&in_id);
    in_id = g_timeout_add_seconds(20, drop_reset, NULL);
}

static void drop_finish(gboolean ok) {
    if (in_src) drag_send(in_src, D_FINISHED, ok, ok ? D_COPY : None, 0, 0);
    drop_reset(NULL);
}

static Mood taste(const Item *it) {
    g_auto(GStrv) p = item_paths(it);
    gint64 size = 0;
    int n = g_strv_length(p), images = 0, zips = 0;
    for (int i = 0; i < n; i++) {
        GStatBuf st;
        if (!g_stat(p[i], &st) && S_ISREG(st.st_mode)) size += st.st_size;
        images += has_ext(p[i], ".jpg.jpeg.png.webp.heic.gif.bmp.svg.");
        zips += has_ext(p[i], ".zip.rar.7z.gz.xz.bz2.zst.tar.tgz.");
    }
    return size > 500 << 20 ? M_BURP : !n ? M_AWAKE : images == n ? M_STAR : zips ? M_PUFF : M_AWAKE;
}

static void drop_received(XSelectionEvent *e) {
    Atom type; int fmt; unsigned long n, left; unsigned char *d = NULL;
    gboolean ok = FALSE;
    if (e->property == A_DROPPED && in_src &&
        XGetWindowProperty(dpy, win, A_DROPPED, 0, MAX_CLIP / 4, True, AnyPropertyType, &type, &fmt,
                           &n, &left, &d) == Success && d) {
        ok = fmt == 8 && !left && n && g_utf8_validate((char *)d, n, NULL) &&
             shelf_add((char *)d, in_type == A_URIS);
        XFree(d);
    }
    if (e->property) XDeleteProperty(dpy, win, A_DROPPED);
    drop_finish(ok);
    if (ok) {
        tab = TAB_SHELF;
        shelf_save();
        mood_set(M_CHOMP, 1100);
        wobble(8);
        if (fun) mood_next = taste(shelf->pdata[0]);
    }
    show_toast(ok ? g_strdup_printf("On the shelf  ·  %s", ((Item *)shelf->pdata[0])->label)
                  : g_strdup("Can't keep that"), 1800);
}

/* Dragging off the shelf (XDND source). `out` is the item on its way. */
static Window out_to;
static int out_ver, out_x, out_y;
static gboolean out_yes, out_wait, out_moved, out_dropped, out_held;
static Time out_time;
static guint out_id;

static void out_end(gboolean taken) {
    cancel(&out_id);
    if (taken && out) {
        g_ptr_array_remove(shelf, out);
        shelf_save();
        show_toast(g_strdup("Dropped"), 1200);
    }
    out = NULL;
    out_to = None;
    out_held = FALSE;
    retarget();
    redraw();
}
static gboolean out_timeout(gpointer u) { /* no answer: keep the item */
    (void)u;
    out_id = 0;
    out_end(FALSE);
    return G_SOURCE_REMOVE;
}

static int drag_aware(Window w) {
    Atom type; int fmt, v = 0; unsigned long n, left; unsigned char *d = NULL;
    if (XGetWindowProperty(dpy, w, D_AWARE, 0, 1, False, AnyPropertyType, &type, &fmt, &n, &left,
                           &d) == Success && d && n && fmt == 32) v = *(long *)d;
    if (d) XFree(d);
    return v;
}

static Window drop_target(int x, int y, int *ver) {
    Window w = root, child;
    int tx, ty;
    while (XTranslateCoordinates(dpy, root, w, x, y, &tx, &ty, &child) && child && child != win) {
        if ((*ver = drag_aware(child)) >= 3) return child;
        w = child;
    }
    return None;
}

static void out_position(void) {
    out_wait = TRUE;
    out_moved = FALSE;
    drag_send(out_to, D_POSITION, 0, (long)out_x << 16 | out_y, out_time, D_COPY);
}

static void out_motion(int x, int y, Time t) {
    int ver = 0;
    Window to = drop_target(x, y, &ver);
    out_x = x; out_y = y; out_time = t;
    if (to != out_to) {
        if (out_to) drag_send(out_to, D_LEAVE, 0, 0, 0, 0);
        out_to = to;
        out_yes = out_wait = FALSE;
        out_ver = MIN(ver, 5);
        if (to) {
            Atom types[3] = {None, None, None};
            item_types(out, types);
            drag_send(to, D_ENTER, (long)out_ver << 24, types[0], types[1], types[2]);
        }
    }
    if (to && out_wait) out_moved = TRUE;
    else if (to) out_position();
    /* get the panel out of the way once the pointer has left it */
    double vx, vy, vw, vh;
    visible_rect(&vx, &vy, &vw, &vh);
    gboolean in = mouse_x >= vx && mouse_x < vx + vw && mouse_y >= vy && mouse_y < vy + vh;
    if (!in && inside) hover(FALSE);
}

static void out_start(Item *it, Time t) {
    out = it;
    out_to = None;
    out_held = TRUE;
    out_dropped = FALSE;
    XSetSelectionOwner(dpy, D_SELECTION, win, t);
    Cursor c = XCreateFontCursor(dpy, XC_hand2);
    XChangeActivePointerGrab(dpy, ButtonReleaseMask | PointerMotionMask, c, t);
    XFreeCursor(dpy, c);
}

static void out_release(void) {
    out_held = FALSE;
    if (out_to && out_wait) { /* it hasn't answered the last move yet */
        out_dropped = TRUE;
        out_id = g_timeout_add_seconds(3, out_timeout, NULL);
    } else if (out_to && out_yes) {
        cancel(&out_id);
        out_dropped = FALSE;
        drag_send(out_to, D_DROP, 0, out_time, 0, 0);
        out_id = g_timeout_add_seconds(10, out_timeout, NULL);
    } else {
        if (out_to) drag_send(out_to, D_LEAVE, 0, 0, 0, 0);
        out_end(FALSE);
    }
}

static void drag_message(XClientMessageEvent *e) {
    Window from = e->data.l[0];
    if (e->format != 32) return;
    if (e->message_type == D_ENTER) {
        drop_enter(e);
    } else if (e->message_type == D_POSITION && from == in_src) {
        gboolean ok = in_type && opt[S_SHELF] && shelf->len < MAX_ROWS;
        drag_send(in_src, D_STATUS, ok ? 3 : 2, 0, 0, ok ? D_COPY : None);
        drop_show(ok);
    } else if (e->message_type == D_LEAVE && from == in_src) {
        drop_reset(NULL);
    } else if (e->message_type == D_DROP && from == in_src) {
        if (in_type && opt[S_SHELF] && shelf->len < MAX_ROWS)
            XConvertSelection(dpy, D_SELECTION, in_type, A_DROPPED, win,
                              in_ver >= 1 ? e->data.l[2] : CurrentTime);
        else drop_finish(FALSE);
    } else if (e->message_type == D_STATUS && out && from == out_to) {
        out_wait = FALSE;
        out_yes = e->data.l[1] & 1;
        if (out_dropped) out_release();
        else if (out_held && out_moved) out_position();
    } else if (e->message_type == D_FINISHED && out && from == out_to && !out_held) {
        out_end(out_ver < 5 || e->data.l[1] & 1);
    }
}

/* ---------- text from screen ---------- */
static Window veil;            /* dims the screen while you pick an area */
static cairo_surface_t *veil_surf;
static gboolean picking;
static int pick_x, pick_y;
static XRectangle pick;
static guint scan_id;

static void veil_paint(XRectangle old) {
    cairo_t *cr = cairo_create(veil_surf);
    /* only what changed: a full repaint per mouse move would be slow */
    cairo_rectangle(cr, old.x - 3, old.y - 3, old.width + 6, old.height + 6);
    cairo_rectangle(cr, pick.x - 3, pick.y - 3, pick.width + 6, pick.height + 6);
    cairo_clip(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.35);
    cairo_paint(cr);
    if (pick.width && pick.height) {
        cairo_rectangle(cr, pick.x, pick.y, pick.width, pick.height);
        cairo_set_source_rgba(cr, 0, 0, 0, 0);
        cairo_fill_preserve(cr);
        cairo_set_source_rgb(cr, accent[0], accent[1], accent[2]);
        cairo_set_line_width(cr, 2);
        cairo_stroke(cr);
    }
    cairo_destroy(cr);
    cairo_surface_flush(veil_surf);
}

static void check_fullscreen(void);

static void veil_close(void) {
    cancel(&scan_id);
    XUngrabPointer(dpy, CurrentTime);
    XUngrabKeyboard(dpy, CurrentTime);
    g_clear_pointer(&veil_surf, cairo_surface_destroy);
    if (veil) XDestroyWindow(dpy, veil);
    veil = None;
    picking = FALSE;
    XFlush(dpy);
}

static void scan_end(char *message) { /* takes message */
    if (veil) veil_close();
    scanning = FALSE;
    check_fullscreen();
    if (message) show_toast(message, 2000);
}
static gboolean scan_cancel(gpointer u) {
    (void)u;
    scan_id = 0;
    scan_end(NULL);
    return G_SOURCE_REMOVE;
}

static void scan_read(GObject *src, GAsyncResult *res, gpointer u) {
    (void)u;
    g_autoptr(GBytes) out_bytes = NULL;
    gsize len = 0;
    const char *raw = NULL;
    if (g_subprocess_communicate_finish(G_SUBPROCESS(src), res, &out_bytes, NULL, NULL) && out_bytes)
        raw = g_bytes_get_data(out_bytes, &len);
    g_autofree char *text = g_utf8_make_valid(raw ? raw : "", len);
    g_strdelimit(text, "\f", '\n');
    g_strstrip(text);
    if (!*text) {
        show_toast(g_strdup("No text found there"), 2000);
    } else if (strlen(text) >= MAX_CLIP) {
        show_toast(g_strdup("Too much text, pick a smaller area"), 2500);
    } else {
        copy_text(text, CurrentTime);
        if (!clip_paused && index_of(pins, text) < 0) hist_add(text);
        g_autofree char *p = preview(text);
        show_toast(g_strdup_printf("Copied  ·  %s", p), 2500);
    }
    malloc_trim(0);
}

/* Grey, enlarged, dark-on-light: what Tesseract reads best. Returned as a PGM file. */
static GBytes *scan_image(XRectangle a) {
    XImage *img = XGetImage(dpy, root, a.x, a.y, a.width, a.height, AllPlanes, ZPixmap);
    if (!img || img->bits_per_pixel != 32) { if (img) XDestroyImage(img); return NULL; }
    double s = CLAMP(sqrt(6e6 / ((double)a.width * a.height)), 1, 3);
    int w = a.width * s, h = a.height * s;
    cairo_surface_t *from = cairo_image_surface_create_for_data((guchar *)img->data,
        CAIRO_FORMAT_RGB24, a.width, a.height, img->bytes_per_line);
    cairo_surface_t *to = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
    cairo_t *cr = cairo_create(to);
    cairo_scale(cr, s, s);
    cairo_set_source_surface(cr, from, 0, 0);
    cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(from);
    XDestroyImage(img);

    cairo_surface_flush(to);
    const guchar *px = cairo_image_surface_get_data(to);
    int stride = cairo_image_surface_get_stride(to);
    g_autofree char *head = g_strdup_printf("P5\n%d %d\n255\n", w, h);
    gsize hl = strlen(head), total = hl + (gsize)w * h;
    guchar *pgm = g_malloc(total), *o = pgm + hl;
    memcpy(pgm, head, hl);
    guint64 sum = 0;
    for (int y = 0; y < h; y++) {
        const guint32 *row = (const guint32 *)(px + y * stride);
        for (int x = 0; x < w; x++) {
            guint32 p = row[x];
            guchar g = ((p >> 16 & 255) * 77 + (p >> 8 & 255) * 150 + (p & 255) * 29) >> 8;
            *o++ = g;
            sum += g;
        }
    }
    cairo_surface_destroy(to);
    if (sum / ((gsize)w * h) < 128)
        for (gsize i = hl; i < total; i++) pgm[i] = 255 - pgm[i];
    return g_bytes_new_take(pgm, total);
}

static gboolean scan_grab(gpointer u) { /* runs once the dimming is off the screen */
    (void)u;
    scan_id = 0;
    g_autoptr(GBytes) image = scan_image(pick);
    g_autoptr(GSubprocess) sp = image ? g_subprocess_new(
        G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE |
        G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL, "tesseract", "stdin", "stdout", "--dpi", "200",
        "--psm", "6", NULL) : NULL;
    if (sp) g_subprocess_communicate_async(sp, image, NULL, scan_read, NULL);
    scan_end(g_strdup(sp ? "Reading…" : "Couldn't read the screen"));
    return G_SOURCE_REMOVE;
}

static void scan_start(Time t) {
    g_autofree char *tess = g_find_program_in_path("tesseract");
    if (!tess) { show_toast(g_strdup("Needs the tesseract-ocr package"), 3000); return; }
    scanning = TRUE;
    check_fullscreen(); /* hides the pill */
    int w = DisplayWidth(dpy, scr), h = DisplayHeight(dpy, scr);
    XWindowAttributes wa;
    XGetWindowAttributes(dpy, win, &wa);
    Cursor c = XCreateFontCursor(dpy, XC_crosshair);
    XSetWindowAttributes a = {.override_redirect = True, .background_pixel = 0x59000000,
                              .border_pixel = 0, .colormap = wa.colormap, .cursor = c};
    veil = XCreateWindow(dpy, root, 0, 0, w, h, 0, 32, InputOutput, wa.visual, CWOverrideRedirect |
                         CWBackPixel | CWBorderPixel | CWColormap | CWCursor, &a);
    XStoreName(dpy, veil, "hoverpill scan");
    veil_surf = cairo_xlib_surface_create(dpy, veil, wa.visual, w, h);
    XMapRaised(dpy, veil);
    int got = XGrabPointer(dpy, veil, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                           GrabModeAsync, GrabModeAsync, None, c, t);
    XGrabKeyboard(dpy, veil, False, GrabModeAsync, GrabModeAsync, t); /* for Esc */
    XFreeCursor(dpy, c);
    pick = (XRectangle){0};
    if (got != GrabSuccess) scan_end(g_strdup("Can't do that right now, try again"));
    else scan_id = g_timeout_add_seconds(30, scan_cancel, NULL); /* grabs stop the screen locking */
}

static void scan_event(XEvent *e) {
    XRectangle old = pick;
    if (e->type == KeyPress) {
        if (XLookupKeysym(&e->xkey, 0) == XK_Escape) scan_end(NULL);
    } else if (e->type == ButtonPress) {
        if (e->xbutton.button != 1) { scan_end(NULL); return; }
        picking = TRUE;
        pick_x = e->xbutton.x_root; pick_y = e->xbutton.y_root;
    } else if (e->type == MotionNotify && picking) {
        while (XCheckTypedWindowEvent(dpy, veil, MotionNotify, e)) {} /* only the latest matters */
        int x = e->xmotion.x_root, y = e->xmotion.y_root;
        pick = (XRectangle){MIN(x, pick_x), MIN(y, pick_y), ABS(x - pick_x), ABS(y - pick_y)};
        veil_paint(old);
    } else if (e->type == ButtonRelease && e->xbutton.button == 1 && picking) {
        if (pick.width < 8 || pick.height < 8) { scan_end(NULL); return; }
        veil_close();
        scan_id = g_timeout_add(120, scan_grab, NULL);
    }
}

static void size_apply(void) {
    scale = (double[]){0.85, 1, 1.25}[opt[S_SIZE]];
    int w = px(PANEL_W + 2 * MARGIN), h = px(WIN_H + 2 * MARGIN);
    XResizeWindow(dpy, win, w, h);
    cairo_xlib_surface_set_size(surf, w, h);
    place(TRUE);
    update_input_shape();
    draw();
}

static void setting_click(int i) {
    opt[i] = (opt[i] + 1) % spec[i].values;
    if (i == S_FUN) fun_set(opt[i]);
    if (i == S_GUESS && opt[i]) { guess_start(); redraw(); } /* starting with this song */
    if (i == S_GUESS && !opt[i]) guess_stop();
    if (i == S_CLIP && !opt[i]) g_ptr_array_set_size(hist, 0);
    if (i == S_DOWNLOADS) downloads_watch(opt[i]);
    if (i == S_HOGS) hogs_watch(opt[i]);
    if (i == S_SIZE) size_apply();
    if (i == S_SKIN) colours_apply();
    if (i == S_LYRICS) lyrics_toggle();
    if (i == S_KEY) key_grab();
    if (i == S_GUARD) guard_check();
    settings_save();
    retarget();
}

static void tab_open(int t) {
    if (t == TAB_SETTINGS) page = 0;
    if (t == TAB_SETTINGS && tab != TAB_SETTINGS) tab_before = tab == TAB_ACTIONS ? TAB_SHELF : tab;
    tab = t;
    tab_fix();
    stop_pid = 0;
    tab_refresh();
    retarget();
}

static void on_click(Hit h, Time t) {
    if (editing && h.kind == HIT_ROW && found_n) { found_copy(h.row, t); redraw(); return; }
    if (editing && h.kind != HIT_NOTE) {
        if (h.kind == HIT_NOTES) note_save();
        else note_stop();
        return;
    }
    switch (h.kind) {
    case HIT_NOTE: note_start(t); break;
    case HIT_NOTES: {
        g_autofree char *path = notes_path();
        if (g_file_test(path, G_FILE_TEST_EXISTS)) launch("xdg-open", path);
        else show_toast(g_strdup("No notes yet"), 1500);
        break;
    }
    case HIT_ALERT: alert_dismiss(); break;
    case HIT_BTN: alert_button(h.row); break;
    case HIT_CARD:
        if (click_id) { cancel(&click_id); player_call("Next"); }
        else click_id = g_timeout_add(DOUBLE_CLICK, single_click, NULL);
        break;
    case HIT_PREV: player_call("Previous"); break;
    case HIT_PLAY: player_call("PlayPause"); break;
    case HIT_NEXT: player_call("Next"); break;
    case HIT_PAUSE: clip_paused = !clip_paused; break;
    case HIT_CLEAR: g_ptr_array_set_size(hist, 0); retarget(); break;
    case HIT_ROW: copy_text(row_text(h.row), t); break;
    case HIT_TAB: tab_open(h.row); break;
    case HIT_GEAR:
        if (tab == TAB_QR) qr_close();
        tab_open(tab == TAB_SETTINGS ? tab_before : TAB_SETTINGS); break;
    case HIT_DONE:
        if (tab == TAB_QR) { cancel(&qr_id); share_stop(); tab_before = TAB_SHELF; }
        tab_open(tab_before);
        break;
    case HIT_PAGE: page = h.row; retarget(); break;
    case HIT_SET: setting_click(pages[page].rows[h.row]); break;
    case HIT_TIMER: focus_toggle(); break;
    case HIT_SECS: {
        static const int steps[] = {5, 10, 15, 20, 30, 60};
        guint i = 0;
        while (i < G_N_ELEMENTS(steps) && steps[i] <= opt[S_SECS]) i++;
        guess_secs(steps[i % G_N_ELEMENTS(steps)]);
        break;
    }
    case HIT_SOURCE:
        if (click_id) { cancel(&click_id); single_click(NULL); } /* meant for the app before */
        picked = players->pdata[h.row];
        choose_player();
        break;
    case HIT_FRIEND:
        picked = buddy;
        choose_player();
        wobble(10);
        break;
    case HIT_RECEIVE: phone_receive(); break;
    case HIT_REVEAL: guess_end(FALSE); break;
    case HIT_APP: app_mute(h.row); break;
    case HIT_SCAN: scan_start(t); break;
    case HIT_FACE: poke(); break;
    case HIT_OFF:
        turn_off();
        break;
    case HIT_SHELF: shelf_open(h.row, t); break;
    case HIT_MORE: deeds_open(h.row); break;
    case HIT_DEED: deed_do(h.row); break;
    case HIT_UNSHELF:
        if (shelf->pdata[h.row] != out) { g_ptr_array_remove_index(shelf, h.row); shelf_save(); }
        retarget();
        break;
    case HIT_PORT: {
        Port *p = ports->pdata[h.row];
        g_autofree char *addr = g_strdup_printf("%slocalhost:%d", p->pid ? "http://" : "", p->port);
        if (p->pid) launch("xdg-open", addr);
        else copy_text(addr, t);
        break;
    }
    case HIT_STOP: port_stop(h.row); break;
    case HIT_PIN: toggle_pin(h.row); break;
    }
    redraw();
}

/* ---------- keyboard shortcut ---------- */
static gboolean x_failed;

static void key_grab(void) { /* swaps whatever shortcut we had for the chosen one */
    static KeyCode held;
    unsigned locks[] = {0, LockMask, Mod2Mask, LockMask | Mod2Mask}; /* caps and num lock */
    for (int i = 0; held && i < 4; i++) XUngrabKey(dpy, held, ControlMask | Mod1Mask | locks[i], root);
    held = opt[S_KEY] ? XKeysymToKeycode(dpy, shortcuts[opt[S_KEY]]) : 0;
    XSync(dpy, False);
    x_failed = FALSE;
    for (int i = 0; held && i < 4; i++)
        XGrabKey(dpy, held, ControlMask | Mod1Mask | locks[i], root, False, GrabModeAsync, GrabModeAsync);
    XSync(dpy, False);
    if (held && x_failed)
        show_toast(g_strdup_printf("Another app uses %s", spec[S_KEY].names[opt[S_KEY]]), 5000);
}

static void box_open(Time t) {
    if (hidden || !opt[S_NOTES] || editing || pressed) return;
    if (alert_on) alert_dismiss();
    if (flying || homing || home_id) fx_stop();
    if (tab == TAB_QR) tab_open(TAB_SHELF);
    if (tab < TABS && opt[S_CLIP]) tab = TAB_CLIP; /* so typing also searches what you've copied */
    huff_until = 0;
    cancel(&hover_id);
    if (!expanded) do_expand(NULL);
    if (expanded) note_start(t);
    redraw();
}

/* ---------- X plumbing ---------- */
/* ---------- sitting on windows ---------- */
static void watch(Window w) { /* one event mask per window, whatever we want it for */
    if (!w || w == root || w == win) return;
    XSelectInput(dpy, w, (w == active_win || w == perch_win ? PropertyChangeMask : 0) |
                         (w == perch_win || w == perch_top ? StructureNotifyMask : 0));
}

static int numbers(Window w, Atom prop, long *out, int max) {
    Atom type; int fmt; unsigned long n = 0, left; unsigned char *d = NULL;
    if (XGetWindowProperty(dpy, w, prop, 0, max, False, AnyPropertyType, &type, &fmt, &n, &left, &d) != Success || !d) return 0;
    n = fmt == 32 ? MIN(n, (unsigned long)max) : 0;
    for (unsigned long i = 0; i < n; i++) out[i] = ((long *)d)[i];
    XFree(d);
    return n;
}

/* Where a window's visible frame is. FALSE if it can't be seen. */
static gboolean window_frame(Window w, XRectangle *r) {
    Window rw, child;
    int x, y;
    unsigned ww, wh, b, depth;
    long e[4], states[32], there = -1, here = -1;
    XWindowAttributes a;
    if (!XGetGeometry(dpy, w, &rw, &x, &y, &ww, &wh, &b, &depth) || !XGetWindowAttributes(dpy, w, &a) ||
        a.map_state != IsViewable || !XTranslateCoordinates(dpy, w, root, 0, 0, &x, &y, &child)) return FALSE;
    int n = numbers(w, A_STATE, states, 32);
    for (int i = 0; i < n; i++) if ((Atom)states[i] == A_HIDDEN || (Atom)states[i] == A_FULLSCREEN) return FALSE;
    if (numbers(w, A_WM_DESKTOP, &there, 1) && numbers(root, A_DESKTOP, &here, 1) &&
        (there & 0xFFFFFFFF) != 0xFFFFFFFF && there != here) return FALSE;
    if (numbers(w, A_SHADOW, e, 4) == 4) { /* left right top bottom, drawn by the app */
        x += e[0]; y += e[2]; ww -= e[0] + e[1]; wh -= e[2] + e[3];
    } else if (numbers(w, A_FRAME, e, 4) == 4) { /* added by the window manager */
        x -= e[0]; y -= e[2]; ww += e[0] + e[1]; wh += e[2] + e[3];
    }
    *r = (XRectangle){x, y, ww, wh};
    return TRUE;
}

static void perch_clear(void) {
    Window a = perch_win, b = perch_top;
    perch_win = perch_top = None;
    cancel(&perch_id);
    watch(a);
    if (b != a) watch(b);
}

/* The window went away: down we go, then back to where the pill lives. */
static void perch_fall(void) {
    perch_clear();
    home_cx = rest_x; home_cy = rest_y;
    if (flying || homing || home_id) return; /* out and about, and now with another home */
    if (!fun || hidden || expanded || alert_on) {
        pill_cx = rest_x; pill_y = rest_y;
        place(TRUE);
        update_input_shape();
        redraw();
        return;
    }
    fly(0, 0);
    huff = falling = TRUE;
    mood_set(M_FAINT, 2600);
}

static gboolean perch_follow(gpointer u) {
    (void)u;
    perch_id = 0;
    XRectangle r;
    int mx, my, mw, mh;
    if (!perch_win) return G_SOURCE_REMOVE;
    gboolean seen_it = window_frame(perch_win, &r);
    if (seen_it) monitor_at(r.x + r.width / 2, r.y, &mx, &my, &mw, &mh);
    if (!seen_it || r.y - px(PILL_H) < my || r.y > my + mh - 20 || r.width < 60) { perch_fall(); return G_SOURCE_REMOVE; }
    if (flying || homing || home_id || dragging) { home_cx = r.x + perch_dx; home_cy = r.y - px(PILL_H) + 2; return G_SOURCE_REMOVE; }
    perch_dx = CLAMP(perch_dx, 20, MAX(20, r.width - 20));
    int was = anchor_bottom, off = pill_cx - win_x;
    pill_cx = r.x + perch_dx;
    pill_y = r.y - px(PILL_H) + 2;
    place(!expanded);
    if (was != anchor_bottom || off != pill_cx - win_x) { update_input_shape(); redraw(); } /* else it only moves */
    return G_SOURCE_REMOVE;
}
static void perch_soon(void) { /* a window being dragged sends far more of these than we need */
    if (!perch_id) perch_id = g_timeout_add(16, perch_follow, NULL);
}

/* Let go just above the top edge of a window that nothing covers? */
static void perch_try(void) {
    if (!fun || hidden) return;
    long list[256];
    int n = numbers(root, A_CLIENTS, list, 256), foot = pill_y + px(PILL_H);
    for (int i = n - 1; i >= 0; i--) { /* from the top of the pile */
        XRectangle r;
        int mx, my, mw, mh;
        if (!window_frame(list[i], &r) || pill_cx < r.x || pill_cx >= r.x + r.width) continue;
        monitor_at(pill_cx, r.y, &mx, &my, &mw, &mh);
        if (abs(foot - r.y) <= PERCH_REACH && r.y - px(PILL_H) >= my) {
            Window w = list[i], top = w, rw, parent, *kids;
            unsigned count;
            while (XQueryTree(dpy, top, &rw, &parent, &kids, &count)) {
                if (kids) XFree(kids);
                if (!parent || parent == root) break;
                top = parent;
            }
            perch_win = w;
            perch_top = top;
            perch_dx = pill_cx - r.x;
            watch(w);
            if (top != w) watch(top);
            wobble(12);
            return;
        }
        if (foot >= r.y && foot < r.y + r.height) return; /* this one is in the way */
    }
}

static void check_fullscreen(void) {
    Atom type; int fmt; unsigned long n, left; unsigned char *d = NULL;
    Window w = None;
    if (XGetWindowProperty(dpy, root, A_ACTIVE, 0, 1, False, AnyPropertyType, &type, &fmt, &n,
                           &left, &d) == Success && d && n && fmt == 32) w = *(Window *)d;
    if (d) XFree(d);
    if (w != active_win) {
        Window old = active_win;
        active_win = w;
        watch(old);
        watch(w);
    }
    gboolean full = FALSE;
    d = NULL;
    if (w && XGetWindowProperty(dpy, w, A_STATE, 0, 32, False, XA_ATOM, &type, &fmt, &n, &left,
                                &d) == Success && d)
        for (unsigned long i = 0; i < n; i++) full |= ((Atom *)d)[i] == A_FULLSCREEN;
    if (d) XFree(d);
    if (glaring) full = FALSE;
    full |= scanning;
    if (full == hidden) return;
    hidden = full;
    if (full) {
        note_stop();
        cancel(&alert_id);
        cancel(&gaze_id);
        fx_stop();
        cancel(&lyric_id);
        XUnmapWindow(dpy, win);
        if (expanded || hover_id) { inside = FALSE; cancel(&hover_id); do_collapse(NULL); }
    } else {
        XMapRaised(dpy, win);
        retarget();
        gaze_start();
        lyric_sync();
        alert_timer();
        alert_next();
    }
}

/* Rubbing the mouse back and forth over the face. */
static void tickle(int x, int y) {
    double vx, vy, vw, vh;
    visible_rect(&vx, &vy, &vw, &vh);
    gint64 now = g_get_monotonic_time();
    double fx = vx + vw - (expanded ? 88 : 22), fy = vy + (expanded ? 13 : vh / 2);
    if (!fun || alert_on || hypot(x - fx, y - fy) > 24) { wiggles = 0; wiggle_x = x; return; }
    if (abs(x - wiggle_x) < 4) return;
    int dir = x > wiggle_x ? 1 : -1;
    if (dir != wiggle_dir) {
        wiggles = now - wiggled_at < 400000 ? wiggles + 1 : 1;
        wiggled_at = now;
        wiggle_dir = dir;
    }
    wiggle_x = x;
    if (wiggles < 5) return;
    static const char *giggles[] = {"hehehe", "stop it!", "that tickles", "hahaha", "noooo hehe"};
    if (mood != M_GIGGLE) show_toast(g_strdup(giggles[g_random_int_range(0, 5)]), 1500);
    mood_set(M_GIGGLE, 1500);
    wobble(wiggle_dir * 7);
    wiggles = 2;
}

/* Speed over the last moments of a drag. Holding still before letting go is not a throw. */
static gboolean throw_speed(int x, int y, Time t, double *vx, double *vy) {
    guint n = MIN(trail_n, G_N_ELEMENTS(trail)), from = trail_n;
    for (guint i = 1; i <= n; i++)
        if (t - trail[(trail_n - i) % G_N_ELEMENTS(trail)].t <= 90) from = trail_n - i;
    if (from == trail_n) return FALSE;
    double secs = MAX(t - trail[from % G_N_ELEMENTS(trail)].t, 16) / 1000.0;
    *vx = (x - trail[from % G_N_ELEMENTS(trail)].x) / secs;
    *vy = (y - trail[from % G_N_ELEMENTS(trail)].y) / secs;
    double speed = hypot(*vx, *vy), cap = MIN(1, 3200 / MAX(speed, 1));
    *vx *= cap;
    *vy *= cap;
    return speed > THROW_SPEED;
}

static void on_event(XEvent *e) {
    if (e->xany.window == win) { /* from here on, the mouse is in layout units */
        if (e->type == MotionNotify) { e->xmotion.x /= scale; e->xmotion.y /= scale; }
        if (e->type == ButtonPress || e->type == ButtonRelease) { e->xbutton.x /= scale; e->xbutton.y /= scale; }
        if (e->type == EnterNotify) { e->xcrossing.x /= scale; e->xcrossing.y /= scale; }
    }
    if (e->type == xfixes_ev + XFixesSelectionNotify) {
        XFixesSelectionNotifyEvent *s = (XFixesSelectionNotifyEvent *)e;
        if (s->owner && s->owner != win && !clip_paused && opt[S_CLIP])
            XConvertSelection(dpy, A_CLIPBOARD, A_TARGETS, A_PROP, win, s->selection_timestamp);
        return;
    }
    if (e->type == randr_ev + RRScreenChangeNotify) {
        XRRUpdateConfiguration(e);
        place(TRUE);
        update_input_shape();
        redraw();
        return;
    }
    if (veil && e->xany.window == veil) { scan_event(e); return; }
    switch (e->type) {
    case Expose: if (!e->xexpose.count) redraw(); break;
    case EnterNotify:
        mouse_x = e->xcrossing.x; mouse_y = e->xcrossing.y;
        if (e->xcrossing.mode == NotifyNormal) hover(TRUE);
        break;
    case LeaveNotify:
        if (!pressed) hover(FALSE);
        break;
    case MotionNotify:
        mouse_x = e->xmotion.x; mouse_y = e->xmotion.y;
        if (sliding >= 0) { slide_to(mouse_x); break; }
        if (out_held) { out_motion(e->xmotion.x_root, e->xmotion.y_root, e->xmotion.time); break; }
        if (stop_pid && hit_test(mouse_x, mouse_y).kind != HIT_STOP) stop_pid = 0;
        if (pressed) {
            int dx = e->xmotion.x_root - press_rx, dy = e->xmotion.y_root - press_ry;
            if (!dragging && hypot(dx, dy) > DRAG_SLOP) {
                if (press_item) { /* a shelf row goes by itself, anything else moves the pill */
                    if (!out && g_ptr_array_find(shelf, press_item, NULL))
                        out_start(press_item, e->xmotion.time);
                    press_item = NULL;
                    break;
                }
                dragging = TRUE;
                perch_clear();
                trail_n = 0;
                if (fun && expanded) { /* shrink to the pill, held under the pointer */
                    press_cx = press_rx;
                    press_py = press_ry - px(PILL_H) / 2;
                    inside = FALSE;
                    cancel(&hover_id);
                    do_collapse(NULL);
                }
            }
            if (dragging) {
                int ox = pill_cx, oy = pill_y;
                pill_cx = press_cx + dx;
                pill_y = press_py + dy;
                trail[trail_n % G_N_ELEMENTS(trail)].x = e->xmotion.x_root;
                trail[trail_n % G_N_ELEMENTS(trail)].y = e->xmotion.y_root;
                trail[trail_n++ % G_N_ELEMENTS(trail)].t = e->xmotion.time;
                wobble(CLAMP((abs(pill_cx - ox) - abs(pill_y - oy)) * 0.3, -5, 5));
                place(FALSE);
                update_input_shape();
            }
        }
        else tickle(mouse_x, mouse_y);
        if (buddy && !pressed && !expanded && !alert_on && !hover_id && !over_friend(mouse_x, mouse_y))
            hover(TRUE);       /* came over from the friend */
        if (expanded || dragging) redraw();
        break;
    case ButtonPress:
        if (editing && hit_test(e->xbutton.x, e->xbutton.y).kind == HIT_NONE) {
            note_stop();
        } else if (e->xbutton.button == 1) {
            Hit h = hit_test(e->xbutton.x, e->xbutton.y);
            pressed = TRUE;
            dragging = FALSE;
            if (h.kind == HIT_SLIDER && !editing) {
                sliding = h.row;
                slide_to(e->xbutton.x);
                break;
            }
            caught = flying || homing || home_id;
            if (caught) { flying = homing = huff = falling = FALSE; cancel(&home_id); }
            press_item = h.kind == HIT_SHELF && !editing ? shelf->pdata[h.row] : NULL;
            press_rx = e->xbutton.x_root; press_ry = e->xbutton.y_root;
            press_cx = pill_cx; press_py = pill_y;
        } else if (e->xbutton.button == 3) {
            Hit h = hit_test(e->xbutton.x, e->xbutton.y);
            if (h.kind == HIT_FACE || (h.kind >= HIT_CARD && h.kind <= HIT_NEXT)) fun_set(!fun);
        } else if (e->xbutton.button == 4 || e->xbutton.button == 5) {
            Hit h = hit_test(e->xbutton.x, e->xbutton.y);
            int step = e->xbutton.button == 4 ? 5 : -5;
            if (h.kind == HIT_APP || h.kind == HIT_SLIDER) {
                app_volume(h.row, ((App *)apps->pdata[h.row])->vol + step);
            } else if (h.kind == HIT_TIMER) {
                if (!phase) opt[S_FOCUS] = CLAMP(opt[S_FOCUS] + step, 5, 90);
                settings_save();
                redraw();
            } else if ((h.kind == HIT_SET || h.kind == HIT_SECS) && pages[page].rows[h.row] == S_GUESS) {
                guess_secs(opt[S_SECS] + step);
            } else if (h.kind <= HIT_NEXT || h.kind == HIT_FACE || h.kind == HIT_SOURCE) {
                vol_steps += e->xbutton.button == 4 ? 1 : -1;
                if (!vol_id) vol_id = g_timeout_add(40, volume_flush, NULL);
            }
        }
        break;
    case ButtonRelease:
        if (e->xbutton.button != 1 || !pressed) break;
        pressed = FALSE;
        if (sliding >= 0) {
            sliding = -1;
        } else if (out_held) {
            out_release();
        } else if (dragging) {
            double vx, vy;
            dragging = FALSE;
            if (fun && throw_speed(e->xbutton.x_root, e->xbutton.y_root, e->xbutton.time, &vx, &vy)) {
                fly(vx, vy);
                break;
            }
            perch_try();
            landed();
        } else if (caught) {
            landed();
        } else {
            on_click(hit_test(e->xbutton.x, e->xbutton.y), e->xbutton.time);
        }
        pointer_check(); /* it may have ended up outside while the button was down */
        break;
    case ConfigureNotify:
    case UnmapNotify:
    case DestroyNotify:
        if (perch_win && (e->xany.window == perch_win || e->xany.window == perch_top)) perch_soon();
        break;
    case MappingNotify: XRefreshKeyboardMapping(&e->xmapping); break; /* layout changed */
    case KeyPress:
        if (editing) note_key(&e->xkey);
        else if (e->xkey.window == root) box_open(e->xkey.time);
        break;
    case SelectionRequest: serve_selection(&e->xselectionrequest); break;
    case SelectionNotify: receive_selection(&e->xselection); break;
    case SelectionClear:
        if (e->xselectionclear.selection == A_CLIPBOARD) { g_clear_pointer(&owned_text, g_free); queue_end(); }
        break;
    case ClientMessage: drag_message(&e->xclient); break;
    case PropertyNotify:
        if (e->xproperty.atom == A_ACTIVE || e->xproperty.atom == A_STATE) check_fullscreen();
        if (perch_win && (e->xproperty.atom == A_STATE || e->xproperty.atom == A_DESKTOP)) perch_soon();
        if (e->xproperty.atom == A_ACTIVE || e->xproperty.atom == A_WMNAME ||
            e->xproperty.atom == XA_WM_NAME) guard_check();
        break;
    }
}

static gboolean x_prepare(GSource *s, int *timeout) {
    (void)s;
    *timeout = -1;
    return XPending(dpy) > 0;
}
static gboolean x_check(GSource *s) { (void)s; return XPending(dpy) > 0; }
static gboolean x_dispatch(GSource *s, GSourceFunc f, gpointer u) {
    (void)s; (void)f; (void)u;
    while (XPending(dpy)) {
        XEvent e;
        XNextEvent(dpy, &e);
        if (XFilterEvent(&e, None)) continue; /* dead keys and compose */
        on_event(&e);
    }
    return G_SOURCE_CONTINUE;
}
static GSourceFuncs x_funcs = {.prepare = x_prepare, .check = x_check, .dispatch = x_dispatch};

/* Other apps' windows can vanish while we look at them; that's fine. */
static int x_error(Display *d, XErrorEvent *e) { (void)d; (void)e; x_failed = TRUE; return 0; }

static void x_init(void) {
    int err;
    dpy = XOpenDisplay(NULL);
    if (!dpy) { g_printerr("hoverpill: needs an X11 display\n"); exit(1); }
    XSetErrorHandler(x_error);
    scr = DefaultScreen(dpy);
    root = RootWindow(dpy, scr);

    XVisualInfo vi;
    if (!XMatchVisualInfo(dpy, scr, 32, TrueColor, &vi) ||
        !XFixesQueryExtension(dpy, &xfixes_ev, &err) ||
        !XRRQueryExtension(dpy, &randr_ev, &err)) {
        g_printerr("hoverpill: X server lacks transparency, XFixes or RandR\n");
        exit(1);
    }
#define ATOM(n) XInternAtom(dpy, n, False)
    A_CLIPBOARD = ATOM("CLIPBOARD"); A_TARGETS = ATOM("TARGETS"); A_UTF8 = ATOM("UTF8_STRING");
    A_TEXT_UTF8 = ATOM("text/plain;charset=utf-8"); A_PROP = ATOM("HOVERPILL_SEL");
    A_NOTE = ATOM("HOVERPILL_NOTE"); A_WMNAME = ATOM("_NET_WM_NAME");
    D_AWARE = ATOM("XdndAware"); D_ENTER = ATOM("XdndEnter"); D_POSITION = ATOM("XdndPosition");
    D_STATUS = ATOM("XdndStatus"); D_LEAVE = ATOM("XdndLeave"); D_DROP = ATOM("XdndDrop");
    D_FINISHED = ATOM("XdndFinished"); D_SELECTION = ATOM("XdndSelection");
    D_TYPES = ATOM("XdndTypeList"); D_COPY = ATOM("XdndActionCopy"); A_URIS = ATOM("text/uri-list");
    A_PLAIN = ATOM("text/plain"); A_DROPPED = ATOM("HOVERPILL_DROP");
    A_PWHINT = ATOM("x-kde-passwordManagerHint"); A_ACTIVE = ATOM("_NET_ACTIVE_WINDOW");
    A_STATE = ATOM("_NET_WM_STATE"); A_FULLSCREEN = ATOM("_NET_WM_STATE_FULLSCREEN");
    A_WORKAREA = ATOM("_NET_WORKAREA"); A_HIDDEN = ATOM("_NET_WM_STATE_HIDDEN");
    A_DESKTOP = ATOM("_NET_CURRENT_DESKTOP"); A_WM_DESKTOP = ATOM("_NET_WM_DESKTOP");
    A_CLIENTS = ATOM("_NET_CLIENT_LIST_STACKING"); A_FRAME = ATOM("_NET_FRAME_EXTENTS");
    A_SHADOW = ATOM("_GTK_FRAME_EXTENTS");

    Atom lock = ATOM("_HOVERPILL_RUNNING");
    if (XGetSelectionOwner(dpy, lock)) { g_printerr("hoverpill is already running\n"); exit(0); }

    XSetWindowAttributes a = {
        .override_redirect = True, .background_pixel = 0, .border_pixel = 0,
        .colormap = XCreateColormap(dpy, root, vi.visual, AllocNone),
        .cursor = XCreateFontCursor(dpy, XC_left_ptr),
        .event_mask = ExposureMask | EnterWindowMask | LeaveWindowMask | PointerMotionMask |
                      ButtonPressMask | ButtonReleaseMask | KeyPressMask};
    win = XCreateWindow(dpy, root, 0, 0, px(PANEL_W + 2 * MARGIN), px(WIN_H + 2 * MARGIN), 0, 32, InputOutput, vi.visual,
                        CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWColormap |
                            CWCursor | CWEventMask, &a);
    XStoreName(dpy, win, "hoverpill");
    XClassHint ch = {"hoverpill", "hoverpill"};
    XSetClassHint(dpy, win, &ch);
    XSetSelectionOwner(dpy, lock, win, CurrentTime);
    long xdnd = 5;
    XChangeProperty(dpy, win, D_AWARE, XA_ATOM, 32, PropModeReplace, (unsigned char *)&xdnd, 1);
    surf = cairo_xlib_surface_create(dpy, win, vi.visual, px(PANEL_W + 2 * MARGIN), px(WIN_H + 2 * MARGIN));

    XSelectInput(dpy, root, PropertyChangeMask);
    XFixesSelectSelectionInput(dpy, win, A_CLIPBOARD, XFixesSetSelectionOwnerNotifyMask);
    XRRSelectInput(dpy, root, RRScreenChangeNotifyMask);

    GSource *s = g_source_new(&x_funcs, sizeof(GSource));
    g_source_add_unix_fd(s, ConnectionNumber(dpy), G_IO_IN | G_IO_HUP | G_IO_ERR);
    g_source_attach(s, NULL);
}

int main(int argc, char **argv) {
    if (argc == 5 && !strcmp(argv[1], "--done")) return send_done(argv + 2);
    const char *cmd = argc == 2 ? argv[1] : "";
    if (!strcmp(cmd, "--off") || !strcmp(cmd, "--toggle")) {
        gboolean was_on = send_word("off");
        if (was_on || !strcmp(cmd, "--off")) { mark_off(TRUE); return 0; }
    }
    if (!strcmp(cmd, "--type")) return !send_word("type");
    if (!g_strcmp0(g_getenv("XDG_SESSION_TYPE"), "wayland")) {
        if (!strcmp(cmd, "--login")) return 0;
        g_printerr("hoverpill is made for X11. On Wayland much of it won't work: "
                   "choose an Xorg session on the login screen.\n");
    }
    if (!strcmp(cmd, "--login")) {
        if (is_off()) return 0;
    } else if (!strcmp(cmd, "--on") || !strcmp(cmd, "--toggle")) {
        mark_off(FALSE);
        if (daemon(0, 0)) return 1; /* outlive the terminal it was typed in */
    } else if (argc > 1) {
        gboolean v = !strcmp(argv[1], "--version");
        g_print(v ? "hoverpill " VERSION "\n" : "usage: hoverpill [--on | --off | --toggle | --type | --login | --version]\n");
        return !v;
    }
    if (argc == 1) mark_off(FALSE);
    setlocale(LC_CTYPE, "");
    XSetLocaleModifiers("@im=none"); /* built-in compose only, no input method server */
    child_env = g_get_environ();
    /* keep GLib from loading desktop modules we never use */
    g_setenv("GIO_USE_VFS", "local", TRUE);
    g_setenv("GIO_MODULE_DIR", "/nonexistent", TRUE);
    g_setenv("LC_NUMERIC", "C", TRUE);
    mallopt(M_ARENA_MAX, 1);

    hist = g_ptr_array_new_with_free_func(g_free);
    pins = g_ptr_array_new_with_free_func(g_free);
    gboolean known = settings_load();
    colours_apply();
    tab_fix();
    if (g_getenv("HOVERPILL_TEST_DATE")) test_date = atoi(g_getenv("HOVERPILL_TEST_DATE"));
    if (g_getenv("HOVERPILL_TEST_HOUR")) test_hour = atoi(g_getenv("HOVERPILL_TEST_HOUR"));
    if (g_getenv("HOVERPILL_TEST_MOOD")) test_mood = atoi(g_getenv("HOVERPILL_TEST_MOOD"));
    if (g_getenv("HOVERPILL_TEST_NAP")) nap = atoi(g_getenv("HOVERPILL_TEST_NAP"));
    active_at = moved_at = g_get_monotonic_time();
    blink_at = active_at + 5 * G_USEC_PER_SEC;
    note = g_string_new(NULL);
    apps = g_ptr_array_new_with_free_func(app_free);
    ports = g_ptr_array_new_with_free_func(port_free);
    shelf = g_ptr_array_new_with_free_func(item_free);
    pins_load();
    shelf_load();
    x_init();
    load_position();
    place(TRUE);
    update_input_shape();
    XMapRaised(dpy, win);
    check_fullscreen();
    players_init();
    commands_init();
    downloads_watch(opt[S_DOWNLOADS]);
    hogs_init();
    hogs_watch(opt[S_HOGS]);
    key_grab();
    gaze_start();
    retarget();
    malloc_trim(0);
    if (!known) { settings_save(); hello(0); }
    g_main_loop_run(g_main_loop_new(NULL, FALSE));
}
