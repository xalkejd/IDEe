#!/usr/bin/env bash
# Da eseguire su macOS con Homebrew:
#   brew install cmake ninja pkg-config gtk4 gtksourceview5 libuv dylibbundler
#   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build
#   packaging/macos/package.sh
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
APP="$ROOT/dist/IDEe.app"
BREW="$(brew --prefix)"
rm -rf "$APP"; mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources" "$APP/Contents/Frameworks"

cp "$ROOT/build/bin/IDEe" "$APP/Contents/MacOS/IDEe-bin"
cp "$ROOT/resources/icons/idee.icns" "$APP/Contents/Resources/IDEe.icns"

cat > "$APP/Contents/Info.plist" <<PL
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleName</key><string>IDEe</string>
  <key>CFBundleDisplayName</key><string>IDEe</string>
  <key>CFBundleIdentifier</key><string>com.idee.application</string>
  <key>CFBundleVersion</key><string>1.0</string>
  <key>CFBundleShortVersionString</key><string>1.0</string>
  <key>CFBundleExecutable</key><string>IDEe</string>
  <key>CFBundleIconFile</key><string>IDEe.icns</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>LSMinimumSystemVersion</key><string>12.0</string>
  <key>NSHighResolutionCapable</key><true/>
</dict></plist>
PL

# Copia le librerie dentro il bundle e riscrive i percorsi
dylibbundler -od -b -x "$APP/Contents/MacOS/IDEe-bin" \
    -d "$APP/Contents/Frameworks" -p @executable_path/../Frameworks

# Dati
SH="$APP/Contents/Resources/share"; mkdir -p "$SH/glib-2.0" "$SH/icons"
cp -r "$BREW/share/glib-2.0/schemas" "$SH/glib-2.0/"
cp -r "$BREW/share/gtksourceview-5" "$SH/"
for t in Adwaita hicolor; do [ -d "$BREW/share/icons/$t" ] && cp -r "$BREW/share/icons/$t" "$SH/icons/"; done
glib-compile-schemas "$SH/glib-2.0/schemas"
mkdir -p "$APP/Contents/Resources/lib"
[ -d "$BREW/lib/gdk-pixbuf-2.0" ] && cp -r "$BREW/lib/gdk-pixbuf-2.0" "$APP/Contents/Resources/lib/" || true

# Launcher
cat > "$APP/Contents/MacOS/IDEe" <<'L'
#!/bin/bash
HERE="$(cd "$(dirname "$0")/.." && pwd)"
export XDG_DATA_DIRS="$HERE/Resources/share"
export GSETTINGS_SCHEMA_DIR="$HERE/Resources/share/glib-2.0/schemas"
if [ -f "$HERE/Resources/lib/gdk-pixbuf-2.0/2.10.0/loaders.cache" ]; then
  export GDK_PIXBUF_MODULE_FILE="$HERE/Resources/lib/gdk-pixbuf-2.0/2.10.0/loaders.cache"
fi
exec "$HERE/MacOS/IDEe-bin" "$@"
L
chmod +x "$APP/Contents/MacOS/IDEe"

# Firma ad-hoc (necessaria su Apple Silicon)
codesign --force --deep --sign - "$APP"

cd "$ROOT/dist" && rm -f IDEe-macos.dmg && hdiutil create -volname IDEe -srcfolder IDEe.app -ov -format UDZO IDEe-macos.dmg
echo "Pronto: $ROOT/dist/IDEe-macos.dmg"
