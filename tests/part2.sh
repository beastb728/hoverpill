# The second half of tests/run.sh, which sources this. Coordinates: panel x 280..620 from y 8,
# rows from y 154 and 28px apart, a row's "more" dots at x 570.
kill $PILL 2>/dev/null; wait $PILL 2>/dev/null
mkdir -p "$XDG_CONFIG_HOME/hoverpill" "$HOME/pics" "$HOME/.local/share/applications"; : > "$SET"
export HOVERPILL_TEST_URL=$OUT/url
P=$HOME/pics
gcc -Isrc tests/unit.c -o "$OUT/unit" $(pkg-config --cflags --libs glib-2.0) -lm
ok "calculator and guesses"           '"$OUT/unit" > "$OUT/unit.log"'
shelve() { # puts files on the shelf by dragging them from the GTK app, then opens the panel
    away 0.5
    NO_AT_BRIDGE=1 GIO_USE_VFS=local python3 tests/drag_app.py "$@" >> "$OUT/drag.log" 2>&1 & DRAG=$!
    sleep 1.5; drag 100 500 450 24; kill $DRAG; away; at 450 20; sleep 2.2
}
more() { click 570 168; }  # the newest item
deed() { click 400 $((168 + $1 * 28)); sleep "${2:-2}"; }

# --- things to do with files
start_at 450 8
convert -size 3000x2000 plasma:red-blue -quality 95 "$P/photo.jpg"; before=$(md5sum < "$P/photo.jpg")
shelve "file://$P/photo.jpg"; more; shot 50-deeds; deed 1 3; shot 51-smaller
ok "makes a smaller copy"             '[ "$(identify -format %wx%h "$P/photo-small.jpg")" = 1600x1067 ]'
ok "leaves the original alone"        '[ "$(md5sum < "$P/photo.jpg")" = "$before" ]'
away; at 450 20; sleep 1; at 380 196; more; click 594 141 # close the list again
away; at 450 20; sleep 1; click 570 196; deed 1 3
ok "never overwrites an earlier copy" '[ -s "$P/photo-small-2.jpg" ]'
convert -size 50x40 xc:red "$P/plain.png"; mv "$P/plain.png" "$P/-we ird [0] %d*.png"
shelve "file://$P/-we%20ird%20%5B0%5D%20%25d%2A.png"; more; deed 2
ok "copes with odd file names"        '[ "$(identify -format "%m %wx%h" - < "$P/-we ird [0] %d*.jpg")" = "JPEG 50x40" ]'
echo "not a picture" > "$P/fake.png"
shelve "file://$P/fake.png"; more; deed 1; shot 52-failed
ok "a failed job leaves nothing behind" '[ ! -e "$P/fake-small.png" ]'
stop; start_at 450 8
python3 -c 'import cairo,sys
for n in sys.argv[1:]:
    c = cairo.Context(cairo.PDFSurface(n, 200, 200)); c.show_page()' "$P/a.pdf" "$P/b.pdf"
shelve "file://$P/a.pdf"; shelve "file://$P/b.pdf"; more; shot 53-pdf; deed 1
ok "merges PDFs from the shelf"       '[ "$(pdfinfo "$P/merged.pdf" | awk "/^Pages/{print \$2}")" = 2 ]'
mkdir -p "$P/trip/inner"; echo hi > "$P/trip/inner/a.txt"
shelve "file://$P/trip"; more; deed 0
ok "zips a folder"                    'unzip -l "$P/trip.zip" | grep -q " trip/inner/a.txt"'
stop

