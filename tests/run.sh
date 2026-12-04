#!/bin/bash
# End-to-end test in a nested X server with its own D-Bus, config and fake pactl.
# Needs: Xephyr xinput xdotool xclip imagemagick python3-dbus python3-gi
#        gir1.2-gtk-3.0 tesseract-ocr
# Screenshots land in $OUT (a new folder inside it each run; default /tmp).
cd "$(dirname "$0")/.." || exit 1
if [ -z "$IN_BUS" ]; then
    [ -n "$OUT" ] && mkdir -p "$OUT"
    OUT=$(mktemp -d "${OUT:-/tmp}/hoverpill-test.XXXXXX") || exit 1
    export OUT IN_BUS=1
    exec dbus-run-session -- "$0" "$@"
fi
export XDG_CONFIG_HOME=$OUT/config DISPLAY=:77
mkdir -p "$OUT/bin" "$XDG_CONFIG_HOME"
cat > "$OUT/bin/pactl" <<SH
#!/bin/sh
echo "\$@" >> "$OUT/pactl.log"
[ "\$1" = get-sink-volume ] && echo "Volume: front-left: 32768 /  50% / -18 dB"
[ "\$1" = list ] && cat "$OUT/streams"
exit 0
SH
stream() { printf 'Sink Input #%s\n\tMute: %s\n\tVolume: front-left: 1 /  %s%% / 0 dB,   front-right: 1 /  %s%% / 0 dB\n\tProperties:\n\t\tmedia.name = "x"\n\t\tapplication.name = "%s"\n\n' "$1" "$2" "$3" "$3" "$4"; }
{ stream 7 no 80 Spotify; stream 8 no 40 Brave; stream 9 no 40 Brave; stream 12 yes 100 'A Game With A Long Name'; } > "$OUT/streams"
chmod +x "$OUT/bin/pactl"; export PATH=$OUT/bin:$PATH; : > "$OUT/pactl.log"
# Two nested servers: Xephyr passes on the mouse and key state of whatever is around it, so
# the outer one goes deaf to your desktop and the inner one, where we test, hears nothing.
DISPLAY=${HOST_DISPLAY:-:0} Xephyr :76 -screen 920x720 -ac -no-host-grab >/dev/null 2>&1 &
sleep 1.5
for d in mouse keyboard; do DISPLAY=:76 xinput disable "Xephyr virtual $d"; done
# Minimised, so your mouse can't cross it either. It keeps working out of sight.
DISPLAY=${HOST_DISPLAY:-:0} xdotool search --name 'Xephyr on :76' windowminimize 2>/dev/null
DISPLAY=:76 Xephyr :77 -screen 900x700 -ac -noreset -no-host-grab >/dev/null 2>&1 &
trap 'kill $(jobs -p) 2>/dev/null' EXIT
sleep 1.5
xsetroot -solid '#b9c4cf'
convert -size 300x300 gradient:'#ff5a36'-'#5b1fa8' "$OUT/art.png"
python3 tests/fake_player.py "${ART_URL:-file://$OUT/art.png}" > "$OUT/player.log" & sleep 1
xdotool mousemove 100 600
# Never touch the real home, real processes or real apps.
export HOME=$OUT/home; mkdir -p "$HOME/dl" "$HOME/docs"
printf 'XDG_DOWNLOAD_DIR="$HOME/dl"\nXDG_DOCUMENTS_DIR="$HOME/docs"\n' > "$XDG_CONFIG_HOME/user-dirs.dirs"
export HOVERPILL_TEST_ONLY=hogtest HOVERPILL_TEST_POLL=1
printf '#!/bin/sh\necho "$@" >> "%s/open.log"\n' "$OUT" > "$OUT/bin/xdg-open"; chmod +x "$OUT/bin/xdg-open"
: > "$OUT/open.log"; cp "$(command -v yes)" "$OUT/bin/hogtest"
mkdir -p "$XDG_CONFIG_HOME/hoverpill"; : > "$XDG_CONFIG_HOME/hoverpill/settings" # not new here
./hoverpill 2> "$OUT/stderr.log" & PILL=$!

