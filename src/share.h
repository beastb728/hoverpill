/* Serves a few files, or some text, to a phone on the same network, or takes files from it. Exists
 * only while a QR code is showing. Plain HTTP: anyone who has the random address can fetch it until then. */
#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <gio/gunixinputstream.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

typedef struct {
    char *token, *text, *into; /* into: a folder to receive files in, instead of sending */
    GStrv paths;
    GSourceFunc sent;          /* given the new file's path when receiving */
} Share;

static GSocketService *share_service;

static void share_free(gpointer p, GClosure *c) {
    (void)c;
    Share *s = p;
    g_free(s->token);
    g_free(s->text);
    g_free(s->into);
    g_strfreev(s->paths);
    g_free(s);
}

static void share_head(GOutputStream *out, const char *status, const char *type, goffset len,
                       const char *extra) {
    g_autofree char *h = g_strdup_printf(
        "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %" G_GOFFSET_FORMAT "\r\n%s"
        "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n",
        status, type, len, extra);
    g_output_stream_write_all(out, h, strlen(h), NULL, NULL, NULL);
}

static void share_page(GOutputStream *out, const char *status, const char *body, gboolean head) {
    g_autofree char *page = g_strdup_printf(
        "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'>"
        "<title>hoverpill</title><style>body{font:18px sans-serif;background:#16161c;color:#eee;"
        "padding:16px}a,button{display:block;width:100%%;box-sizing:border-box;margin:10px 0;"
        "padding:16px;border:0;border-radius:12px;background:#33333f;color:#fff;font:inherit;"
        "text-decoration:none;overflow-wrap:anywhere}textarea{width:100%%;box-sizing:border-box;"
        "height:50vh;font:16px monospace;border-radius:12px;padding:12px}</style>%s", body);
    share_head(out, status, "text/html; charset=utf-8", strlen(page), "");
    if (!head) g_output_stream_write_all(out, page, strlen(page), NULL, NULL, NULL);
}

static void share_file(Share *s, GOutputStream *out, const char *path, gboolean head) {
    struct stat st;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode)) {
        if (fd >= 0) close(fd);
        share_page(out, "404 Not Found", "That file is gone.", head);
        return;
    }
    g_autofree char *base = g_path_get_basename(path);
    g_autofree char *name = g_uri_escape_string(base, NULL, FALSE);
    g_autofree char *extra = g_strdup_printf(
        "Content-Disposition: attachment; filename*=UTF-8''%s\r\n", name);
    share_head(out, "200 OK", "application/octet-stream", st.st_size, extra);
    g_autoptr(GInputStream) in = g_unix_input_stream_new(fd, TRUE);
    if (!head && g_output_stream_splice(out, in, G_OUTPUT_STREAM_SPLICE_NONE, NULL, NULL) == st.st_size)
        g_idle_add(s->sent, NULL); /* back to the main thread */
}

/* A name from outside, made safe: one plain file name, not hidden. */
static char *share_name(const char *escaped, gsize len) {
    g_autofree char *raw = g_strndup(escaped, len), *name = g_uri_unescape_string(raw, NULL);
    g_autofree char *ok = g_utf8_make_valid(name ? name : "", -1);
    for (char *c = ok; *c; c++) if (*c == '/' || *c == '\\' || g_ascii_iscntrl(*c)) *c = '_';
    char *start = ok;
    while (*start == '.' || *start == ' ') start++;
    gsize n = strlen(start);
    if (n > 180) for (start += n - 180; (*start & 0xC0) == 0x80;) start++; /* the end has the extension */
    return g_strdup(*start ? start : "file");
}

static int share_create(const char *dir, const char *name, char **path) { /* never overwrites */
    const char *dot = strrchr(name, '.');
    int stem = dot && dot > name ? dot - name : (int)strlen(name);
    for (int i = 1; i < 1000; i++) {
        g_autofree char *tail = i > 1 ? g_strdup_printf("-%d", i) : g_strdup("");
        g_autofree char *full = g_strdup_printf("%s/%.*s%s%s", dir, stem, name, tail, name + stem);
        int fd = open(full, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0644);
        if (fd >= 0) { *path = g_steal_pointer(&full); return fd; }
        if (errno != EEXIST) return -1;
    }
    return -1;
}

