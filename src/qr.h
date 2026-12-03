/* A QR encoder for one size only: version 4, low error correction, up to 78 bytes.
 * That is enough for a local link, and one fixed size keeps it tiny. */
#include <glib.h>
#include <string.h>

#define QR_SIZE 33
#define QR_MAX 78
#define QR_DATA 80
#define QR_ECC 20

static guint8 qr_mul(guint8 a, guint8 b) { /* in GF(256), as the standard defines it */
    int r = 0;
    for (int i = 7; i >= 0; i--) {
        r = (r << 1) ^ ((r >> 7) * 0x11D);
        r ^= ((b >> i) & 1) * a;
    }
    return r;
}

/* Fills m with 1 for dark modules. FALSE if the text is too long. */
static gboolean qr_encode(const char *text, guint8 m[QR_SIZE][QR_SIZE]) {
    gsize len = strlen(text);
    if (len > QR_MAX) return FALSE;
    guint8 code[QR_DATA + QR_ECC] = {0}, gen[QR_ECC] = {0}, fixed[QR_SIZE][QR_SIZE];
    memset(m, 0, QR_SIZE * QR_SIZE);
    memset(fixed, 0, sizeof fixed);

    /* byte mode (0100), an 8-bit length, the text, a zero nibble: all shifted by 4 bits */
    code[0] = 0x40 | len >> 4;
    code[1] = (len & 15) << 4;
    for (gsize i = 0; i < len; i++) {
        code[i + 1] |= (guint8)text[i] >> 4;
        code[i + 2] |= (text[i] & 15) << 4;
    }
    for (gsize i = len + 2, pad = 0; i < QR_DATA; i++, pad ^= 1) code[i] = pad ? 0x11 : 0xEC;

    /* Reed-Solomon: the remainder of the data divided by (x-1)(x-2)(x-4)... */
    guint8 root = 1, *r = code + QR_DATA;
    gen[QR_ECC - 1] = 1;
    for (int i = 0; i < QR_ECC; i++, root = qr_mul(root, 2))
        for (int j = 0; j < QR_ECC; j++) {
            gen[j] = qr_mul(gen[j], root);
            if (j + 1 < QR_ECC) gen[j] ^= gen[j + 1];
        }
    for (int i = 0; i < QR_DATA; i++) {
        guint8 f = code[i] ^ r[0];
        memmove(r, r + 1, QR_ECC - 1);
        r[QR_ECC - 1] = 0;
        for (int j = 0; j < QR_ECC; j++) r[j] ^= qr_mul(gen[j], f);
    }

#define QR_SET(y, x, v) (m[y][x] = (v), fixed[y][x] = 1)
    for (int i = 0; i < QR_SIZE; i++) { QR_SET(6, i, i % 2 == 0); QR_SET(i, 6, i % 2 == 0); }
    const int corner[3][2] = {{3, 3}, {3, QR_SIZE - 4}, {QR_SIZE - 4, 3}};
    for (int c = 0; c < 3; c++)
        for (int dy = -4; dy <= 4; dy++)
            for (int dx = -4; dx <= 4; dx++) {
                int y = corner[c][0] + dy, x = corner[c][1] + dx, d = MAX(ABS(dx), ABS(dy));
                if (y >= 0 && y < QR_SIZE && x >= 0 && x < QR_SIZE) QR_SET(y, x, d != 2 && d != 4);
            }
    for (int dy = -2; dy <= 2; dy++)
        for (int dx = -2; dx <= 2; dx++) QR_SET(26 + dy, 26 + dx, MAX(ABS(dx), ABS(dy)) != 1);

    int format = 1 << 3, f = format; /* low correction, mask 0 */
    for (int i = 0; i < 10; i++) f = (f << 1) ^ ((f >> 9) * 0x537);
    format = (format << 10 | f) ^ 0x5412;
#define QR_BIT(i) ((format >> (i)) & 1)
    for (int i = 0; i <= 5; i++) QR_SET(i, 8, QR_BIT(i));
    QR_SET(7, 8, QR_BIT(6)); QR_SET(8, 8, QR_BIT(7)); QR_SET(8, 7, QR_BIT(8));
    for (int i = 9; i < 15; i++) QR_SET(8, 14 - i, QR_BIT(i));
    for (int i = 0; i < 8; i++) QR_SET(8, QR_SIZE - 1 - i, QR_BIT(i));
    for (int i = 8; i < 15; i++) QR_SET(QR_SIZE - 15 + i, 8, QR_BIT(i));
    QR_SET(QR_SIZE - 8, 8, 1);

    int bit = 0; /* data snakes up and down in two-wide columns from the right */
    for (int right = QR_SIZE - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int v = 0; v < QR_SIZE; v++)
            for (int j = 0; j < 2; j++) {
                int x = right - j, y = (right + 1) & 2 ? v : QR_SIZE - 1 - v;
                if (fixed[y][x]) continue;
                int dark = bit < (QR_DATA + QR_ECC) * 8 ? code[bit >> 3] >> (7 - (bit & 7)) & 1 : 0;
                bit++;
                m[y][x] = dark ^ ((x + y) % 2 == 0);
            }
    }
    return TRUE;
}