fails=0
ok() { if eval "$2"; then echo "ok    $1"; else echo "FAIL  $1"; fails=$((fails + 1)); state_dump; fi; }
state_dump() { # what the pointer is over, and the part of the pill that takes input
    xdotool getmouselocation | sed 's/^/      /'
    xwininfo -name hoverpill -shape 2>&1 | grep -iE 'map state|input|extents' | sed 's/^/    /'
    import -window root "$OUT/fail-$fails.png"
}
shot() { import -window root "$OUT/$1.png"; }
calls() { grep -c "^$1$" "$OUT/player.log"; }
at() {
    xdotool mousemove "$1" "$2"; sleep 0.1
    local got; got=$(xdotool getmouselocation | cut -d' ' -f1,2)
    [ "$got" = "x:$1 y:$2" ] || echo "note  pointer is at $got, not $1 $2: something else moved it"
}
click() { at "$1" "$2"; xdotool click 1; sleep 0.5; }
put() { printf "$1" | xclip -selection clipboard -i; sleep 0.4; }
get() { timeout 2 xclip -selection clipboard -o; }
PINS=$XDG_CONFIG_HOME/hoverpill/pins
NOTES=$HOME/docs/quick-notes.txt
D=$HOME/dl
height() { import -window root -crop 1x300+450+0 +repage -depth 8 txt:- | grep -vcE '#B9C4CF|#000000|^# '; }
key() { xdotool key --delay 30 "$@"; sleep 0.2; }
away() { at 100 600; sleep "${1:-1.2}"; }
POS=$XDG_CONFIG_HOME/hoverpill/position; SET=$XDG_CONFIG_HOME/hoverpill/settings
where() { xwininfo -name hoverpill | awk '/Absolute upper-left X/{x=$4} /Absolute upper-left Y/{y=$4} END{print x, y}'; }
pos() { cat "$POS"; }
frame() { import -window root rgb:- | md5sum; } # near an edge the pill moves inside a still window
start_at() { echo "$1 $2" > "$POS"; [ -n "$KEEP" ] || rm -f "$XDG_CONFIG_HOME/hoverpill/shelf"; HOVERPILL_TEST_NAP=${3:-60} ./hoverpill 2>> "$OUT/stderr.log" & PILL=$!; sleep 1.2; }
stop() { kill $PILL; wait $PILL 2>/dev/null; sleep 0.2; }
row() { click 400 $((168 + $1 * 28)); }
Look=305; Fun=350; Panel=395; Alerts=445
setting() { click $1 141; row $2; } # with settings open: page, row
got() { grep -c "^GOT" "$OUT/drag.log"; }
drag() { # from x y, to x y; stays held when a fifth argument is given
    at "$1" "$2"; xdotool mousedown 1; sleep 0.1
    for i in 1 2 3 4 5 6 7 8; do xdotool mousemove $(($1 + ($3 - $1) * i / 8)) $(($2 + ($4 - $2) * i / 8)); sleep 0.06; done
    sleep 0.4; [ -n "$5" ] || { xdotool mouseup 1; sleep 0.6; }
}

# tests/run.sh runs everything; PART=1, 2 or 3 runs a part. They share nothing but the setup.
if [ "${PART:-1}" != 1 ]; then . tests/part$PART.sh; echo "screenshots: $OUT"; exit $((fails > 0)); fi

# panel is x 280..620, y 8.., rows start at y 154, 28px each
sleep 1; shot 1-song-change
sleep 3.5; shot 2-idle
put 'first copy'; put 'git commit -m "héllo"'; shot 3-copied; put 'two\nlines'
at 450 20; sleep 1; shot 4-open
click 561 48;                         ok "play button pauses"         '[ $(calls PlayPause) = 1 ]'
click 591 48;                         ok "next button skips"          '[ $(calls Next) = 1 ]'
click 531 48;                         ok "previous button"            '[ $(calls Previous) = 1 ]'
click 380 40;                         ok "click on card toggles"      '[ $(calls PlayPause) = 2 ]'
at 380 40; xdotool click --repeat 2 --delay 60 1; sleep 0.6
ok "double-click skips only"          '[ $(calls Next) = 2 ] && [ $(calls PlayPause) = 2 ]'
xdotool click 4; sleep 0.4;           ok "scroll raises volume"       'grep -q "set-sink-volume @DEFAULT_SINK@ 55%" "$OUT/pactl.log"'
click 380 224;                        ok "row copies again"           '[ "$(get)" = "first copy" ]'
click 596 224;                        ok "pin is saved"               'grep -q "first copy" "$PINS"'
ok "pins file is private"             '[ $(stat -c %a "$PINS") = 600 ]'
sleep 1.5; at 400 194; shot 5-pinned
click 590 141;                        ok "clear keeps pins"           'grep -q "first copy" "$PINS"'
click 530 141; put 'while paused'; sleep 0.3; shot 6-paused
click 530 141
head -c 300000 /dev/zero | tr '\0' a | xclip -selection clipboard -i; sleep 0.5
ok "survives a huge copy"             'kill -0 $PILL'
printf '\xff\xfe' | xclip -selection clipboard -i; sleep 0.3
ok "survives invalid text"            'kill -0 $PILL'
at 100 600; sleep 3
# --- pop-ups. Card is x 280..620 from y 8; buttons at y 62..88: left ~490, right ~570