# --- send to phone
start_at 450 8
shelve "file://$P/photo.jpg"; more; deed 0 1; shot 54-qr
url=$(cat "$OUT/url")
convert "$OUT/54-qr.png" -crop 222x222+339+166 +repage "$OUT/qr.png"
ok "the code says the right address"  '[ "$(python3 tests/qr_read.py "$OUT/qr.png")" = "$url" ]'
away 2;                               ok "the code stays up without the mouse" '[ $(height) -gt 150 ]'
ok "the phone gets the file"          '[ "$(curl -sf "$url" | md5sum)" = "$before" ]'
ok "under its own name"               'curl -sfI "$url" | grep -q "filename\*=UTF-8.*photo.jpg"'
ok "other addresses get nothing"      '! curl -sf "${url%/*}/" && ! curl -sf "${url}x" && ! curl -sf --path-as-is "$url/../../etc/passwd" >/dev/null || [ "$(curl -s "$url/../../etc/passwd" --path-as-is | md5sum)" = "$before" ]'
sleep 0.3; shot 55-sent
click 594 141; sleep 0.3;             ok "done stops the server"      '! curl -sf -m 2 "$url"'
shelve "file://$P/a.pdf" "file://$P/b.pdf"; more; deed 0 1; url=$(cat "$OUT/url")
ok "several files get a list"         'curl -sf "$url" | grep -q "a.pdf" && curl -sf "$url/1" | head -c 4 | grep -q %PDF && ! curl -sf "$url/2"'
click 594 141; stop

# --- one box
cat > "$HOME/.local/share/applications/zebra.desktop" <<DESK
[Desktop Entry]
Type=Application
Name=Zebra Tool
Exec=touch "$OUT/launched"
DESK
start_at 450 8; away 0.2; xclip -selection clipboard -i < /dev/null
type() { key ctrl+alt+b; sleep 0.6; xdotool type --delay 25 "$1"; sleep 0.2; }
type '(23+2)*47'; shot 56-calc; key Return; sleep 0.3
ok "shortcut opens it, sums are answered" '[ "$(get)" = 1175 ]'
sleep 1.5;                            ok "it closes again by itself"  '[ $(height) -lt 60 ]'
type 'zeb'; shot 57-app; key Return; sleep 1
ok "opens apps by name"               '[ -e "$OUT/launched" ]'
type 'note zebra'; key Return; sleep 0.3
ok "note in front always saves a note" 'grep -q "  zebra$" "$NOTES"'
type 'ring mum at 5'; key Return; sleep 0.3
ok "anything else is a note"          'grep -q "  ring mum at 5$" "$NOTES"'
type 'oops'; key ctrl+alt+b; sleep 1.5
ok "the shortcut closes it too"       '[ $(height) -lt 60 ] && ! grep -q oops "$NOTES"'
key ctrl+alt+b; sleep 0.5; key ctrl+u; key Escape; sleep 1
./hoverpill --type; sleep 0.6; xdotool type --delay 25 'block xclock'; key Return; sleep 0.3
ok "block adds to the guard's list"   'grep -qx xclock "$XDG_CONFIG_HOME/hoverpill/distractions" && grep -qx youtube "$XDG_CONFIG_HOME/hoverpill/distractions"'
type 'unblock xclock'; key Return; sleep 0.3
ok "unblock takes it off"             '! grep -qx xclock "$XDG_CONFIG_HOME/hoverpill/distractions"'

# a shortcut another app already holds, as Claude's desktop app does with Ctrl+Alt+Space
stop; cat > "$OUT/hold.c" <<'C'
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <unistd.h>
int main(void) {
    Display *d = XOpenDisplay(NULL);
    XGrabKey(d, XKeysymToKeycode(d, XK_space), ControlMask | Mod1Mask, DefaultRootWindow(d), False, 1, 1);
    XSync(d, False);
    sleep(60);
}
C
gcc "$OUT/hold.c" -o "$OUT/hold" -lX11; "$OUT/hold" & HOLD=$!; sleep 0.3
echo key=3 > "$SET"; start_at 450 8; sleep 4; at 450 20; sleep 1; click 580 22; click 400 $((168 + 12 * 28)); shot 57-taken
ok "shortcut choice is saved"         'grep -qx key=4 "$SET"'
for i in 1 2; do click 400 $((168 + 12 * 28)); done; click 594 141; away; type '6*7'; key Return; sleep 0.3
ok "back on a free one, it works"     'grep -qx key=1 "$SET" && [ "$(get)" = 42 ]'
kill $HOLD; sleep 1.5
# another app holding the whole keyboard, as an open menu does
cat > "$OUT/menu.c" <<'C'
#include <X11/Xlib.h>
#include <stdlib.h>
#include <unistd.h>
int main(int c, char **v) {
    Display *d = XOpenDisplay(NULL);
    XGrabKeyboard(d, DefaultRootWindow(d), False, 1, 1, CurrentTime);
    XSync(d, False);
    usleep(atoi(v[c - 1]) * 1000);
}
C
gcc "$OUT/menu.c" -o "$OUT/menu" -lX11
"$OUT/menu" 700 & sleep 0.2; ./hoverpill --type; sleep 1; xdotool type --delay 25 '5*5'; key Return; sleep 0.3
ok "waits for a menu to close"        '[ "$(get)" = 25 ]'
sleep 1.5; "$OUT/menu" 3000 & sleep 0.2; ./hoverpill --type; sleep 4.5
ok "gives up tidily if it stays"      '[ $(height) -lt 60 ]'

