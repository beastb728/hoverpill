# The third part of tests/run.sh, which sources this: what 0.10 added.
kill $PILL 2>/dev/null; wait $PILL 2>/dev/null
mkdir -p "$XDG_CONFIG_HOME/hoverpill" "$HOME/pics"; : > "$SET"
export HOVERPILL_TEST_URL=$OUT/url
gcc -Isrc tests/unit.c -o "$OUT/unit" $(pkg-config --cflags --libs glib-2.0) -lm
ok "sums, guesses, lyrics"            '"$OUT/unit" > "$OUT/unit.log"'
player() { dbus-send --session --print-reply --dest=org.mpris.MediaPlayer2.${2:-fake} /org/mpris/MediaPlayer2 org.mpris.MediaPlayer2.Player.$1 >/dev/null; }
read_text() { import -window root -crop "$1" +repage -resize 400% -negate png:- | tesseract stdin stdout --psm 7 2>/dev/null; }
type() { key ctrl+alt+b; sleep 0.6; xdotool type --delay 25 "$1"; sleep 0.2; }

# --- outfits
player Pause
for h in 3 4 5 6 7 8; do echo outfits=$h > "$SET"; HOVERPILL_TEST_HOUR=12 start_at 450 80; sleep 0.8; shot 80-hat-$h; stop; done
: > "$SET"; HOVERPILL_TEST_HOUR=2 start_at 450 80; sleep 0.8; shot 80-late; stop
player PlayPause
for m in 9 10 11; do HOVERPILL_TEST_HOUR=12 HOVERPILL_TEST_MOOD=$m start_at 450 80; sleep 3.8; shot 81-face-$m; stop; done

# --- the shelf: lasts, has opinions
start_at 450 8; convert -size 60x60 xc:red "$HOME/pics/red.png"
NO_AT_BRIDGE=1 GIO_USE_VFS=local python3 tests/drag_app.py "file://$HOME/pics/red.png" > "$OUT/drag.log" 2>&1 & DRAG=$!
sleep 1.5; drag 100 500 450 24; away 0.9; shot 82-starry; kill $DRAG
ok "the shelf is saved, privately"    'grep -q "^ufile.*red.png" "$XDG_CONFIG_HOME/hoverpill/shelf" && [ $(stat -c %a "$XDG_CONFIG_HOME/hoverpill/shelf") = 600 ]'
stop; KEEP=1 start_at 450 8; sleep 3.5; at 450 20; sleep 1; click 472 141; shot 83-shelf
click 400 168;                        ok "and comes back"             'grep -q "pics/red.png" "$OUT/open.log"'

# --- from the phone
click 590 141; shot 84-receive; url=$(cat "$OUT/url")
ok "the code says the right address"  '[ "$(convert "$OUT/84-receive.png" -crop 222x222+339+166 +repage "$OUT/qr.png"; python3 tests/qr_read.py "$OUT/qr.png")" = "$url" ]'
head -c 3000000 /dev/urandom > "$OUT/big.bin"
ok "shows a page to choose files"     'curl -sf "$url" | grep -q "type=file"'
curl -sf --data-binary @"$OUT/big.bin" "$url/my%20photo.jpg" > /dev/null; curl -sf --data-binary hello "$url/my%20photo.jpg" > /dev/null
G="$D/From phone"
ok "files arrive whole"               'cmp "$OUT/big.bin" "$G/my photo.jpg"'
ok "and never overwrite"              '[ "$(cat "$G/my photo-2.jpg")" = hello ]'
curl -s --path-as-is --data-binary evil "$url/..%2F..%2F.bashrc" > /dev/null
ok "names can't leave the folder"     '[ ! -e "$HOME/.bashrc" ] && [ "$(ls -A "$G" | wc -l)" = 3 ] && [ -z "$(ls -A "$G" | grep "^\.")" ]'
ok "a wrong address can't send"       '! curl -sf --data-binary x "${url%/*}/nope/a" && [ "$(ls -A "$G" | wc -l)" = 3 ]'
(printf 'POST /%s/cut.bin HTTP/1.1\r\nContent-Length: 100\r\n\r\nabc' "${url##*/}"; sleep 0.5) | timeout 1 nc -q0 $(echo "$url" | sed 's#http://\(.*\):\(.*\)/.*#\1 \2#') > /dev/null 2>&1; sleep 0.3
ok "half a file is thrown away"       '[ ! -e "$G/cut.bin" ]'
sleep 0.5; shot 85-got; click 594 141; ok "done stops it"                '! curl -sf -m 2 "$url"'
shot 86-on-shelf; ok "they're on the shelf" 'grep -q "my%20photo-2.jpg" "$XDG_CONFIG_HOME/hoverpill/shelf"'
click 320 141; away; stop