at 450 20; sleep 1; click 380 110
xdotool type --delay 25 'buy milk & eggs'; sleep 0.3; shot 9-note
key Return;                           ok "note is saved"              'grep -q "  buy milk & eggs$" "$NOTES"'
click 380 110; xdotool type 'oops'; away
ok "panel stays while typing"         '[ $(height) -gt 120 ]'
key Escape; sleep 1.5
ok "escape saves nothing"             '! grep -q oops "$NOTES"'
ok "escape closes the panel"          '[ $(height) -lt 60 ]'
put 'pasted bit'; at 450 20; sleep 1; click 380 110; key ctrl+u ctrl+v; key Return
ok "ctrl+v pastes into a note"        'grep -q "  pasted bit$" "$NOTES"'
click 542 110;                        ok "notes button opens the file" 'grep -q quick-notes "$OUT/open.log"'
away 4

echo data > "$D/report.pdf.crdownload"; sleep 1
ok "partial download is quiet"        '[ $(height) -lt 60 ]'
mv "$D/report.pdf.crdownload" "$D/report.pdf"; sleep 1.5; shot 10-download
ok "finished download pops up"        '[ $(height) -gt 70 ]'
click 570 75;                         ok "open button"                'grep -q "dl/report.pdf" "$OUT/open.log"'
away
mv "$D/report.pdf" "$D/renamed.pdf"; echo more >> "$D/renamed.pdf"; sleep 1.2
ok "renames and edits are quiet"      '[ $(height) -lt 60 ]'
: > "$D/fox.zip"; echo x > "$D/fox.AbC.zip.part"; mv -f "$D/fox.AbC.zip.part" "$D/fox.zip"; sleep 1.5
click 490 75;                         ok "folder button"              'grep -q "ShowItems.*fox.zip" "$OUT/player.log"'
away
for i in 1 2 3 4 5; do echo $i > "$D/f$i"; done; sleep 1.5; shot 11-many
click 340 40; away

cat > "$OUT/rc" <<RC
PS1='$ '; HISTCONTROL=ignoreboth; HOVERPILL_SLOW=1; PROMPT_COMMAND='LAST=\$?'
. "$PWD/shell/hoverpill.bash"
RC
printf '#!/bin/sh\nprintf "%%s|" "$@" >> "%s/done.log"; echo >> "%s/done.log"\nexec "%s/hoverpill" "$@"\n' "$OUT" "$OUT" "$PWD" > "$OUT/bin/hoverpill"
chmod +x "$OUT/bin/hoverpill"; : > "$OUT/done.log"
printf '%s\n' 'true' 'sleep 2.2; (exit 3)' 'echo kept=$LAST' 'echo quick' |
    bash --rcfile "$OUT/rc" -i > "$OUT/shell.log" 2>&1
sleep 1.2; shot 12-command
ok "only the slow command is reported" '[ $(wc -l < "$OUT/done.log") = 1 ] && grep -qE "^--done\|3\|[0-9]+\|sleep 2.2; \(exit 3\)\|" "$OUT/done.log"'
ok "exit code still reaches prompt"   'grep -q "kept=3" "$OUT/shell.log"'
ok "finished command pops up"         '[ $(height) -gt 45 ]'
click 340 40; away