# --- focus guard
xclock 2>/dev/null & CLOCK=$!; sleep 0.5; W=$(xdotool search --class xclock | tail -1)
title() { xprop -id "$W" -f _NET_WM_NAME 8u -set _NET_WM_NAME "$1"; }
title 'Cats - YouTube'; xprop -root -f _NET_ACTIVE_WINDOW 32x -set _NET_ACTIVE_WINDOW "$W"; sleep 4
away 0.1; shot 58-no-focus
type '45m'; shot 59-timer; key Return; away 0.2; sleep 2; calm=$(frame); sleep 2.3; shot 60-glare
xprop -id "$W" -f _NET_WM_STATE 32a -set _NET_WM_STATE _NET_WM_STATE_FULLSCREEN; sleep 0.5
ok "glares even over fullscreen"      'xwininfo -name hoverpill | grep -q IsViewable'
xprop -id "$W" -remove _NET_WM_STATE; p0=$(where)
for i in $(seq 1 40); do sleep 0.5; p1=$(where); [ "$p0" != "$p1" ] && break; done
shot 61-stomp;                        ok "stomps off if you stay"     '[ "$p0" != "$p1" ]'
title 'Homework'; sleep 0.8; shot 62-good; sleep 5
ok "comes home afterwards"            '[ "$(where)" = "$p0" ]'
title 'Homework about fullscreen'; xprop -id "$W" -f _NET_WM_STATE 32a -set _NET_WM_STATE _NET_WM_STATE_FULLSCREEN; sleep 0.5
ok "leaves other fullscreen apps alone" '! xwininfo -name hoverpill | grep -q IsViewable'
xprop -id "$W" -remove _NET_WM_STATE; kill $CLOCK; sleep 0.5; stop

# --- long text, and guessing titles that come with clutter
player() { dbus-send --session --print-reply --dest=org.mpris.MediaPlayer2.fake /org/mpris/MediaPlayer2 org.mpris.MediaPlayer2.Player.$1 >/dev/null; }
ends() { # first and last lit column of the pill, within its 368px window at x 266
    import -window root -crop 368x1+266+24 +repage -depth 8 txt:- | awk -F'[,: ]' '!/^#/ && !/#000000/ {if (a == "") a = $1; b = $1} END {print a, b}'; }
