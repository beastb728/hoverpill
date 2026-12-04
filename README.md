<p align="center">
  <img src="docs/banner.svg" alt="hoverpill: music, copies, files and focus in one tiny pill" width="100%">
</p>

<p align="center">
  <a href="https://github.com/beastb728/hoverpill/releases/latest"><img src="https://img.shields.io/github/v/release/beastb728/hoverpill?style=for-the-badge&color=ff5f8f&labelColor=1a1440&label=release" alt="Latest release"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/licence-MIT-8f6bd8?style=for-the-badge&labelColor=1a1440" alt="MIT licence"></a>
  <img src="https://img.shields.io/badge/linux-X11-ffd36b?style=for-the-badge&labelColor=1a1440" alt="Linux, X11">
  <img src="https://img.shields.io/badge/written_in-C-5fb8ff?style=for-the-badge&labelColor=1a1440" alt="Written in C">
</p>

<h3 align="center">A tiny see-through pill that floats on your desktop.<br>Hover for superpowers. Throw it for fun.</h3>

<p align="center">
  <a href="#get-it"><b>Get it</b></a> &nbsp;·&nbsp;
  <a href="#what-it-does"><b>What it does</b></a> &nbsp;·&nbsp;
  <a href="#meet-the-blob"><b>Meet the blob</b></a> &nbsp;·&nbsp;
  <a href="docs/GUIDE.md"><b>Full guide</b></a>
</p>

<p align="center">
  <img src="docs/demo.gif" alt="The pill opening, doing a sum, eating a picture, riding on a window, falling off and being thrown" width="720">
</p>

## What it does

<table>
<tr>
<td width="50%" valign="top">
<img src="docs/music.png" alt="The open panel, with music controls and copied text">
<h3>🎧 Runs your music</h3>
Play, skip and switch between Spotify, your browser and anything else that's playing. Set the volume
of each app, or type <code>sleep 30m</code> to fade out at bedtime.
</td>
<td width="50%" valign="top">
<img src="docs/lyrics.png" alt="The pill showing a line of lyrics">
<h3>🎤 Sings along</h3>
Switch on lyrics and the pill shows each line as it's sung. Or play <b>Guess the song</b>: it hides
the title, and you type your guess.
</td>
</tr>
<tr>
<td valign="top">
<img src="docs/box.png" alt="Typing a sum into the one box">
<h3>⚡ One box for everything</h3>
Press <kbd>Ctrl</kbd>+<kbd>Alt</kbd>+<kbd>B</kbd> and type. Sums, apps, timers and notes all go in the
same place, and it searches the last 50 things you copied.
</td>
<td valign="top">
<img src="docs/phone.png" alt="A QR code for sending something to a phone">
<h3>📱 Talks to your phone</h3>
Drop files on the pill to keep them handy. Scan a code to send them to your phone, or to send photos
back. No app or account, just the same Wi-Fi.
</td>
</tr>
<tr>
<td valign="top">
<img src="docs/focus.png" alt="The blob glaring during a focus session">
<h3>👀 Guards your focus</h3>
Start a focus timer and the pill's border drains as time passes. Open YouTube and the blob glares at
you. Stay there and it storms off.
</td>
<td valign="top">
<h3>✨ And the small things</h3>
<ul>
<li><b>Copy text off the screen</b>, even from a picture or a video</li>
<li><b>Paste in order:</b> copy three things, paste them one by one</li>
<li><b>Shrink and convert</b> pictures, merge PDFs, zip files</li>
<li><b>See your local servers</b> and stop them with a click</li>
<li><b>Pop-ups</b> when a download lands, a slow command ends or an app hogs the CPU</li>
<li><b>An off switch</b> for each of them</li>
</ul>
</td>
</tr>
</table>

## Meet the blob

It lives in the pill, and it has opinions.

<p align="center"><img src="docs/hats.png" alt="The blob as a wizard, pirate, king, chef, cowboy and detective" width="780"></p>