hogtest > /dev/null & HOG=$!; sleep 11.5; shot 13-hog
click 570 75; shot 14-sure
ok "close asks first"                 'kill -0 $HOG 2>/dev/null'
click 570 75;                         ok "second click closes it"     '! kill -0 $HOG 2>/dev/null'
# --- tabs: Sound at x ~378, Ports ~426, y 141; rows from y 154. Slider x 416..560
away 4
at 450 20; sleep 1; click 378 141; away 0; at 450 182; sleep 0.3; shot 16-sound
xdotool mousemove 473 168 mousedown 1; sleep 0.1; xdotool mousemove 488 168; sleep 0.1
xdotool mousemove 700 400; sleep 0.1; xdotool mouseup 1; sleep 0.4
ok "slider sets one app, to 100 at most" 'grep -q "set-sink-input-volume 7 50%" "$OUT/pactl.log" && grep -q "set-sink-input-volume 7 100%" "$OUT/pactl.log"'
ok "slider does not move the pill"    '[ ! -e "$XDG_CONFIG_HOME/hoverpill/position" ]'
at 450 20; sleep 1; at 340 196; xdotool click 4; sleep 0.4
ok "scroll changes all of an app's streams" 'grep -q "set-sink-input-volume 8 45%" "$OUT/pactl.log" && grep -q "set-sink-input-volume 9 45%" "$OUT/pactl.log"'
click 340 224;                        ok "click on a name unmutes"    'grep -q "set-sink-input-mute 12 0" "$OUT/pactl.log"'
mkdir -p "$OUT/srv/my-project"; cp "$(readlink -f "$(command -v python3)")" "$OUT/srv/hogtest"
( cd "$OUT/srv/my-project" && PYTHONHOME=/usr exec "$OUT/srv/hogtest" -m http.server 18080 --bind 127.0.0.1 ) > /dev/null 2>&1 & SRV=$!
sleep 1; click 426 141; sleep 0.5; at 450 168; sleep 0.3; shot 17-ports
click 400 168;                        ok "port opens in the browser"  'grep -q "^http://localhost:18080$" "$OUT/open.log"'
click 594 168; shot 18-stop;          ok "stop asks first"            'kill -0 $SRV 2>/dev/null'
at 400 168; click 594 168;            ok "moving away forgets the question" 'kill -0 $SRV 2>/dev/null'
click 594 168;                        ok "second click stops it"      '! kill -0 $SRV 2>/dev/null'
sleep 1.8; shot 19-no-ports; click 320 141
# --- shelf: tab at x ~472; rows from y 154. The drag app's cells centre on x 100, 200, 300 at y 500
away
echo one > "$HOME/docs/one file.txt"; echo two > "$HOME/docs/two.txt"
NO_AT_BRIDGE=1 GIO_USE_VFS=local python3 tests/drag_app.py "file://$HOME/docs/one%20file.txt" "file://$HOME/docs/two.txt" > "$OUT/drag.log" 2>&1 & DRAG=$!
sleep 1.5
drag 200 500 450 24 hold; shot 20-drop-here; xdotool mouseup 1; sleep 0.5
away; drag 100 500 450 24; at 450 20; sleep 2.5; shot 21-shelf
ok "dropping never deletes the original" '[ $(grep -c SENT "$OUT/drag.log") = 2 ] && ! grep -q DELETE "$OUT/drag.log"'
drag 380 168 300 500
ok "files drag off the shelf"         'grep -q "GOT .*one%20file.txt.*two.txt" "$OUT/drag.log"'
at 450 20; sleep 2; drag 380 168 700 600
at 450 20; sleep 1.5
ok "dropping on nothing keeps the item" '[ $(got) = 1 ] && [ $(height) -gt 120 ]'
click 380 168;                        ok "click on text copies it"    '[ "$(get)" = "héllo shelf" ]'
away; at 450 20; sleep 2; drag 380 168 300 500
ok "text drags off the shelf"         'grep -q "GOT héllo shelf" "$OUT/drag.log"'
at 450 20; sleep 2; shot 22-shelf-empty
away; drag 100 500 450 24; away; drag 200 500 450 24; at 450 20; sleep 2.5
two=$(height); click 596 168; sleep 0.5; one=$(height)
ok "x removes an item"                '[ $((two - one)) = 28 ]'
click 596 168
kill $DRAG; sleep 0.3; at 450 20; sleep 1; click 320 141; away

