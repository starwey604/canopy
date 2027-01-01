#!/usr/bin/env bash
set -euo pipefail

BUILD_DIR=""
SOURCE_DIR=""
VERSION=""
OUTPUT_DIR=""
ARCH=""

while [[ $# -gt 0 ]]; do
    case "$1" in
        --build-dir) BUILD_DIR="$2"; shift 2 ;;
        --source-dir) SOURCE_DIR="$2"; shift 2 ;;
        --version) VERSION="$2"; shift 2 ;;
        --output-dir) OUTPUT_DIR="$2"; shift 2 ;;
        --arch) ARCH="$2"; shift 2 ;;
        *) echo "Unknown argument: $1" >&2; exit 2 ;;
    esac
done

: "${BUILD_DIR:?--build-dir is required}"
: "${SOURCE_DIR:?--source-dir is required}"
: "${VERSION:?--version is required}"
: "${OUTPUT_DIR:?--output-dir is required}"

UNAME_ARCH="${ARCH:-$(uname -m)}"
case "$UNAME_ARCH" in
    x86_64|amd64) TAR_ARCH="x86_64"; DEB_ARCH="amd64" ;;
    aarch64|arm64) TAR_ARCH="arm64"; DEB_ARCH="arm64" ;;
    *) TAR_ARCH="$UNAME_ARCH"; DEB_ARCH="$(dpkg --print-architecture)" ;;
esac

mkdir -p "$OUTPUT_DIR"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

# 1. Portable tar.xz archive
TAR_NAME="canopy-${VERSION}-linux-${TAR_ARCH}"
TAR_ROOT="${WORK}/${TAR_NAME}"
cmake --install "$BUILD_DIR" --prefix "$TAR_ROOT"
install -Dm644 "${SOURCE_DIR}/LICENSE" "${TAR_ROOT}/LICENSE"
install -Dm644 "${SOURCE_DIR}/README.md" "${TAR_ROOT}/README.md"
install -Dm644 "${SOURCE_DIR}/README.zh-CN.md" "${TAR_ROOT}/README.zh-CN.md"
tar -C "$WORK" -cJf "${OUTPUT_DIR}/${TAR_NAME}.tar.xz" "$TAR_NAME"

# 2. Debian .deb package
DEB_ROOT="${WORK}/deb"
cmake --install "$BUILD_DIR" --prefix "${DEB_ROOT}/usr"
mkdir -p "${DEB_ROOT}/lib/udev/rules.d"
if [[ -f "${DEB_ROOT}/usr/share/canopy/60-canopy.rules" ]]; then
    cp "${DEB_ROOT}/usr/share/canopy/60-canopy.rules" "${DEB_ROOT}/lib/udev/rules.d/60-canopy.rules"
else
    install -Dm644 "${SOURCE_DIR}/packaging/linux/60-canopy.rules" "${DEB_ROOT}/lib/udev/rules.d/60-canopy.rules"
fi
install -Dm644 "${SOURCE_DIR}/LICENSE" "${DEB_ROOT}/usr/share/doc/canopy/copyright"
ln -sf Canopy "${DEB_ROOT}/usr/bin/canopy"

# Compute shared library dependencies automatically via dpkg-shlibdeps
SHLIBS_DIR="${WORK}/shlibs"
mkdir -p "${SHLIBS_DIR}/debian"
cat > "${SHLIBS_DIR}/debian/control" <<EOF
Source: canopy
Section: electronics
Priority: optional
Maintainer: Canopy Developers <noreply@wispcan.org>

Package: canopy
Architecture: ${DEB_ARCH}
EOF

BINARIES=("${DEB_ROOT}/usr/bin/Canopy")
EXTRA_LIB_DIR=""
for libdir in "${DEB_ROOT}/usr/lib" "${DEB_ROOT}/usr/lib/${UNAME_ARCH}-linux-gnu"; do
    if [[ -d "$libdir" ]]; then
        while IFS= read -r -d '' so; do
            BINARIES+=("$so")
        done < <(find "$libdir" -maxdepth 1 -type f -name '*.so*' -print0)
        EXTRA_LIB_DIR="${EXTRA_LIB_DIR:+${EXTRA_LIB_DIR}:}${libdir}"
    fi
done

DEPENDS=""
if command -v dpkg-shlibdeps >/dev/null 2>&1; then
    (
        cd "$SHLIBS_DIR"
        SHLIB_ARGS=()
        if [[ -n "$EXTRA_LIB_DIR" ]]; then
            IFS=':' read -ra LIB_DIRS <<< "$EXTRA_LIB_DIR"
            for d in "${LIB_DIRS[@]}"; do
                SHLIB_ARGS+=("-l${d}")
            done
        fi
        dpkg-shlibdeps -O "${SHLIB_ARGS[@]}" --ignore-missing-info "${BINARIES[@]}" > "${WORK}/substvars"
    )
    DEPENDS="$(sed -n 's/^shlibs:Depends=//p' "${WORK}/substvars")"
fi
if [[ -z "$DEPENDS" ]]; then
    DEPENDS="libgtkmm-4.0-0 (>= 4.10), libgtk-4-1 (>= 4.14), libusb-1.0-0"
fi

INSTALLED_SIZE="$(du -sk "${DEB_ROOT}" | awk '{print $1}')"
# Debian version must start with a digit; strip any leading 'v'.
DEB_VERSION="${VERSION#v}"

mkdir -p "${DEB_ROOT}/DEBIAN"
cat > "${DEB_ROOT}/DEBIAN/control" <<EOF
Package: canopy
Version: ${DEB_VERSION}
Section: electronics
Priority: optional
Architecture: ${DEB_ARCH}
Installed-Size: ${INSTALLED_SIZE}
Depends: ${DEPENDS}
Recommends: udev
Maintainer: Canopy Developers <noreply@wispcan.org>
Homepage: https://github.com/starwey604/canopy
Description: Cross-platform CAN & CAN FD workbench
 Canopy is a GTK4/gtkmm4 workbench for CAN and CAN FD bus monitoring,
 periodic transmission, WispCAN diagnostics/OTA, and motor commissioning.
EOF

install -Dm755 "${SOURCE_DIR}/packaging/linux/postinst" "${DEB_ROOT}/DEBIAN/postinst"
dpkg-deb --root-owner-group --build "$DEB_ROOT" "${OUTPUT_DIR}/canopy-${VERSION}-linux-${TAR_ARCH}.deb"

ls -lh "${OUTPUT_DIR}/canopy-${VERSION}-linux-${TAR_ARCH}.tar.xz" \
       "${OUTPUT_DIR}/canopy-${VERSION}-linux-${TAR_ARCH}.deb"
