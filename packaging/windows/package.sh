#!/usr/bin/env bash
# Da eseguire in una shell MSYS2 UCRT64, dopo la compilazione:
#   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build
#   packaging/windows/package.sh
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="$ROOT/dist/IDEe-windows"
PREFIX="${MSYSTEM_PREFIX:-/ucrt64}"
rm -rf "$OUT"; mkdir -p "$OUT/bin" "$OUT/share" "$OUT/lib"

cp "$ROOT/build/bin/IDEe.exe" "$OUT/bin/"
cp "$ROOT/resources/windows/idee.ico" "$OUT/idee.ico"

# DLL richieste (solo quelle sotto il prefisso MSYS2, non quelle di sistema)
ldd "$OUT/bin/IDEe.exe" | awk '/=>/ {print $3}' | grep -i "$PREFIX" | sort -u | while read -r dll; do
    cp -n "$dll" "$OUT/bin/"
done
# Anche le dipendenze delle DLL copiate (un secondo giro basta per i loader di gdk-pixbuf)
mkdir -p "$OUT/lib/gdk-pixbuf-2.0"
cp -r "$PREFIX/lib/gdk-pixbuf-2.0/"* "$OUT/lib/gdk-pixbuf-2.0/"
for f in $(find "$OUT/lib/gdk-pixbuf-2.0" -name '*.dll'); do
    ldd "$f" | awk '/=>/ {print $3}' | grep -i "$PREFIX" | sort -u | while read -r dll; do cp -n "$dll" "$OUT/bin/"; done
done

# Dati: schemi GSettings, GtkSourceView, icone, tema
mkdir -p "$OUT/share/glib-2.0"
cp -r "$PREFIX/share/glib-2.0/schemas" "$OUT/share/glib-2.0/"
cp -r "$PREFIX/share/gtksourceview-5"  "$OUT/share/"
mkdir -p "$OUT/share/icons"
for t in Adwaita hicolor; do [ -d "$PREFIX/share/icons/$t" ] && cp -r "$PREFIX/share/icons/$t" "$OUT/share/icons/"; done

# Launcher manuale: conserva le variabili d'ambiente per compatibilità e passa
# tutti gli argomenti (anche percorsi tra virgolette con spazi).
cat > "$OUT/IDEe.bat" <<'BAT'
@echo off
set "HERE=%~dp0"
set "XDG_DATA_DIRS=%HERE%share"
set "GSETTINGS_SCHEMA_DIR=%HERE%share\glib-2.0\schemas"
set "GDK_PIXBUF_MODULE_FILE=%HERE%lib\gdk-pixbuf-2.0\2.10.0\loaders.cache"
start "" "%HERE%bin\IDEe.exe" %*
BAT

# Windows Explorer integration. Registration is per-user and does not silently
# take over any existing default file associations.
cp "$ROOT/packaging/windows/Register-IDEe.ps1" "$OUT/"
cp "$ROOT/packaging/windows/Unregister-IDEe.ps1" "$OUT/"
cp "$ROOT/packaging/windows/Register-IDEe.bat" "$OUT/"
cp "$ROOT/packaging/windows/Unregister-IDEe.bat" "$OUT/"
cp "$ROOT/packaging/windows/README-OpenWith.txt" "$OUT/"

# Compila di nuovo gli schemi e la cache dei loader con i percorsi relativi
glib-compile-schemas "$OUT/share/glib-2.0/schemas"
if command -v gdk-pixbuf-query-loaders >/dev/null; then
    (cd "$OUT" && gdk-pixbuf-query-loaders lib/gdk-pixbuf-2.0/2.10.0/loaders/*.dll > lib/gdk-pixbuf-2.0/2.10.0/loaders.cache) || true
fi

cd "$ROOT/dist" && rm -f IDEe-windows.zip && (command -v zip >/dev/null && zip -qr IDEe-windows.zip IDEe-windows || 7z a -tzip IDEe-windows.zip IDEe-windows >/dev/null)
echo "Pronto: $ROOT/dist/IDEe-windows.zip"