# --- text from screen: button at x 599, y 110
convert -size 900x700 xc:'#b9c4cf' -font DejaVu-Sans -pointsize 13 -fill black -annotate +60+440 'Invoice 4821 is due on Friday' \
    -fill '#202028' -draw 'rectangle 50,500 400,540' -fill '#e8e8e8' -annotate +60+525 'npm install finished' "$OUT/bg.png"
display -window root "$OUT/bg.png"
scan() { at 450 20; sleep 1; click 599 110; }
scan; at 50 420; xdotool mousedown 1; sleep 0.1; xdotool mousemove 200 440; sleep 0.1; xdotool mousemove 330 455; sleep 0.3
shot 23-scan; xdotool mouseup 1; sleep 3; shot 24-scanned
ok "reads dark text"                  '[ "$(get)" = "Invoice 4821 is due on Friday" ]'
scan; at 52 502; xdotool mousedown 1; sleep 0.1; xdotool mousemove 200 520; sleep 0.1; xdotool mousemove 395 538; sleep 0.1
xdotool mouseup 1; sleep 3
ok "reads light text on dark"         '[ "$(get)" = "npm install finished" ]'
veil() { xwininfo -name "hoverpill scan" >/dev/null 2>&1; }
scan;                                 ok "scan covers the screen"     veil
key Escape; sleep 0.5
ok "escape cancels the scan"          '! veil && xwininfo -name hoverpill | grep -q IsViewable'
scan; at 500 400; xdotool mousedown 1; sleep 0.1; xdotool mousemove 600 480; sleep 0.1; xdotool mouseup 1; sleep 2.5
ok "empty area leaves clipboard alone" '[ "$(get)" = "npm install finished" ]'
xsetroot -solid '#b9c4cf'
away 4
xdotool mousemove 450 20 mousedown 1; sleep 0.05
for y in 200 400 600 670; do xdotool mousemove 450 $y; sleep 0.05; done
sleep 0.3; xdotool mouseup 1; sleep 0.3
ok "drag saves position"              '[ -s "$XDG_CONFIG_HOME/hoverpill/position" ]'
at 450 672; sleep 1.2; shot 7-bottom
at 100 100; sleep 4.5
state() { xwininfo -name hoverpill | grep -c IsViewable; }
xclock 2>/dev/null & CLOCK=$!; sleep 0.5; W=$(xdotool search --class xclock | tail -1)
xprop -root -f _NET_ACTIVE_WINDOW 32x -set _NET_ACTIVE_WINDOW "$W"
xprop -id "$W" -f _NET_WM_STATE 32a -set _NET_WM_STATE _NET_WM_STATE_FULLSCREEN; sleep 0.4
ok "hides for fullscreen apps"        '[ -n "$W" ] && [ $(state) = 0 ]'
xprop -id "$W" -remove _NET_WM_STATE; sleep 0.4
ok "comes back afterwards"            '[ $(state) = 1 ]'
kill $CLOCK; sleep 0.3
ok "second copy refuses to start"     './hoverpill 2>&1 | grep -q "already running"'
kill $PILL; wait $PILL 2>/dev/null; unset HOVERPILL_TEST_POLL; ./hoverpill 2>> "$OUT/stderr.log" & PILL=$!
sleep 1; at 450 672; sleep 1; shot 8-restarted
at 100 100; sleep 5
t0=$(awk '{print $14+$15}' /proc/$PILL/stat); w0=$(awk '/ctxt/{s+=$2}END{print s}' /proc/$PILL/status)
sleep 5
t1=$(awk '{print $14+$15}' /proc/$PILL/stat); w1=$(awk '/ctxt/{s+=$2}END{print s}' /proc/$PILL/status)
ok "idle: $((t1 - t0)) CPU ticks and $((w1 - w0)) wakeups in 5s" '[ $((t1 - t0)) -le 1 ] && [ $((w1 - w0)) -le 30 ]'
grep -E '^(Rss|Pss|Private_Dirty|Private_Clean):' /proc/$PILL/smaps_rollup
kill $PILL; wait $PILL 2>/dev/null
hogtest | sleep 8 & # exists but does nothing; any amount of free memory now counts as low
HOVERPILL_TEST_POLL=1 HOVERPILL_TEST_LOW_MEM=101 ./hoverpill 2>> "$OUT/stderr.log" & PILL=$!
sleep 3.5; shot 15-memory
ok "low memory pops up"               '[ $(import -window root -crop 1x300+450+400 +repage -depth 8 txt:- | grep -vcE "#B9C4CF|#000000|^# ") -gt 70 ]'
# --- the blob
kill $PILL; wait $PILL 2>/dev/null; sleep 4
away 0; start_at 300 100
sleep 4; at 300 110; xdotool mousedown 1; sleep 0.05
for x in 330 370 420 480; do xdotool mousemove $x 130; sleep 0.02; done
xdotool mouseup 1; sleep 0.15; a=$(frame); b=$(frame); shot 26-thrown
ok "a flick keeps it flying"          '[ "$a" != "$b" ]'
away 4; read -r x y < "$POS"
ok "it lands on screen and stays"     '[ $x -ge 40 ] && [ $x -le 860 ] && [ $y -ge 0 ] && [ $y -le 668 ] && [ "$x $y" != "300 100" ]'
stop; start_at 300 100; sleep 4
at 300 110; sleep 1; p0=$(where)
for i in 1 2 3 4 5; do at 382 113; xdotool click 1; sleep 0.12; done # the face, on the panel at x 130..470
sleep 0.3; shot 27-huff; p1=$(where); sleep 1
ok "five pokes and it storms off"     '[ "$p0" != "$p1" ]'
away 5
ok "it comes back when calm"          '[ "$(where)" = "$p0" ] && [ "$(pos)" = "300 100" ]'
stop; start_at 300 100 2; away 5; shot 28-asleep-playing
./hoverpill --done 1 20 'make all'; sleep 1; at 300 120; xdotool click 1; away 0.4; shot 29-faint; sleep 4
./hoverpill --done 0 20 'make all'; sleep 0.45; shot 30-confetti; sleep 10
at 300 110; xdotool click 3; sleep 0.4; shot 31-serious
ok "right-click turns the fun off"    'grep -qx fun=0 "$SET"'
away 2; at 300 110; xdotool mousedown 1; for x in 330 370 420 480; do xdotool mousemove $x 130; sleep 0.02; done
xdotool mouseup 1; sleep 0.15; sleep 1
ok "no throwing in serious mode"      '[ "$(pos)" = "480 120" ]' # exactly where it was let go
away 1; stop; start_at 450 8; at 450 20; sleep 0.8; xdotool click 3; sleep 0.3
ok "right-click brings it back"       'grep -qx fun=1 "$SET"'
away 2; echo '450 668' > "$POS"; stop; start_at 450 668

