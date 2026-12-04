#!/bin/sh
# Builds hoverpill_VERSION_ARCH.deb in the current folder. Run it with: make deb
set -eu
umask 022
here=$PWD
arch=$(dpkg --print-architecture)
tmp=$(mktemp -d) # a fresh folder every time; the system clears it
pkg=$tmp/pkg

$MAKE install DESTDIR="$pkg" PREFIX=/usr > /dev/null
chmod 755 "$pkg"
strip "$pkg/usr/bin/hoverpill"
install -Dm644 LICENSE "$pkg/usr/share/doc/hoverpill/copyright"
install -d "$pkg/etc/xdg/autostart" "$pkg/DEBIAN" "$tmp/debian"
printf '[Desktop Entry]\nType=Application\nName=Hoverpill\nExec=/usr/bin/hoverpill --login\nNoDisplay=true\n' \
    > "$pkg/etc/xdg/autostart/hoverpill.desktop"
echo /etc/xdg/autostart/hoverpill.desktop > "$pkg/DEBIAN/conffiles"

# dpkg-shlibdeps wants a source package to look at
printf 'Source: hoverpill\n\nPackage: hoverpill\nArchitecture: any\n' > "$tmp/debian/control"
cd "$tmp"
libs=$(dpkg-shlibdeps -O pkg/usr/bin/hoverpill | sed -n 's/^shlibs:Depends=//p')
[ -n "$libs" ]
cat > "$pkg/DEBIAN/control" <<EOF
Package: hoverpill
Version: $VERSION
Architecture: $arch
Maintainer: beastb728 <515.ishaansingh@gmail.com>
Section: utils
Priority: optional
Installed-Size: $(du -sk pkg/usr | cut -f1)
Depends: $libs, curl, pulseaudio-utils, libglib2.0-bin, xdg-utils
Recommends: tesseract-ocr, imagemagick, poppler-utils, zip
Homepage: https://github.com/beastb728/hoverpill
Description: small floating pill with music controls, notes and a blob
 Shows the current song, and opens into music controls, quick notes, copy
 history and a drop shelf when you hover over it. Needs an X11 session.
EOF
dpkg-deb --build --root-owner-group "$pkg" "$here/hoverpill_${VERSION}_$arch.deb"
