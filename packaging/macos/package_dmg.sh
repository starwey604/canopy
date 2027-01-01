#!/usr/bin/env bash
set -euo pipefail

APP_PATH=""
VERSION=""
OUTPUT_DIR=""
ARCH=""
SIGN_IDENTITY="${APPLE_SIGN_IDENTITY:--}"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --app) APP_PATH="$2"; shift 2 ;;
        --version) VERSION="$2"; shift 2 ;;
        --output-dir) OUTPUT_DIR="$2"; shift 2 ;;
        --arch) ARCH="$2"; shift 2 ;;
        *) echo "Unknown argument: $1" >&2; exit 2 ;;
    esac
done

: "${APP_PATH:?--app is required}"
: "${VERSION:?--version is required}"
: "${OUTPUT_DIR:?--output-dir is required}"

if [[ ! -d "$APP_PATH" ]]; then
    echo "App bundle not found: $APP_PATH" >&2
    exit 1
fi

ARCH="${ARCH:-$(uname -m)}"
BREW_PREFIX="$(brew --prefix 2>/dev/null || echo /opt/homebrew)"
mkdir -p "$OUTPUT_DIR"
OUTPUT_DIR="$(cd "$OUTPUT_DIR" && pwd)"

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

STAGE_APP="${WORK}/Canopy.app"
cp -R "$APP_PATH" "$STAGE_APP"
FRAMEWORKS="${STAGE_APP}/Contents/Frameworks"
RESOURCES="${STAGE_APP}/Contents/Resources"
MAIN_BIN="${STAGE_APP}/Contents/MacOS/Canopy"
mkdir -p "$FRAMEWORKS" "${RESOURCES}/share/glib-2.0/schemas" "${RESOURCES}/share/icons"

# 1. Copy GTK4 / GLib schemas and compile them inside the bundle
if [[ -d "${BREW_PREFIX}/share/glib-2.0/schemas" ]]; then
    find "${BREW_PREFIX}/share/glib-2.0/schemas" -maxdepth 1 \( -name '*.gschema.xml' -o -name 'gschema.dtd' \) \
        -exec cp -L {} "${RESOURCES}/share/glib-2.0/schemas/" \;
    glib-compile-schemas "${RESOURCES}/share/glib-2.0/schemas"
fi

# 2. Copy hicolor icon theme index
if [[ -d "${BREW_PREFIX}/share/icons/hicolor" ]]; then
    cp -RL "${BREW_PREFIX}/share/icons/hicolor" "${RESOURCES}/share/icons/hicolor"
fi

# 3. Copy gdk-pixbuf loaders (SVG, PNG, etc.) and build a relocatable loaders.cache
PIXBUF_LOADERS_DST="${RESOURCES}/lib/gdk-pixbuf-2.0/loaders"
PIXBUF_CACHE_DST="${RESOURCES}/lib/gdk-pixbuf-2.0/loaders.cache"
PIXBUF_DIR="$(find "${BREW_PREFIX}/lib/gdk-pixbuf-2.0" -maxdepth 2 -type d -name loaders 2>/dev/null | head -n1 || true)"
if [[ -n "$PIXBUF_DIR" && -d "$PIXBUF_DIR" ]]; then
    mkdir -p "$PIXBUF_LOADERS_DST"
    find "$PIXBUF_DIR" -maxdepth 1 -name '*.so' -exec cp -L {} "${PIXBUF_LOADERS_DST}/" \;
    if command -v gdk-pixbuf-query-loaders >/dev/null 2>&1; then
        python3 - "$PIXBUF_DIR" "$PIXBUF_CACHE_DST" <<'PY'
import subprocess, sys
from pathlib import Path

src_dir = Path(sys.argv[1])
cache_file = Path(sys.argv[2])
modules = sorted(str(p) for p in src_dir.glob("*.so"))
if modules:
    out = subprocess.check_output(["gdk-pixbuf-query-loaders", *modules], text=True)
    reloc = out.replace(str(src_dir), "@executable_path/../Resources/lib/gdk-pixbuf-2.0/loaders")
    cache_file.write_text(reloc, encoding="utf-8")
