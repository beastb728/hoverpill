/* hoverpill - a tiny floating pill for X11: current song + clipboard history.
 *
 * Everything is event driven. The only timers are short animations, and a
 * once-a-second position refresh while the panel is open. */
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/shape.h>
#include <cairo-xlib.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <malloc.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdlib.h>
#include <string.h>

/* ---------- layout ---------- */
#define PILL_H 32
#define PILL_EMPTY_W 48
#define PILL_TEXT_MAX 170      /* resting */
#define PILL_TOAST_MAX 290     /* briefly, when something happens */
#define PANEL_W 340
#define PAD 14
#define ART 52
#define LIST_Y 112
#define ROW_H 28
#define MAX_HIST 6
#define MAX_PINS 6
#define WIN_H (LIST_Y + (MAX_HIST + MAX_PINS) * ROW_H + PAD)
#define MAX_CLIP (64 * 1024)
#define MAX_ART (8 * 1024 * 1024)

#define EXPAND_DELAY 160       /* ms, so a passing mouse doesn't open it */
#define COLLAPSE_DELAY 350
#define DOUBLE_CLICK 250
#define DRAG_SLOP 6

#define MPRIS "org.mpris.MediaPlayer2"
#define MPRIS_PLAYER MPRIS ".Player"
#define MPRIS_PATH "/org/mpris/MediaPlayer2"
#define PROPS "org.freedesktop.DBus.Properties"

/* ---------- state ---------- */
static Display *dpy;
static int scr, xfixes_ev, randr_ev;
static Window root, win, active_win;
static cairo_surface_t *surf;

static Atom A_CLIPBOARD, A_TARGETS, A_UTF8, A_TEXT_UTF8, A_PROP, A_PWHINT,
    A_ACTIVE, A_STATE, A_FULLSCREEN, A_WORKAREA;

static int pill_cx, pill_y;    /* pill centre x and top y, in screen pixels */
static int win_x, win_y;
static gboolean anchor_bottom, hidden;

static double cur_w = PILL_EMPTY_W, cur_h = PILL_H, openness;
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
    char *name, *owner, *title, *artist, *art;
    gint64 length;
    gboolean playing;
    guint64 stamp;
} Player;

static GDBusConnection *bus;
static GPtrArray *players;
static Player *cur;
static guint64 stamp_counter;
static gint64 position;
static char *art_url, *shown_track;
static cairo_surface_t *art_surf;
static double tint[3] = {0.09, 0.09, 0.11}, accent[3] = {0.85, 0.85, 0.9};
static int vol_steps;

enum { HIT_NONE, HIT_CARD, HIT_PREV, HIT_PLAY, HIT_NEXT, HIT_PAUSE, HIT_CLEAR,
       HIT_ROW, HIT_PIN };
typedef struct { int kind, row; } Hit;

static void retarget(void);
static void redraw(void);

/* ---------- small helpers ---------- */
static void cancel(guint *id) {
    if (*id) g_source_remove(*id);
    *id = 0;
}