/* head is the request so far; its body starts at body and n bytes of that are here already. */
static void share_take(Share *s, GInputStream *in, GOutputStream *out, const char *name, gsize name_len,
                       const char *head, const char *body, gsize n) {
    g_autofree char *low = g_ascii_strdown(head, body - head), *path = NULL;
    char *len = strstr(low, "\r\ncontent-length:");
    struct statvfs disk;
    guint64 left = len ? g_ascii_strtoull(len + 17, NULL, 10) : 0, spare = 200 << 20;
    if (!len || n > left) { share_page(out, "400 Bad Request", "That didn't work.", FALSE); return; }
    g_mkdir_with_parents(s->into, 0755);
    if (statvfs(s->into, &disk) || (guint64)disk.f_bavail * disk.f_frsize < spare ||
        left > (guint64)disk.f_bavail * disk.f_frsize - spare) {
        share_page(out, "507 Insufficient Storage", "Not enough space.", FALSE);
        return;
    }
    g_autofree char *safe = share_name(name, name_len);
    int fd = share_create(s->into, safe, &path);
    gboolean ok = fd >= 0 && write(fd, body, n) == (gssize)n;
    g_autofree char *buf = g_malloc(65536);
    for (left -= n; ok && left;) {
        gssize got = g_input_stream_read(in, buf, MIN(left, 65536), NULL, NULL);
        ok = got > 0 && write(fd, buf, got) == got;
        if (ok) left -= got;
    }
    if (fd >= 0 && close(fd)) ok = FALSE;
    if (!ok && path) unlink(path);
    share_page(out, ok ? "200 OK" : "500 Internal Server Error", ok ? "Got it" : "That didn't work.", FALSE);
    if (ok) g_idle_add(s->sent, g_steal_pointer(&path)); /* back to the main thread, which frees it */
}

static const char share_form[] = "<h3>Send to your computer</h3><input id=f type=file multiple hidden>"
    "<button onclick='f.click()'>Choose photos or files</button><p id=p></p><script>"
    "f.onchange=async()=>{let a=[...f.files],k=0;for(const x of a){k++;"
    "const ok=await new Promise(done=>{const r=new XMLHttpRequest;"
    "r.open('POST',location.pathname+'/'+encodeURIComponent(x.name));"
    "r.upload.onprogress=e=>p.textContent='Sending '+k+' of '+a.length+': '+Math.round(100*e.loaded/(e.total||1))+'%';"
    "r.onload=()=>done(r.status==200);r.onerror=()=>done(false);r.send(x)});"
    "if(!ok){p.textContent='Could not send '+x.name;return}}"
    "p.textContent='Sent '+a.length+(a.length>1?' files':' file')+'. You can choose more.';f.value=''}</script>";