# --- settings: gear at x 580, y 22; rows from y 154, 28px each
stop; away 0; start_at 450 8; sleep 3
at 450 20; sleep 1; click 580 22; shot 32-settings
setting $Alerts 0; shot 32-alerts; away
echo hi > "$D/quiet.bin"; sleep 1.5
ok "downloads off: no pop-up"         'grep -qx downloads=0 "$SET" && [ $(height) -lt 60 ]'
at 450 20; sleep 1; row 0; away
echo hi > "$D/loud.bin"; sleep 1.5
ok "downloads on again: pop-up"       '[ $(height) -gt 70 ]'
click 340 40; away
at 450 20; sleep 1; setting $Panel 1; setting $Alerts 1; click 602 141; shot 33-no-clipboard; away
put 'not recorded'; ./hoverpill --done 0 99 'make'; sleep 1
ok "clipboard and commands off: quiet" '[ $(height) -lt 60 ]'
at 450 20; sleep 1; click 580 22; setting $Panel 1; setting $Alerts 1; click 602 141; click 320 141; shot 34-clipboard-back
ok "nothing was recorded while off"   'grep -qx clipboard=1 "$SET" && [ "$(get)" = "not recorded" ]'
away; stop

# --- focus timer: stopwatch at x 558, y 22
export HOVERPILL_TEST_FOCUS=4; start_at 450 8; sleep 3
at 558 14; sleep 1; at 558 22; xdotool click 4; sleep 0.3; shot 35-focus-hint
ok "scroll sets the minutes"          'grep -qx focus=30 "$SET"'
click 558 22; away 1.2; shot 36-focusing; sleep 3.5; shot 37-break
ok "focus ends with a pop-up"         '[ $(height) -gt 70 ]'
click 570 75; away 1; shot 38-on-break; sleep 4
ok "break ends with a pop-up"         '[ $(height) -gt 70 ]'
click 490 75; away 5
ok "stop ends the cycle"              '[ $(height) -lt 60 ]'
stop; unset HOVERPILL_TEST_FOCUS
for m in 40 60 90; do # real lengths: long ones once overflowed and ended at once
    sed -i "s/^focus=.*/focus=$m/" "$SET"; start_at 450 8; sleep 3.5
    at 450 20; sleep 1; click 558 22; sleep 2.6; shot 44-focus-$m
    read -r left < <(convert "$OUT/44-focus-$m.png" -crop 180x18+362+13 +repage -resize 400% -negate - | tesseract stdin stdout --psm 7 2>/dev/null)
    away 2
    ok "a $m minute timer starts at $m minutes ($left)" '[ $(height) -lt 60 ] && case "$left" in $((m - 1)):5*) true;; *) false;; esac'
    stop
