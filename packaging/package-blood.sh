#!/usr/bin/env bash
# Builds release archives for the native Linux (Blood) version of Pluto:
#   - dist/release/pluto-<version>-linux-amd64-blood.deb
#   - dist/release/pluto-<version>-linux-x86_64-blood.tar.gz
# Run inside the Ubuntu 24.04 build container (or Ubuntu 24.04 GitHub runner).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

VERSION="$(sed -n 's/^[[:space:]]*version:[[:space:]]*"\([^"]*\)"/\1/p' packages/pluto_app/package.blood | head -1)"
VERSION="${VERSION:-0.2.0}"
ARCH="$(dpkg --print-architecture)"
OUT_DIR="$ROOT/dist/release"
mkdir -p "$OUT_DIR"

# Ensure binaries are freshly built if not already present
if [[ ! -x "$ROOT/dist/pluto" || ! -f "$ROOT/dist/libpluto_guard.so" ]]; then
  blood build pluto_guard --emit cdylib -o "$ROOT/dist/libpluto_guard.so"
  blood build pluto_app.main -o "$ROOT/dist/pluto"
fi

# 1) Build Debian package (.deb)
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
STAGE="$WORK/pluto"

install -Dm755 "$ROOT/dist/pluto" "$STAGE/usr/bin/pluto"
install -Dm644 "$ROOT/dist/libpluto_guard.so" "$STAGE/usr/lib/pluto/libpluto_guard.so"
mkdir -p "$STAGE/usr/lib/pluto/magic-guard" "$STAGE/usr/lib/pluto/psl"
cp -a "$ROOT/assets/magic-guard/"*.txt "$STAGE/usr/lib/pluto/magic-guard/"
cp -a "$ROOT/assets/psl/public_suffix_list.dat" "$STAGE/usr/lib/pluto/psl/"

mkdir -p "$STAGE/usr/share/pluto/assets"
cp -a "$ROOT/assets/ui" "$ROOT/assets/mcp" "$ROOT/assets/psl" "$ROOT/assets/magic-guard" "$STAGE/usr/share/pluto/assets/"

install -Dm644 "$ROOT/packaging/deb/dev.pluto.Browser.desktop" "$STAGE/usr/share/applications/dev.pluto.Browser.desktop"
install -Dm644 "$ROOT/packaging/deb/dev.pluto.browser.policy" "$STAGE/usr/share/polkit-1/actions/dev.pluto.browser.policy"
install -Dm644 "$ROOT/packaging/deb/apparmor" "$STAGE/etc/apparmor.d/pluto"
install -Dm644 "$ROOT/assets/NOTICES.md" "$STAGE/usr/share/doc/pluto/NOTICES.md"
install -Dm644 "$ROOT/LICENSE" "$STAGE/usr/share/doc/pluto/LICENSE"
install -Dm644 "$ROOT/THIRD-PARTY-LICENSES.txt" "$STAGE/usr/share/doc/pluto/THIRD-PARTY-LICENSES.txt"

for size in 48 128 256; do
  icon="$STAGE/usr/share/icons/hicolor/${size}x${size}/apps/pluto.png"
  install -d "$(dirname "$icon")"
  convert "$ROOT/assets/pluto-logo.png" -resize "${size}x${size}" "$icon"
done

mkdir -p "$WORK/debian"
printf 'Source: pluto\n\nPackage: pluto\nArchitecture: any\n' >"$WORK/debian/control"
DEPENDS="$(cd "$WORK" && dpkg-shlibdeps -O pluto/usr/bin/pluto pluto/usr/lib/pluto/libpluto_guard.so 2>/dev/null | sed 's/^shlibs:Depends=//')"

install -d "$STAGE/DEBIAN"
cat >"$STAGE/DEBIAN/control" <<CONTROL
Package: pluto
Version: ${VERSION}
Architecture: ${ARCH}
Maintainer: Pluto <pluto@localhost>
Section: web
Priority: optional
Depends: ${DEPENDS}
Recommends: gnome-keyring | org.freedesktop.secrets, polkitd, pkexec, gstreamer1.0-plugins-good, gstreamer1.0-libav, fonts-ubuntu
Description: Pluto Browser (Blood) — floating glass islands and Magic Guard
 Native Linux rewrite of Pluto written in the Blood programming language
 using GTK 4 and WebKitGTK 6.0, with built-in Magic Guard ad/tracker blocking.
CONTROL
echo /etc/apparmor.d/pluto >"$STAGE/DEBIAN/conffiles"
install -m755 "$ROOT/packaging/deb/postinst" "$ROOT/packaging/deb/prerm" "$STAGE/DEBIAN/"

DEB_OUT="$OUT_DIR/pluto-${VERSION}-linux-${ARCH}-blood.deb"
dpkg-deb --root-owner-group --build "$STAGE" "$DEB_OUT"

# 2) Build portable Linux tarball (.tar.gz)
PORTABLE="$WORK/pluto-${VERSION}-linux-x86_64-blood"
mkdir -p "$PORTABLE/dist/magic-guard" "$PORTABLE/dist/psl" "$PORTABLE/assets"
install -m755 "$ROOT/dist/pluto" "$PORTABLE/dist/pluto"
install -m644 "$ROOT/dist/libpluto_guard.so" "$PORTABLE/dist/libpluto_guard.so"
cp -a "$ROOT/assets/magic-guard/"*.txt "$PORTABLE/dist/magic-guard/"
cp -a "$ROOT/assets/psl/public_suffix_list.dat" "$PORTABLE/dist/psl/"
cp -a "$ROOT/assets/ui" "$ROOT/assets/mcp" "$ROOT/assets/psl" "$ROOT/assets/magic-guard" "$PORTABLE/assets/"
install -m755 "$ROOT/run-pluto.sh" "$PORTABLE/run-pluto.sh"
install -m644 "$ROOT/LICENSE" "$ROOT/THIRD-PARTY-LICENSES.txt" "$PORTABLE/"

TAR_OUT="$OUT_DIR/pluto-${VERSION}-linux-x86_64-blood.tar.gz"
tar -C "$WORK" -czf "$TAR_OUT" "pluto-${VERSION}-linux-x86_64-blood"

ls -lh "$DEB_OUT" "$TAR_OUT"