# --- searching copies, and pasting in order
start_at 450 8; sleep 3.5
for w in 'apple pie recipe' 'banana bread' 'cherry tart' 'date cake' 'elder wine' 'fig jam' 'grape juice' 'honey'; do put "$w"; done
type 'APPLE p'; shot 87-search
key Down; shot 88-picked; key Return; sleep 0.3
ok "finds an old copy by typing"      '[ "$(get)" = "apple pie recipe" ]'
sleep 1.5; type 'grape'; click 400 168
ok "a click picks one too"            '[ "$(get)" = "grape juice" ] && [ ! -e "$NOTES" ]'
away; type 'jam for the party'; key Return; sleep 0.3
ok "a note is still a note"           'grep -q "jam for the party" "$NOTES"'
away; type 'paste 3'; shot 89-paste; key Return; sleep 1
a=$(get); sleep 0.9; b=$(get); sleep 0.2; b2=$(get); sleep 0.9; c=$(get); sleep 0.6; e=$(get)
ok "pastes in the order copied ($a, $b, $c)" '[ "$a,$b,$b2,$c,$e" = "fig jam,grape juice,grape juice,honey,honey" ]'
away; type 'paste 2'; key Return; sleep 0.8; put 'something new'; get > /dev/null; sleep 0.8
ok "a new copy ends it"               '[ "$(get)" = "something new" ]'
away; stop

# --- sleep timer
export HOVERPILL_TEST_SLEEP=3; start_at 450 8; sleep 3.5; : > "$OUT/pactl.log"
type 'sleep 30'; shot 90-sleep; key Return; away 1; n=$(calls Pause)
ok "waits first"                      '[ ! -s "$OUT/pactl.log" ]'
sleep 12; ok "fades, then pauses"     '[ $(calls Pause) = $((n + 1)) ] && grep -q "@ 25%" "$OUT/pactl.log" && grep -q "@ 0%" "$OUT/pactl.log"'
ok "and puts the volume back"         'tail -1 "$OUT/pactl.log" | grep -q "@ 50%"'
player PlayPause; type 'sleep 1h'; key Return; type 'sleep off'; key Return; away 4; n2=$(calls Pause)
ok "can be called off"                '[ $n2 = $((n + 1)) ]'
stop; unset HOVERPILL_TEST_SLEEP

# --- two apps playing: the friend stands right of the pill
echo fun=1 > "$SET"; python3 tests/fake_player.py "file://$OUT/art.png" spare > "$OUT/player2.log" 2>/dev/null & TWO=$!
sleep 1; start_at 450 8; sleep 1; player Pause spare; player PlayPause spare; sleep 0.4; shot 91-hello; sleep 5.5; shot 92-friend
read -r a b <<< "$(import -window root -crop 368x1+266+30 +repage -depth 8 txt:- | awk -F'[,: ]' '!/^#/ && !/#B9C4CF|#000000/ {if (a == "") a = $1; b = $1} END {print a, b}')"
at $((266 + b - 10)) 29; sleep 0.8; ok "hovering the friend opens nothing" '[ $(height) -lt 60 ]'
xdotool click 1; sleep 0.6; shot 93-switched; away 4; at 450 20; sleep 1; a=$(read_text 160x22+354+26)
ok "a click on it switches app ($a)"  '[[ $a != *Second* && -n $a ]]'
away; stop