PY
    fi
fi

# 4. Recursively bundle all non-system dylibs into Contents/Frameworks and rewrite install names
python3 - "$MAIN_BIN" "$FRAMEWORKS" "$PIXBUF_LOADERS_DST" "$BREW_PREFIX" <<'PY'
from __future__ import annotations
import os
import shutil
import subprocess
import sys
from collections import deque
from pathlib import Path

main_bin = Path(sys.argv[1]).resolve()
frameworks = Path(sys.argv[2]).resolve()
loaders_dir = Path(sys.argv[3]).resolve()
brew_prefix = Path(sys.argv[4]).resolve()

SYSTEM_PREFIXES = ("/usr/lib/", "/System/Library/")

def run(cmd):
    return subprocess.check_output(cmd, text=True)

def get_install_id(binary: Path) -> str | None:
    out = run(["otool", "-D", str(binary)]).splitlines()
    return out[1].strip() if len(out) > 1 and out[1].strip() else None

def list_deps(binary: Path):
    out = run(["otool", "-L", str(binary)])
    self_id = get_install_id(binary)
    deps = []
    for line in out.splitlines()[1:]:
        line = line.strip()
        if not line:
            continue
        dep = line.split(" (", 1)[0].strip()
        if self_id and dep == self_id:
            continue
        deps.append(dep)
    return deps

def list_rpaths(binary: Path):
    out = run(["otool", "-l", str(binary)])
    rpaths = []
    lines = out.splitlines()
    for i, line in enumerate(lines):
        if "cmd LC_RPATH" in line:
            for j in range(i + 1, min(i + 5, len(lines))):
                s = lines[j].strip()
                if s.startswith("path "):
                    rpaths.append(s[5:].split(" (offset", 1)[0].strip())
                    break
    return rpaths

def is_system(dep: str) -> bool:
    return dep.startswith(SYSTEM_PREFIXES)

def resolve_dep(dep: str, requester: Path, rpaths: list[str]) -> Path | None:
    if dep.startswith("@rpath/"):
        rel = dep[len("@rpath/"):]
        candidates = [frameworks / rel, brew_prefix / "lib" / rel]
        for rp in rpaths:
            if rp.startswith("@executable_path/"):
                base = main_bin.parent / rp[len("@executable_path/"):]
                candidates.append(base / rel)
            elif rp.startswith("@loader_path/"):
                base = requester.parent / rp[len("@loader_path/"):]
                candidates.append(base / rel)
            else:
                candidates.append(Path(rp) / rel)
        for c in candidates:
            if c.exists():
                return c.resolve()
        return None
    if dep.startswith("@loader_path/"):
        c = requester.parent / dep[len("@loader_path/"):]
        return c.resolve() if c.exists() else None
    if dep.startswith("@executable_path/"):
        c = main_bin.parent / dep[len("@executable_path/"):]
        return c.resolve() if c.exists() else None
    p = Path(dep)
    return p.resolve() if p.exists() else None

# Collect roots: main binary, pre-bundled frameworks (e.g. libwispcan.1.dylib), and pixbuf loaders
roots: list[Path] = [main_bin]
for existing in sorted(frameworks.glob("*.dylib")):
    roots.append(existing)
if loaders_dir.is_dir():
    for mod in sorted(loaders_dir.iterdir()):
        if mod.suffix in (".so", ".dylib") and mod.is_file():
            roots.append(mod)

# Map original source path -> bundled filename inside Frameworks, and queue binaries to inspect
queued: set[Path] = set()
queue: deque[Path] = deque()
original_of: dict[Path, Path] = {}

def enqueue(binary: Path, orig: Path):
    if binary not in queued:
        queued.add(binary)
        original_of[binary] = orig
        queue.append(binary)

for r in roots:
    enqueue(r, r)

rewrites: dict[Path, list[tuple[str, str]]] = {}