/* Runs in its own short-lived thread, and only reads from s. */
static gboolean share_serve(GThreadedSocketService *svc, GSocketConnection *c, GObject *src, gpointer p) {
    (void)svc; (void)src;
    Share *s = p;
    char req[4096];
    gsize n = 0;
    GInputStream *in = g_io_stream_get_input_stream(G_IO_STREAM(c));
    GOutputStream *out = g_io_stream_get_output_stream(G_IO_STREAM(c));
    g_socket_set_timeout(g_socket_connection_get_socket(c), 30);
    for (;;) {
        gssize got = g_input_stream_read(in, req + n, sizeof req - 1 - n, NULL, NULL);
        if (got <= 0) return TRUE;
        n += got;
        req[n] = 0;
        if (strstr(req, "\r\n\r\n")) break;
        if (n == sizeof req - 1) return TRUE;
    }
    gboolean head = g_str_has_prefix(req, "HEAD /");
    gboolean post = s->into && g_str_has_prefix(req, "POST /");
    char *path = head || post ? req + 6 : g_str_has_prefix(req, "GET /") ? req + 5 : NULL;
    gsize tl = strlen(s->token);
    if (!path || strncmp(path, s->token, tl) || (path[tl] != ' ' && path[tl] != '/')) {
        share_page(out, "404 Not Found", "Nothing here.", head);
        return TRUE;
    }
    if (post) {
        char *name = path + tl + (path[tl] == '/'), *body = strstr(req, "\r\n\r\n") + 4;
        share_take(s, in, out, name, strcspn(name, " ?\r\n"), req, body, req + n - body);
        return TRUE;
    }
    if (s->into) { share_page(out, "200 OK", share_form, head); return TRUE; }
    if (s->text) {
        g_autofree char *safe = g_markup_escape_text(s->text, -1);
        g_autofree char *body = g_strdup_printf("<textarea id=t>%s</textarea><button onclick=\"t.select();"
            "document.execCommand('copy');this.textContent='Copied'\">Copy</button>", safe);
        share_page(out, "200 OK", body, head);
        if (!head) g_idle_add(s->sent, NULL);
        return TRUE;
    }
    guint count = g_strv_length(s->paths);
    if (count == 1) { share_file(s, out, s->paths[0], head); return TRUE; }
    if (path[tl] == '/' && g_ascii_isdigit(path[tl + 1])) {
        guint64 i = g_ascii_strtoull(path + tl + 1, NULL, 10);
        if (i < count) share_file(s, out, s->paths[i], head);
        else share_page(out, "404 Not Found", "Nothing here.", head);
        return TRUE;
    }
    g_autoptr(GString) list = g_string_new(NULL);
    for (guint i = 0; i < count; i++) {
        g_autofree char *shown = g_filename_display_basename(s->paths[i]);
        g_autofree char *safe = g_markup_escape_text(shown, -1);
        g_string_append_printf(list, "<a href='/%s/%u'>%s</a>", s->token, i, safe);
    }
    share_page(out, "200 OK", list->str, head);
    return TRUE;
}

static void share_stop(void) { /* downloads already running carry on */
    if (!share_service) return;
    g_socket_service_stop(share_service);
    g_socket_listener_close(G_SOCKET_LISTENER(share_service));
    g_clear_object(&share_service);
}

/* This machine's address on the network, found without sending anything. */
static char *share_address(void) {
    g_autoptr(GSocket) s = g_socket_new(G_SOCKET_FAMILY_IPV4, G_SOCKET_TYPE_DATAGRAM,
                                        G_SOCKET_PROTOCOL_UDP, NULL);
    g_autoptr(GSocketAddress) far = g_inet_socket_address_new_from_string("192.0.2.1", 9);
    if (!s || !g_socket_connect(s, far, NULL, NULL)) return NULL;
    g_autoptr(GSocketAddress) own = g_socket_get_local_address(s, NULL);
    return own ? g_inet_address_to_string(g_inet_socket_address_get_address(G_INET_SOCKET_ADDRESS(own)))
               : NULL;
}

/* Shares text, or files if text is NULL, or takes files if into is a folder. Returns the address to open, or NULL without a network. */
static char *share_start(GStrv paths, const char *text, const char *into, GSourceFunc sent) {
    share_stop();
    g_autofree char *ip = share_address();
    if (!ip) return NULL;
    guint8 raw[12];
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    gboolean random = fd >= 0 && read(fd, raw, sizeof raw) == sizeof raw;
    if (fd >= 0) close(fd);
    if (!random) return NULL;

    g_autoptr(GSocketAddress) addr = g_inet_socket_address_new_from_string(ip, 0);
    g_autoptr(GSocketAddress) bound = NULL;
    share_service = g_threaded_socket_service_new(6);
    if (!g_socket_listener_add_address(G_SOCKET_LISTENER(share_service), addr, G_SOCKET_TYPE_STREAM,
                                       G_SOCKET_PROTOCOL_TCP, NULL, &bound, NULL)) {
        share_stop();
        return NULL;
    }
    Share *s = g_new0(Share, 1);
    s->token = g_base64_encode(raw, sizeof raw);
    g_strdelimit(s->token, "+", '-');
    g_strdelimit(s->token, "/", '_');
    s->text = g_strdup(text);
    s->into = g_strdup(into);
    s->paths = text || into ? NULL : g_strdupv(paths);
    s->sent = sent;
    char *url = g_strdup_printf("http://%s:%u/%s", ip,
                                g_inet_socket_address_get_port(G_INET_SOCKET_ADDRESS(bound)), s->token);
    g_signal_connect_data(share_service, "run", G_CALLBACK(share_serve), s, share_free, 0);
    return url;
}