# --- lyrics: the second player's clock runs
cat > "$OUT/lyrics.json" <<J
[{"duration":180,"syncedLyrics":"$(for i in $(seq 0 2 170); do printf '[%02d:%02d.00] words number %d\\n' $((i / 60)) $((i % 60)) $i; done)"}]
J
export HOVERPILL_TEST_LYRICS=$OUT/lyrics.json; kill $TWO; player Pause
python3 tests/fake_player.py "file://$OUT/art.png" spare > "$OUT/player2.log" 2>/dev/null & TWO=$!
echo lyrics=1 > "$SET"; sleep 1; start_at 450 8; sleep 5; shot 94-lyrics
line() { read_text 200x24+330+12 | grep -oE '[0-9]+' | tail -1; }
a=$(line); sleep 6; b=$(line)
ok "the words keep up ($a, then $b)"  '[ $((b - a)) -ge 4 ] && [ $((b - a)) -le 8 ]'
t0=$(awk '{print $14+$15}' /proc/$PILL/stat); sleep 20; t1=$(awk '{print $14+$15}' /proc/$PILL/stat)
ok "lyrics: $((t1 - t0)) CPU ticks in 20s" '[ $((t1 - t0)) -le 10 ]'
player Pause spare; sleep 1; a=$(read_text 200x24+330+12); ok "paused, it shows the song ($a)" '[[ $a == *Second* ]]'
kill $TWO; unset HOVERPILL_TEST_LYRICS; stop; : > "$SET"; player PlayPause

# --- sitting on windows: there's no window manager here, so we say what it would
start_at 450 8; sleep 4
xclock -geometry 300x200+300+300 2>/dev/null & CLOCK=$!; sleep 0.7; W=$(xdotool search --class xclock | tail -1)
xprop -root -f _NET_CLIENT_LIST_STACKING 32x -set _NET_CLIENT_LIST_STACKING "$W"
sit() { xdotool mousemove 450 20 mousedown 1; sleep 0.1; for p in "440 100" "440 200" "440 270" "440 278"; do xdotool mousemove $p; sleep 0.15; done; sleep 0.3; xdotool mouseup 1; sleep 0.6; }
sit; xdotool search --name "^hoverpill$" windowraise; away 1.5; shot 95-sitting; p0=$(where); read -r x0 y0 <<< "$p0"
ok "that isn't where it lives"        '[ "$(pos)" = "450 8" ]'
xdotool windowmove "$W" 420 330; sleep 0.5; read -r x1 y1 <<< "$(where)"; shot 96-moved
ok "it rides along"                   '[ $((x1 - x0)) = 120 ] && [ $((y1 - y0)) = 30 ]'
t0=$(awk '{print $14+$15}' /proc/$PILL/stat)
for i in $(seq 1 200); do xdotool windowmove "$W" $((300 + i % 100)) $((300 + i % 80)); sleep 0.01; done
t1=$(awk '{print $14+$15}' /proc/$PILL/stat)
ok "dragging it about: $((t1 - t0)) CPU ticks for 200 moves" '[ $((t1 - t0)) -le 30 ]'
kill $CLOCK; sleep 0.25; shot 97-falling; sleep 5; shot 98-home
ok "falls, then goes home"            '[ "$(pos)" = "450 8" ] && [ $(height) -gt 20 ]'
read -r x y <<< "$(where)"; ok "for real"  '[ $y -lt 10 ]'
at 100 100; sleep 5; t0=$(awk '{print $14+$15}' /proc/$PILL/stat); sleep 10; t1=$(awk '{print $14+$15}' /proc/$PILL/stat)
ok "idle: $((t1 - t0)) CPU ticks in 10s" '[ $((t1 - t0)) -le 8 ]' # 0.9 used 8 with a song on
stop

# --- the first run
rm "$SET"; start_at 450 8; sleep 1.2; shot 99-hello-1; h=$(height)
for i in 2 3 4 5; do click 570 75; shot 99-hello-$i; done
ok "a newcomer gets tips ($h high)"   '[ $h -gt 70 ] && [ $(height) -gt 70 ]'
click 570 75; away 1.5;               ok "which end"                  '[ $(height) -lt 60 ]'
at 450 20; sleep 1; click 580 22
for p in Look Fun Panel Alerts; do click ${!p} 141; shot 99-page-$p; done; click 594 141
type 'tips'; key Return; away 2;      ok "tips shows them again"      '[ $(height) -gt 70 ]'
click 490 75; away 1; stop; start_at 450 8; sleep 1.5
ok "no tips the second time"          '[ $(height) -lt 60 ]'
stop
ok "nothing on stderr (part 3)"       '! grep -vE "PyGIWarning|import" "$OUT/stderr.log" | grep -q .'
