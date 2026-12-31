#!/usr/bin/env bash
# Builds dist/release/pluto-<version>-linux-x86_64-blood.rpm for Fedora and Bazzite.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

if [[ "${1:-}" != "--pack" ]]; then
  CONTAINER_BIN="${CONTAINER_BIN:-$(command -v podman || command -v docker)}"
  IMAGE="pluto-blood-fedora-rpm"
  "$CONTAINER_BIN" image inspect "$IMAGE" >/dev/null 2>&1 || \
    printf 'FROM registry.fedoraproject.org/fedora:latest\nRUN dnf -y --setopt=install_weak_deps=False install rpm-build ImageMagick && dnf clean all\n' | \
    "$CONTAINER_BIN" build -t "$IMAGE" -
  mkdir -p "$ROOT/dist/release"
  exec "$CONTAINER_BIN" run --rm --init -e HOME=/tmp \
    -v "$ROOT:/src:Z" -w /src "$IMAGE" bash /src/packaging/package-blood-rpm.sh --pack
fi

VERSION="$(sed -n 's/^[[:space:]]*version:[[:space:]]*"\([^"]*\)"/\1/p' packages/pluto_app/package.blood | head -1)"
VERSION="${VERSION:-0.2.0}"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
FILES="$WORK/files"

install -Dm755 "$ROOT/dist/pluto" "$FILES/usr/bin/pluto"
install -Dm755 "$ROOT/dist/libpluto_guard.so" "$FILES/usr/lib/pluto/libpluto_guard.so"
mkdir -p "$FILES/usr/lib/pluto/magic-guard" "$FILES/usr/lib/pluto/psl" "$FILES/usr/share/pluto/assets"
cp -a "$ROOT/assets/magic-guard/"*.txt "$FILES/usr/lib/pluto/magic-guard/"
cp -a "$ROOT/assets/psl/public_suffix_list.dat" "$FILES/usr/lib/pluto/psl/"
cp -a "$ROOT/assets/ui" "$ROOT/assets/mcp" "$ROOT/assets/psl" "$ROOT/assets/magic-guard" "$FILES/usr/share/pluto/assets/"

install -Dm644 "$ROOT/packaging/deb/dev.pluto.Browser.desktop" "$FILES/usr/share/applications/dev.pluto.Browser.desktop"
install -Dm644 "$ROOT/packaging/deb/dev.pluto.browser.policy" "$FILES/usr/share/polkit-1/actions/dev.pluto.browser.policy"
install -Dm644 "$ROOT/assets/NOTICES.md" "$FILES/usr/share/doc/pluto/NOTICES.md"
install -Dm644 "$ROOT/LICENSE" "$FILES/usr/share/doc/pluto/LICENSE"
install -Dm644 "$ROOT/THIRD-PARTY-LICENSES.txt" "$FILES/usr/share/doc/pluto/THIRD-PARTY-LICENSES.txt"

for size in 48 128 256; do
  icon="$FILES/usr/share/icons/hicolor/${size}x${size}/apps/pluto.png"
  install -d "$(dirname "$icon")"
  magick "$ROOT/assets/pluto-logo.png" -resize "${size}x${size}" "$icon"
done

cat >"$WORK/pluto.spec" <<SPEC
Name: pluto
Version: ${VERSION}
Release: 1.blood
Summary: Pluto Browser (Blood) — floating glass islands and Magic Guard
License: MIT
URL: https://github.com/M2AF/Pluto-Blood
Requires: bubblewrap, xdg-dbus-proxy, polkit, hicolor-icon-theme
Recommends: gstreamer1-plugins-good, gstreamer1-plugin-libav
%global debug_package %{nil}
%global __strip /bin/true
%description
Native Linux rewrite of Pluto written in the Blood programming language
using GTK 4 and WebKitGTK 6.0, with built-in Magic Guard ad/tracker blocking.
%install
cp -a ${FILES}/. %{buildroot}/
%files
%attr(755,root,root) /usr/bin/pluto
%dir %attr(755,root,root) /usr/lib/pluto
%attr(755,root,root) /usr/lib/pluto/libpluto_guard.so
/usr/lib/pluto/magic-guard
/usr/lib/pluto/psl
/usr/share/pluto
/usr/share/applications/dev.pluto.Browser.desktop
/usr/share/polkit-1/actions/dev.pluto.browser.policy
%doc /usr/share/doc/pluto/NOTICES.md
%license /usr/share/doc/pluto/LICENSE
%license /usr/share/doc/pluto/THIRD-PARTY-LICENSES.txt
/usr/share/icons/hicolor/*/apps/pluto.png
SPEC

rpmbuild -bb --quiet --define "_topdir $WORK/rpm" --define "_rpmdir $WORK/out" "$WORK/pluto.spec"
OUT="$ROOT/dist/release/pluto-${VERSION}-linux-x86_64-blood.rpm"
cp "$WORK"/out/x86_64/*.rpm "$OUT"
ls -lh "$OUT"