while queue:
    binary = queue.popleft()
    orig = original_of[binary]
    rpaths = list_rpaths(orig)
    deps = list_deps(binary)
    changes = []
    for dep in deps:
        if is_system(dep):
            continue
        # Skip self ID entry
        if binary.parent == frameworks and dep in (f"@rpath/{binary.name}", str(orig)):
            continue
        resolved = resolve_dep(dep, orig, rpaths)
        if resolved is None:
            raise RuntimeError(f"Unresolved dependency '{dep}' required by {binary}")
        if is_system(str(resolved)):
            continue
        # Preserve the referenced basename (e.g. libgtk-4.1.dylib) so SONAME stays intact
        ref_name = Path(dep).name if not dep.startswith("@") else dep.split("/")[-1]
        dst = frameworks / ref_name
        if not dst.exists():
            shutil.copy2(resolved, dst)
            os.chmod(dst, 0o755)
            enqueue(dst, resolved)
        elif dst not in queued:
            enqueue(dst, resolved)
        target = f"@rpath/{ref_name}"
        if dep != target:
            changes.append((dep, target))
    if changes:
        rewrites[binary] = changes

def quiet_call(cmd):
    subprocess.check_call(cmd, stderr=subprocess.DEVNULL)

# Strip non-bundle absolute RPATHs from main binary and ensure @executable_path/../Frameworks exists
main_rpaths = list_rpaths(main_bin)
for rp in main_rpaths:
    if rp != "@executable_path/../Frameworks":
        quiet_call(["install_name_tool", "-delete_rpath", rp, str(main_bin)])
if "@executable_path/../Frameworks" not in main_rpaths:
    quiet_call(["install_name_tool", "-add_rpath", "@executable_path/../Frameworks", str(main_bin)])

# Set @rpath/<name> ID on all bundled frameworks and @loader_path/<name> on pixbuf loaders
for fw in sorted(frameworks.glob("*.dylib")):
    os.chmod(fw, 0o755)
    quiet_call(["install_name_tool", "-id", f"@rpath/{fw.name}", str(fw)])

if loaders_dir.is_dir():
    for mod in sorted(loaders_dir.glob("*.so")):
        os.chmod(mod, 0o755)
        quiet_call(["install_name_tool", "-id", f"@loader_path/{mod.name}", str(mod)])

for binary, changes in rewrites.items():
    os.chmod(binary, 0o755)
    args = ["install_name_tool"]
    for old, new in changes:
        args.extend(["-change", old, new])
    args.append(str(binary))
    quiet_call(args)

# Verify zero external non-system dependencies or IDs remain
for binary in queued:
    check_list = list_deps(binary)
    bid = get_install_id(binary)
    if bid:
        check_list.append(bid)
    for dep in check_list:
        if dep.startswith("/opt/homebrew") or dep.startswith("/usr/local") or dep.startswith("/Users/"):
            raise RuntimeError(f"External dependency leaked in {binary}: {dep}")

print(f"Bundled {len(list(frameworks.glob('*.dylib')))} dylibs into {frameworks}")
PY

# 5. Sign frameworks, loaders, and the app bundle (ad-hoc by default)
find "$FRAMEWORKS" -maxdepth 1 -type f -name '*.dylib' -exec codesign --force --sign "$SIGN_IDENTITY" {} \;
if [[ -d "$PIXBUF_LOADERS_DST" ]]; then
    find "$PIXBUF_LOADERS_DST" -maxdepth 1 -type f \( -name '*.so' -o -name '*.dylib' \) -exec codesign --force --sign "$SIGN_IDENTITY" {} \;
fi
codesign --force --sign "$SIGN_IDENTITY" "$STAGE_APP"
codesign --verify --deep --strict "$STAGE_APP"

# 6. Create compressed DMG with /Applications drop link
DMG_STAGE="${WORK}/dmg"
mkdir -p "$DMG_STAGE"
cp -R "$STAGE_APP" "${DMG_STAGE}/Canopy.app"
ln -s /Applications "${DMG_STAGE}/Applications"

DMG_PATH="${OUTPUT_DIR}/Canopy-${VERSION}-macos-${ARCH}.dmg"
rm -f "$DMG_PATH"
hdiutil create -volname "Canopy ${VERSION}" -srcfolder "$DMG_STAGE" -ov -format UDZO "$DMG_PATH"
ls -lh "$DMG_PATH"
