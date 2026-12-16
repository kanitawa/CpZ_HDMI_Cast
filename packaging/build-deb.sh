#!/bin/sh
set -eu

VERSION="${VERSION:-0.1.0}"
ARCH="${ARCH:-$(dpkg --print-architecture)}"
PKG_NAME="cpz-hdmi-cast"
ROOT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
DIST_DIR="${ROOT_DIR}/dist"
STAGE_DIR="$(mktemp -d "${TMPDIR:-/tmp}/${PKG_NAME}-deb.XXXXXX")"
chmod 0755 "$STAGE_DIR"

cleanup() {
    rm -rf "$STAGE_DIR"
}
trap cleanup EXIT INT TERM

cd "$ROOT_DIR"

make clean
make all

if command -v strip >/dev/null 2>&1; then
    strip --strip-unneeded cpz-hdmi-cast cpz-hdmi-cast-tui
fi

make install DESTDIR="$STAGE_DIR" PREFIX=/usr

mkdir -p "${STAGE_DIR}/DEBIAN"
chmod 0755 "${STAGE_DIR}/DEBIAN"

INSTALLED_SIZE="$(du -sk "$STAGE_DIR" | awk '{print $1}')"

sed \
    -e "s|@VERSION@|${VERSION}|g" \
    -e "s|@ARCH@|${ARCH}|g" \
    -e "s|@INSTALLED_SIZE@|${INSTALLED_SIZE}|g" \
    packaging/DEBIAN/control.in > "${STAGE_DIR}/DEBIAN/control"
chmod 0644 "${STAGE_DIR}/DEBIAN/control"

for script in postinst prerm postrm; do
    install -m 0755 "packaging/DEBIAN/${script}" "${STAGE_DIR}/DEBIAN/${script}"
done

(
    cd "$STAGE_DIR"
    find . -type f ! -path './DEBIAN/*' -printf '%P\n' | LC_ALL=C sort | xargs md5sum > DEBIAN/md5sums
)
chmod 0644 "${STAGE_DIR}/DEBIAN/md5sums"

mkdir -p "$DIST_DIR"
DEB_PATH="${DIST_DIR}/${PKG_NAME}_${VERSION}_${ARCH}.deb"
dpkg-deb --build --root-owner-group "$STAGE_DIR" "$DEB_PATH"

(
    cd "$DIST_DIR"
    sha256sum "$(basename "$DEB_PATH")" > "$(basename "$DEB_PATH").sha256"
)

echo "Built: ${DEB_PATH}"