| Do this | And it will |
| :-- | :-- |
| 🤾 **Throw it** | Bounce off the edges of your screen, and get dizzy |
| 🪟 **Drop it on a window's top edge** | Sit there, ride along, and fall off when the window closes |
| 🍕 **Feed it** | Go starry-eyed at pictures, fill its cheeks with a zip, burp after a huge file |
| 🪶 **Tickle it** | Giggle |
| 👉 **Poke it five times** | Storm off in a huff |
| 🎶 **Play two apps at once** | Bring a friend |
| 🌙 **Stay up past 1 am** | Put its pyjamas on |
| 🧐 **Right-click it** | Be serious. All of this goes away until you right-click again. |

<p align="center"><img src="docs/colours.png" alt="Colours: from the album cover, slime, lava, galaxy, ocean and candy" width="780"></p>

<p align="center"><i>It takes its colour from the album cover, or pick slime, lava, galaxy, ocean or candy.</i></p>

## Get it

> [!IMPORTANT]
> **hoverpill needs an X11 session.** Wayland doesn't let an app float freely, follow other windows or
> see the mouse, so it isn't supported. Many desktops let you choose an Xorg session from the gear on
> the login screen.

**Ubuntu and Debian:** download the `.deb` from the
[latest release](https://github.com/beastb728/hoverpill/releases/latest), then:

```sh
sudo apt install ./hoverpill_*.deb
```

Open **Hoverpill** from your apps menu and the blob will show you around. It's built on Ubuntu 22.04,
so it needs that or something newer.

<details>
<summary><b>Build it from source</b></summary>
<br>

```sh
sudo apt install build-essential pkg-config libxext-dev libxfixes-dev libxrandr-dev \
  libpango1.0-dev libgdk-pixbuf-2.0-dev curl pulseaudio-utils \
  tesseract-ocr imagemagick poppler-utils zip
git clone https://github.com/beastb728/hoverpill && cd hoverpill
make install     # to ~/.local/bin
make autostart   # also start it at login
```

`make uninstall` removes it, and `make deb` builds the package.
</details>

## Small on purpose

| 📦 Download | About 100 KB |
| :-- | :-- |
| 🧠 **Memory** | 11 to 17 MB, most of it shared with other apps |
| 🔋 **CPU** | Under 1% of one core when left alone, and about 1% with the mouse right next to it |
| 🔒 **Privacy** | No account and no tracking. It goes online for album covers, and for lyrics if you switch them on. [Details](docs/GUIDE.md#privacy) |

<details>
<summary><b>How it has grown</b></summary>
<br>

- 0.1: pill, music, copy history, pinned snippets
- 0.2: pop-ups for resource hogs, finished commands and downloads; quick note
- 0.3: port list, app volume mixer
- 0.4: drop shelf, text from screen
- 0.5: turn it off and on
- 0.6: the blob, throwing, wobble, confetti
- 0.7: settings, focus timer, outfits, guess the song
- 0.8: send to phone, file actions, one box, focus guard, colours, tickling
- 0.9: switch between players, forgiving guesses, choose the seconds
- 0.10: lyrics, sleep timer, copy search, paste in order, from phone, hats, sitting on windows, a friend
- 0.11: settings in four pages, a hello on first run
- 1.0: a package, an icon, a licence
</details>

## Help out

Found a bug, or want a new hat? [Open an issue](https://github.com/beastb728/hoverpill/issues). Nearly
all of the code is in [`src/hoverpill.c`](src/hoverpill.c). `tests/run.sh` runs the real program on a
nested screen with a pretend music player. All of it takes about 20 minutes; `PART=1`, `2` or `3` runs a part.

<p align="center">
  <br>
  <img src="docs/hoverpill.svg" alt="" width="72"><br>
  <sub><a href="LICENSE">MIT licence</a> · If it made you smile, a ⭐ makes the blob happy.</sub>
</p>