done

# --- guess the song, birthdays
sed -i 's/^guess=.*/guess=1/' "$SET"; start_at 450 8; sleep 0.5; shot 39-guess
at 450 20; sleep 1; click 380 110; xdotool type --delay 20 'wrong song'; key Return; shot 40-nope
xdotool type --delay 20 'a really long song title that cannot possibly fit'; key Return; sleep 0.3; shot 41-right
ok "guesses are not saved as notes"   '! grep -qE "wrong song|really long" "$NOTES"'
sleep 4; click 380 110; xdotool type --delay 20 'birthday 14 march'; key Return
ok "birthday is remembered"           'grep -qx birthday=314 "$SET" && ! grep -q birthday "$NOTES"'
click 380 110; xdotool type --delay 20 'birthday cake for sam'; key Return
ok "other birthday notes are just notes" 'grep -q "birthday cake for sam" "$NOTES"'
away; stop; sed -i 's/^guess=.*/guess=0/' "$SET"
HOVERPILL_TEST_DATE=314 start_at 450 8; sleep 4; shot 42-birthday; stop

# --- sizes
for z in 0 2; do
    sed -i "s/^size=.*/size=$z/" "$SET"; start_at 450 8; sleep 3.5
    at 450 18; sleep 1; n=$(calls PlayPause)
    [ $z = 2 ] && click $((450 + 111 * 125 / 100)) $((8 + 40 * 125 / 100)) || click $((450 + 111 * 85 / 100)) $((8 + 40 * 85 / 100))
    shot 43-size-$z
    ok "play button works at size $z"  '[ $(calls PlayPause) = $((n + 1)) ]'
    away; stop
done
sed -i "s/^size=.*/size=1/" "$SET"; start_at 450 668

# --- on and off
up() { xwininfo -name hoverpill >/dev/null 2>&1; }
OFF=$XDG_CONFIG_HOME/hoverpill/off
./hoverpill --off; sleep 0.5;         ok "--off quits the program"    '! up && ! kill -0 $PILL 2>/dev/null'
./hoverpill --login; sleep 0.5;       ok "stays off at login"         '! up && [ -e "$OFF" ]'
./hoverpill --toggle; sleep 1;        ok "--toggle brings it back"    'up && [ ! -e "$OFF" ]'
./hoverpill --toggle; sleep 0.5;      ok "--toggle turns it off"      '! up && [ -e "$OFF" ]'
./hoverpill --on; sleep 1;            ok "--on brings it back"        up
read -r cx py < "$XDG_CONFIG_HOME/hoverpill/position"
at $cx $((py + 10)); sleep 1.2        # one pinned row: the panel is 184 tall and opens upwards
at $((cx + 152)) $((py + 32 - 184 + 14)); sleep 0.3; shot 25-power
click $((cx + 152)) $((py + 32 - 184 + 14))
ok "power button turns it off"        '! up && [ -e "$OFF" ]'
ok "nothing on stderr"                '[ ! -s "$OUT/stderr.log" ]'
[ "$PART" = 1 ] || { stop; . tests/part2.sh; . tests/part3.sh; }
echo "screenshots: $OUT"
exit $((fails > 0))