fits() { read -r a b <<< "$(ends)"; [ $a -gt 14 ] && [ $b -lt 353 ] && [ $((b - a)) -lt 310 ]; }
start_at 450 8; sleep 4; player Previous; sleep 1.3; shot 70-long-song
ok "a long song fits ($(ends))"       fits
sleep 4; shot 71-long-song-rest;      ok "and at rest ($(ends))"      fits
put 'a very long piece of copied text that goes on and on and on and then goes on a bit more than that'; sleep 0.8; shot 72-long-copy
ok "a long copy fits ($(ends))"       fits
stop; echo guess=1 > "$SET"; start_at 450 8; sleep 12
seen() { import -window root -crop 160x22+354+26 +repage -resize 400% -negate png:- | tesseract stdin stdout --psm 7 2>/dev/null; }
player Previous; at 450 20; sleep 1; a=$(seen); click 380 110; xdotool type --delay 25 'some artist'; key Return; sleep 0.3; b=$(seen)
ok "the title is hidden, and the artist is not the answer" '[[ $a == *Guess* && $b == *Guess* ]]'
xdotool type --delay 25 'blue harbro'; key Return; sleep 0.5; shot 73-guessed; b=$(seen)
ok "the song alone is ($b)"           '[[ $b == *Some* ]]'
away; sleep 4
# the player is on track 4 of 5; BrowserNext goes to 5, then round to 1
player BrowserNext; at 450 20; sleep 0.9; a=$(seen); sleep 1.5; b=$(seen)
ok "a browser's song change hides the title at once" '[[ $a == *Guess* && $b == *Guess* ]]'
sleep 11; a=$(seen); player PlayPause; sleep 0.4; player PlayPause; sleep 0.4; b=$(seen)
ok "it is shown after the time ($a), and not asked again" '[[ $a == *Paper* && $b == *Paper* ]]'
away; stop; echo guess=0 > "$SET"; start_at 450 8; sleep 4
at 450 20; sleep 1; a=$(seen); click 580 22; click 400 $((168 + 2 * 28)); b=$(seen); shot 74-just-on
ok "switching it on starts with this song" '[[ $a == *Paper* && $b == *Guess* ]]'
click 400 $((168 + 2 * 28)); b=$(seen)
ok "switching it off shows the title" '[[ $b == *Paper* ]]'
click 594 141; away; stop; : > "$SET"; player Next

# --- two players at once: names above the song, from x 358, y 20
start_at 450 8
python3 tests/fake_player.py "file://$OUT/art.png" spare.instance42 > "$OUT/player2.log" 2>/dev/null & TWO=$!
sleep 4; player PlayPause; player PlayPause; sleep 0.5; at 450 20; sleep 1; shot 75-two-players; a=$(seen)
click 448 20; at 450 60; sleep 0.3; shot 76-switched; b=$(seen)
ok "a click switches player ($a to $b)" '[[ $a != *Second* && $b == *Second* ]]'
n=$(calls PlayPause); click 561 48
ok "the buttons go to that one"       '[ $(calls PlayPause) = $n ] && grep -qx PlayPause "$OUT/player2.log"'
click 561 48; away; player PlayPause; player PlayPause; at 450 20; sleep 1; b=$(seen)
ok "your choice stays while it plays" '[[ $b == *Second* ]]'
click 561 48; away; player PlayPause; player PlayPause; at 450 20; sleep 1; b=$(seen)
ok "and gives way once it stops"      '[[ $b != *Second* ]]'
click 448 20; kill $TWO; sleep 0.5; shot 77-one-left; b=$(seen)
ok "closing it falls back to the other" '[[ $b != *Second* ]] && kill -0 $PILL'
away; stop

# --- seconds to guess: on the guess row, x ~555
echo guess=1 > "$SET"; start_at 450 8; sleep 2; at 450 20; sleep 1; click 580 22
click 555 $((168 + 2 * 28)); shot 78-seconds
ok "a click changes the seconds"      'grep -qx guess_seconds=15 "$SET" && grep -qx guess=1 "$SET"'
for i in 1 2 3; do xdotool click 5; sleep 0.1; done; sleep 0.3
ok "scrolling too, to 5 at least"     'grep -qx guess_seconds=5 "$SET"'
click 594 141; a=$(seen); sleep 6; b=$(seen)
ok "and the game keeps to it"         '[[ $a == *Guess* && $b != *Guess* ]]'
away; stop; : > "$SET"

# --- tickling and colours
start_at 450 8; sleep 3.5; at 532 21; sleep 1
for i in $(seq 1 8); do xdotool mousemove 524 21; sleep 0.05; xdotool mousemove 541 21; sleep 0.05; done
shot 63-giggle; away; stop
for k in 1 2 3 4 5; do echo "skin=$k" > "$SET"; start_at 450 8; sleep 3; at 450 20; sleep 1; shot 64-skin-$k; away; shot 65-skin-$k; stop; done
grep -vE 'PyGIWarning|import' "$OUT/stderr.log" > "$OUT/stderr2.log"
ok "nothing on stderr (part 2)"       '[ ! -s "$OUT/stderr2.log" ]'