static char *config_path(const char *file) {
    return g_build_filename(g_get_user_config_dir(), "hoverpill", file, NULL);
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

static int rows(void) { return pins->len + hist->len; }
static const char *row_text(int i) {
    return i < (int)pins->len ? pins->pdata[i] : hist->pdata[i - pins->len];
}
static int panel_h(void) { return LIST_Y + MAX(rows(), 1) * ROW_H + PAD - 4; }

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

static const char *pill_text(void) {
    if (toast) return toast;
    return cur && cur->title ? cur->title : NULL;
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
    pill_y = CLAMP(pill_y, my, my + mh - PILL_H);
    if (settle) anchor_bottom = pill_y + WIN_H > my + mh && pill_y > my + mh / 2;
    win_x = CLAMP(pill_cx - PANEL_W / 2, mx, mx + mw - PANEL_W);
    win_y = anchor_bottom ? pill_y + PILL_H - WIN_H : pill_y;
    XMoveWindow(dpy, win, win_x, win_y);
}

static void visible_rect(double *x, double *y, double *w, double *h) {
    *w = cur_w;
    *h = cur_h;
    *x = CLAMP(pill_cx - win_x - cur_w / 2, 0, PANEL_W - cur_w);
    *y = anchor_bottom ? WIN_H - cur_h : 0;
}

static void update_input_shape(void) {
    double x, y, w, h;
    visible_rect(&x, &y, &w, &h);
    XRectangle r = {floor(x), floor(y), ceil(w), ceil(h)};
    XShapeCombineRectangles(dpy, win, ShapeInput, 0, 0, &r, 1, ShapeSet, Unsorted);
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
}

/* ---------- hit testing ---------- */
static Hit hit_test(int wx, int wy) {
    double x0, y0, w, h;
    visible_rect(&x0, &y0, &w, &h);
    double x = wx - x0, y = wy - y0;
    if (x < 0 || y < 0 || x >= w || y >= h) return (Hit){HIT_NONE, 0};
    if (openness < 0.6) return (Hit){HIT_CARD, 0};
    if (y < 86) {
        if (cur && y >= 22 && y < 58 && x >= PANEL_W - PAD - 90 && x < PANEL_W - PAD)
            return (Hit){HIT_PREV + (int)((x - (PANEL_W - PAD - 90)) / 30), 0};
        return (Hit){HIT_CARD, 0};
    }
    if (y < LIST_Y) {
        if (x >= PANEL_W - PAD - 40) return (Hit){HIT_CLEAR, 0};
        if (x >= PANEL_W - PAD - 100) return (Hit){HIT_PAUSE, 0};
        return (Hit){HIT_NONE, 0};
    }
    int i = (y - LIST_Y) / ROW_H;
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
    if (art_surf) {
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

static void draw_panel(cairo_t *cr, Hit hot) {
    draw_art(cr, PAD, PAD, ART, 8);
    double tx = PAD + ART + 12;
    if (cur) {
        int tw = PANEL_W - PAD - 96 - tx;
        gboolean has_artist = cur->artist && *cur->artist;
        text_at(cr, cur->title ? cur->title : "Unknown", F_TITLE, tx, has_artist ? 31 : 40, tw, 1);
        if (has_artist) text_at(cr, cur->artist, F_SMALL, tx, 50, tw, 0.7);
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

    text_at(cr, toast ? toast : clip_paused ? "Clipboard (paused)" : "Clipboard",
            F_SMALL, PAD, 99, 180, 0.6);
    text_at(cr, clip_paused ? "Resume" : "Pause", F_SMALL, PANEL_W - PAD - 88, 99, 0,
            hot.kind == HIT_PAUSE ? 1 : 0.6);
    text_at(cr, "Clear", F_SMALL, PANEL_W - PAD - 32, 99, 0, hot.kind == HIT_CLEAR ? 1 : 0.6);

    if (!rows())
        text_at(cr, "Copied text will show up here", F_PILL, PAD, LIST_Y + ROW_H / 2, 0, 0.5);
    for (int i = 0; i < rows(); i++) {
        double y = LIST_Y + i * ROW_H;
        gboolean on = (hot.kind == HIT_ROW || hot.kind == HIT_PIN) && hot.row == i;
        gboolean pinned = i < (int)pins->len;
        if (on) {
            rrect(cr, 6, y, PANEL_W - 12, ROW_H, 8);
            cairo_set_source_rgba(cr, 1, 1, 1, 0.1);
            cairo_fill(cr);
        }
        g_autofree char *p = preview(row_text(i));
        text_at(cr, p, F_PILL, PAD, y + ROW_H / 2, PANEL_W - PAD - 44, 0.95);
        if (pinned || on)
            draw_pin(cr, PANEL_W - 24, y + ROW_H / 2 - 2, pinned,
                     on && hot.kind == HIT_PIN ? 1 : 0.65);
    }
}

static void draw_pill(cairo_t *cr, double w) {
    const char *t = pill_text();
    if (!t) {
        for (int i = -1; i <= 1; i++) {
            cairo_arc(cr, w / 2 + i * 8, PILL_H / 2, 2, 0, 2 * G_PI);
            cairo_set_source_rgba(cr, 1, 1, 1, 0.6);
            cairo_fill(cr);
        }
        return;
    }
    draw_art(cr, 5, 5, 22, 11);
    text_at(cr, t, F_PILL, 35, PILL_H / 2, MAX(1, (int)w - 35 - 12),
            cur && !cur->playing && !toast ? 0.6 : 0.95);
}

static void draw(void) {
    if (hidden) return;
    double x, y, w, h;
    visible_rect(&x, &y, &w, &h);
    Hit hot = inside ? hit_test(mouse_x, mouse_y) : (Hit){HIT_NONE, 0};

    cairo_t *cr = cairo_create(surf);
    cairo_push_group(cr);
    rrect(cr, x, y, w, h, 16 + 2 * openness);
    cairo_clip_preserve(cr);
    cairo_set_source_rgba(cr, tint[0], tint[1], tint[2], 0.78 + 0.14 * openness);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.16);
    cairo_set_line_width(cr, 2);
    cairo_stroke(cr);

    cairo_translate(cr, x, y);
    if (openness < 0.5) {
        cairo_push_group(cr);
        draw_pill(cr, w);
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, 1 - openness * 2);
    }
    if (openness > 0.3) {
        cairo_translate(cr, (w - PANEL_W) / 2, 0);
        cairo_push_group(cr);
        draw_panel(cr, hot);
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, (openness - 0.3) / 0.7);
    }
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
    const char *t = pill_text();
    *h = PILL_H;
    *w = t ? 35 + MIN(text_width(t, F_PILL) + 2, toast ? PILL_TOAST_MAX : PILL_TEXT_MAX) + 12
           : PILL_EMPTY_W;
}

static double target_w, target_h;
static gboolean anim_cb(gpointer u) {
    (void)u;
    double to = expanded ? 1 : 0;
    cur_w += (target_w - cur_w) * 0.28;
    cur_h += (target_h - cur_h) * 0.28;
    openness += (to - openness) * 0.28;
    gboolean done = fabs(target_w - cur_w) < 0.5 && fabs(target_h - cur_h) < 0.5 &&
                    fabs(to - openness) < 0.01;
    if (done) { cur_w = target_w; cur_h = target_h; openness = to; }
    update_input_shape();
    draw();
    if (done) anim_id = 0;
    return done ? G_SOURCE_REMOVE : G_SOURCE_CONTINUE;
}

static void retarget(void) {
    targets(&target_w, &target_h);
    if (hidden) {
        cancel(&anim_id);
        cur_w = target_w; cur_h = target_h; openness = expanded ? 1 : 0;
        update_input_shape();
    } else if (!anim_id) {
        anim_id = g_timeout_add(16, anim_cb, NULL);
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

/* ---------- media players (MPRIS) ---------- */
static void player_free(gpointer p) {
    Player *pl = p;
    g_free(pl->name); g_free(pl->owner); g_free(pl->title);
    g_free(pl->artist); g_free(pl->art);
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
    tint[0] = tint[1] = 0.09; tint[2] = 0.11;
    accent[0] = accent[1] = 0.85; accent[2] = 0.9;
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
        tint[c] = 0.05 + 0.2 * v;         /* dark, so white text stays readable */
        accent[c] = 0.35 + 0.65 * v;
    }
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

static void got_position(GObject *src, GAsyncResult *res, gpointer u) {
    (void)u;
    g_autoptr(GVariant) r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);
    if (!r) return;
    g_autoptr(GVariant) v = NULL;
    g_variant_get(r, "(v)", &v);
    if (g_variant_is_of_type(v, G_VARIANT_TYPE_INT64)) position = g_variant_get_int64(v);
    redraw();
}

static gboolean tick(gpointer u) {
    (void)u;
    if (cur)
        g_dbus_connection_call(bus, cur->name, MPRIS_PATH, PROPS, "Get",
                               g_variant_new("(ss)", MPRIS_PLAYER, "Position"),
                               G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000,
                               NULL, got_position, NULL);
    return G_SOURCE_CONTINUE;
}

static void choose_player(void) {
    Player *best = NULL;
    for (guint i = 0; i < players->len; i++) {
        Player *p = players->pdata[i];
        if (!p->title || !*p->title) continue;
        if (!best || p->playing > best->playing ||
            (p->playing == best->playing && p->stamp > best->stamp))
            best = p;
    }
    cur = best;
    load_art(cur ? cur->art : NULL);
    g_autofree char *track = cur ? g_strconcat(cur->title, "\n", cur->artist, NULL) : NULL;
    if (g_strcmp0(track, shown_track)) {
        position = 0;
        g_free(shown_track);
        shown_track = g_steal_pointer(&track);
        if (cur && cur->playing && !expanded)
            show_toast(cur->artist && *cur->artist
                           ? g_strdup_printf("%s  ·  %s", cur->title, cur->artist)
                           : g_strdup(cur->title), 3500);
    }
    if (expanded) tick(NULL);
    retarget();
    redraw();
}

static void apply_props(Player *p, GVariant *dict) {
    const char *status;
    if (g_variant_lookup(dict, "PlaybackStatus", "&s", &status)) {
        gboolean now = !strcmp(status, "Playing");
        if (now && !p->playing) p->stamp = ++stamp_counter;
        p->playing = now;
    }
    g_autoptr(GVariant) md = g_variant_lookup_value(dict, "Metadata", G_VARIANT_TYPE_VARDICT);
    if (!md) return;
    g_clear_pointer(&p->title, g_free);
    g_clear_pointer(&p->artist, g_free);
    g_clear_pointer(&p->art, g_free);
    p->length = 0;
    g_autofree char *title = NULL;
    if (g_variant_lookup(md, "xesam:title", "s", &title)) p->title = preview(title);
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

static void set_player_owner(const char *name, const char *owner) {
    if (!g_str_has_prefix(name, MPRIS ".") || !strcmp(name, MPRIS ".playerctld")) return;
    Player *p = find_player(name, NULL);
    if (!owner || !*owner) {
        if (!p) return;
        if (p == cur) cur = NULL;
        g_ptr_array_remove(players, p);
        choose_player();
        return;
    }
    if (!p) {
        p = g_new0(Player, 1);
        p->name = g_strdup(name);
        g_ptr_array_add(players, p);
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

static void player_call(const char *method) {
    if (cur)
        g_dbus_connection_call(bus, cur->name, MPRIS_PATH, MPRIS_PLAYER, method, NULL, NULL,
                               G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, NULL, NULL, NULL);
}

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
static gboolean volume_flush(gpointer u) {
    (void)u;
    vol_id = 0;
    int steps = vol_steps;
    vol_steps = 0;
    g_autofree char *out = NULL;
    char *get[] = {"pactl", "get-sink-volume", "@DEFAULT_SINK@", NULL};
    if (!g_spawn_sync(NULL, get, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL,
                      NULL, &out, NULL, NULL, NULL) || !out) return G_SOURCE_REMOVE;
    char *pct = strchr(out, '%');
    if (!pct) return G_SOURCE_REMOVE;
    while (pct > out && g_ascii_isdigit(pct[-1])) pct--;
    int now = atoi(pct), v = now + steps * 5;
    v = steps > 0 ? MIN(v, MAX(now, 100)) : MAX(v, 0); /* never boosts past 100% */
    g_autofree char *arg = g_strdup_printf("%d%%", v);
    char *set[] = {"pactl", "set-sink-volume", "@DEFAULT_SINK@", arg, NULL};
    g_spawn_async(NULL, set, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
    show_toast(g_strdup_printf("Volume %d%%", v), 1200);
    return G_SOURCE_REMOVE;
}

/* ---------- clipboard ---------- */
static int index_of(GPtrArray *a, const char *s) {
    for (guint i = 0; i < a->len; i++)
        if (!strcmp(a->pdata[i], s)) return i;
    return -1;
}

static void hist_add(const char *s) {
    int i = index_of(hist, s);
    if (i >= 0) g_ptr_array_remove_index(hist, i);
    g_ptr_array_insert(hist, 0, g_strdup(s));
    if (hist->len > MAX_HIST) g_ptr_array_set_size(hist, MAX_HIST);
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

static void copy_row(int row, Time t) {
    g_free(owned_text);
    owned_text = g_strdup(row_text(row));
    XSetSelectionOwner(dpy, A_CLIPBOARD, win, t);
    if (XGetSelectionOwner(dpy, A_CLIPBOARD) == win) show_toast(g_strdup("Copied"), 1200);
}

static void serve_selection(XSelectionRequestEvent *r) {
    XSelectionEvent e = {.type = SelectionNotify, .requestor = r->requestor,
                         .selection = r->selection, .target = r->target,
                         .property = None, .time = r->time};
    Atom prop = r->property ? r->property : r->target;
    if (owned_text && r->target == A_TARGETS) {
        Atom t[] = {A_TARGETS, A_UTF8, A_TEXT_UTF8};
        XChangeProperty(dpy, r->requestor, prop, XA_ATOM, 32, PropModeReplace,
                        (unsigned char *)t, G_N_ELEMENTS(t));
        e.property = prop;
    } else if (owned_text && (r->target == A_UTF8 || r->target == A_TEXT_UTF8)) {
        XChangeProperty(dpy, r->requestor, prop, r->target, 8, PropModeReplace,
                        (unsigned char *)owned_text, strlen(owned_text));
        e.property = prop;
    }
    XSendEvent(dpy, r->requestor, False, 0, (XEvent *)&e);
}

static void receive_selection(XSelectionEvent *e) {
    if (e->property == None) return;
    Atom type; int fmt; unsigned long n, left; unsigned char *d = NULL;
    if (XGetWindowProperty(dpy, win, A_PROP, 0, MAX_CLIP / 4, False, AnyPropertyType, &type,
                           &fmt, &n, &left, &d) != Success || !d) return;
    if (e->target == A_TARGETS && type == XA_ATOM && fmt == 32) {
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
    expanded = TRUE;
    tick(NULL);
    if (!tick_id) tick_id = g_timeout_add_seconds(1, tick, NULL);
    retarget();
    return G_SOURCE_REMOVE;
}
static gboolean do_collapse(gpointer u) {
    (void)u;
    hover_id = 0;
    expanded = FALSE;
    cancel(&tick_id);
    retarget();
    return G_SOURCE_REMOVE;
}
static void hover(gboolean in) {
    inside = in;
    cancel(&hover_id);
    if (in != expanded)
        hover_id = g_timeout_add(in ? EXPAND_DELAY : COLLAPSE_DELAY, in ? do_expand : do_collapse, NULL);
    redraw();
}

static gboolean single_click(gpointer u) {
    (void)u;
    click_id = 0;
    player_call("PlayPause");
    return G_SOURCE_REMOVE;
}

static void on_click(Hit h, Time t) {
    switch (h.kind) {
    case HIT_CARD:
        if (click_id) { cancel(&click_id); player_call("Next"); }
        else click_id = g_timeout_add(DOUBLE_CLICK, single_click, NULL);
        break;
    case HIT_PREV: player_call("Previous"); break;
    case HIT_PLAY: player_call("PlayPause"); break;
    case HIT_NEXT: player_call("Next"); break;
    case HIT_PAUSE: clip_paused = !clip_paused; break;
    case HIT_CLEAR: g_ptr_array_set_size(hist, 0); retarget(); break;
    case HIT_ROW: copy_row(h.row, t); break;
    case HIT_PIN: toggle_pin(h.row); break;
    }
    redraw();
}

/* ---------- X plumbing ---------- */
static void check_fullscreen(void) {
    Atom type; int fmt; unsigned long n, left; unsigned char *d = NULL;
    Window w = None;
    if (XGetWindowProperty(dpy, root, A_ACTIVE, 0, 1, False, AnyPropertyType, &type, &fmt, &n,
                           &left, &d) == Success && d && n && fmt == 32) w = *(Window *)d;
    if (d) XFree(d);
    if (w != active_win) {
        if (active_win) XSelectInput(dpy, active_win, NoEventMask);
        if (w && w != root && w != win) XSelectInput(dpy, w, PropertyChangeMask);
        active_win = w;
    }
    gboolean full = FALSE;
    d = NULL;
    if (w && XGetWindowProperty(dpy, w, A_STATE, 0, 32, False, XA_ATOM, &type, &fmt, &n, &left,
                                &d) == Success && d)
        for (unsigned long i = 0; i < n; i++) full |= ((Atom *)d)[i] == A_FULLSCREEN;
    if (d) XFree(d);
    if (full == hidden) return;
    hidden = full;
    if (full) {
        XUnmapWindow(dpy, win);
        if (expanded || hover_id) { inside = FALSE; cancel(&hover_id); do_collapse(NULL); }
    } else {
        XMapRaised(dpy, win);
        retarget();
    }
}

static void on_event(XEvent *e) {
    if (e->type == xfixes_ev + XFixesSelectionNotify) {
        XFixesSelectionNotifyEvent *s = (XFixesSelectionNotifyEvent *)e;
        if (s->owner && s->owner != win && !clip_paused)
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
        if (pressed) {
            int dx = e->xmotion.x_root - press_rx, dy = e->xmotion.y_root - press_ry;
            if (!dragging && hypot(dx, dy) > DRAG_SLOP) dragging = TRUE;
            if (dragging) {
                pill_cx = press_cx + dx;
                pill_y = press_py + dy;
                place(FALSE);
                update_input_shape();
            }
        }
        if (expanded || dragging) redraw();
        break;
    case ButtonPress:
        if (e->xbutton.button == 1) {
            pressed = TRUE;
            dragging = FALSE;
            press_rx = e->xbutton.x_root; press_ry = e->xbutton.y_root;
            press_cx = pill_cx; press_py = pill_y;
        } else if (e->xbutton.button == 4 || e->xbutton.button == 5) {
            if (hit_test(e->xbutton.x, e->xbutton.y).kind <= HIT_NEXT) {
                vol_steps += e->xbutton.button == 4 ? 1 : -1;
                if (!vol_id) vol_id = g_timeout_add(40, volume_flush, NULL);
            }
        }
        break;
    case ButtonRelease:
        if (e->xbutton.button != 1 || !pressed) break;
        pressed = FALSE;
        if (dragging) {
            dragging = FALSE;
            place(TRUE);
            update_input_shape();
            g_autofree char *s = g_strdup_printf("%d %d\n", pill_cx, pill_y);
            save_file("position", s);
        } else {
            on_click(hit_test(e->xbutton.x, e->xbutton.y), e->xbutton.time);
        }
        { /* the pointer may have ended up outside while the button was down */
            Window r, c; int rx, ry, wx, wy; unsigned m;
            XQueryPointer(dpy, win, &r, &c, &rx, &ry, &wx, &wy, &m);
            mouse_x = wx; mouse_y = wy;
            double x, y, w, h;
            visible_rect(&x, &y, &w, &h);
            gboolean in = wx >= x && wx < x + w && wy >= y && wy < y + h;
            if (in != inside || !in) hover(in);
            redraw();
        }
        break;
    case SelectionRequest: serve_selection(&e->xselectionrequest); break;
    case SelectionNotify: receive_selection(&e->xselection); break;
    case SelectionClear: g_clear_pointer(&owned_text, g_free); break;
    case PropertyNotify:
        if (e->xproperty.atom == A_ACTIVE || e->xproperty.atom == A_STATE) check_fullscreen();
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
        on_event(&e);
    }
    return G_SOURCE_CONTINUE;
}
static GSourceFuncs x_funcs = {.prepare = x_prepare, .check = x_check, .dispatch = x_dispatch};

/* Other apps' windows can vanish while we look at them; that's fine. */
static int x_error(Display *d, XErrorEvent *e) { (void)d; (void)e; return 0; }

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
    A_PWHINT = ATOM("x-kde-passwordManagerHint"); A_ACTIVE = ATOM("_NET_ACTIVE_WINDOW");
    A_STATE = ATOM("_NET_WM_STATE"); A_FULLSCREEN = ATOM("_NET_WM_STATE_FULLSCREEN");
    A_WORKAREA = ATOM("_NET_WORKAREA");

    Atom lock = ATOM("_HOVERPILL_RUNNING");
    if (XGetSelectionOwner(dpy, lock)) { g_printerr("hoverpill is already running\n"); exit(0); }

    XSetWindowAttributes a = {
        .override_redirect = True, .background_pixel = 0, .border_pixel = 0,
        .colormap = XCreateColormap(dpy, root, vi.visual, AllocNone),
        .cursor = XCreateFontCursor(dpy, XC_left_ptr),
        .event_mask = ExposureMask | EnterWindowMask | LeaveWindowMask | PointerMotionMask |
                      ButtonPressMask | ButtonReleaseMask};
    win = XCreateWindow(dpy, root, 0, 0, PANEL_W, WIN_H, 0, 32, InputOutput, vi.visual,
                        CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWColormap |
                            CWCursor | CWEventMask, &a);
    XStoreName(dpy, win, "hoverpill");
    XClassHint ch = {"hoverpill", "hoverpill"};
    XSetClassHint(dpy, win, &ch);
    XSetSelectionOwner(dpy, lock, win, CurrentTime);
    surf = cairo_xlib_surface_create(dpy, win, vi.visual, PANEL_W, WIN_H);

    XSelectInput(dpy, root, PropertyChangeMask);
    XFixesSelectSelectionInput(dpy, win, A_CLIPBOARD, XFixesSetSelectionOwnerNotifyMask);
    XRRSelectInput(dpy, root, RRScreenChangeNotifyMask);

    GSource *s = g_source_new(&x_funcs, sizeof(GSource));
    g_source_add_unix_fd(s, ConnectionNumber(dpy), G_IO_IN | G_IO_HUP | G_IO_ERR);
    g_source_attach(s, NULL);
}

int main(int argc, char **argv) {
    if (argc > 1) {
        gboolean v = !strcmp(argv[1], "--version");
        g_print(v ? "hoverpill " VERSION "\n" : "usage: hoverpill [--version]\n");
        return !v;
    }
    /* keep GLib from loading desktop modules we never use */
    g_setenv("GIO_USE_VFS", "local", TRUE);
    g_setenv("GIO_MODULE_DIR", "/nonexistent", TRUE);
    g_setenv("LC_NUMERIC", "C", TRUE);
    mallopt(M_ARENA_MAX, 1);

    hist = g_ptr_array_new_with_free_func(g_free);
    pins = g_ptr_array_new_with_free_func(g_free);
    pins_load();
    x_init();
    load_position();
    place(TRUE);
    update_input_shape();
    XMapRaised(dpy, win);
    check_fullscreen();
    players_init();
    retarget();
    malloc_trim(0);
    g_main_loop_run(g_main_loop_new(NULL, FALSE));
}
