# Compilare IDEe su Linux, Windows e macOS

**Verifica di questa versione:** i test indipendenti del motore virtualizzato e del parser sono stati compilati ed eseguiti in Linux. `ProcessRunner.cpp` ha superato il controllo di sintassi C++ e il motore di processo è stato provato separatamente con Python `input()`, C++ `std::cin` e Stop durante un ciclo che produce output continuo. Qui non sono installati gli SDK di GTK 4 e GtkSourceView 5, né il pacchetto di sviluppo libuv con la relativa configurazione pkg-config: non è quindi stata eseguita la compilazione completa dell'applicazione. Le parti grafiche (`OutputPanel`, `ProjectTree`) e l'integrazione complessiva devono essere compilate e provate su Windows/UCRT64.

## Il modo più semplice: GitHub Actions
1. Metti la cartella su un repository GitHub e fai push.
2. Vai in *Actions → build*: i job producono `IDEe-linux.tar.gz`, `IDEe-windows.zip`, `IDEe-macos.dmg`.
3. Con un tag `v1.0` i file vengono pubblicati anche in *Releases*.

## Test del motore senza GTK

Per compilare soltanto i test indipendenti:

```bash
cmake -S . -B build-core-tests -G Ninja -DIDEE_BUILD_CORE_TESTS_ONLY=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-core-tests --parallel
ctest --test-dir build-core-tests --output-on-failure
```

Sono inclusi il test del documento virtualizzato e un test sintetico del parser con 2.000 funzioni.

## Linux (Debian/Ubuntu)
```
sudo apt install build-essential cmake ninja-build pkg-config libgtk-4-dev libgtksourceview-5-dev libuv1-dev
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/bin/IDEe
sudo cmake --install build      # facoltativo: menu applicazioni + icona
```

## Windows (MSYS2)
1. Installa MSYS2 e apri la shell **UCRT64**.
2. `pacman -S --needed zip mingw-w64-ucrt-x86_64-{toolchain,cmake,ninja,pkgconf,gtk4,gtksourceview5,libuv}`
3. `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build`
4. `packaging/windows/package.sh` → `dist/IDEe-windows.zip`. Dopo aver estratto la cartella in una posizione stabile, esegui `Register-IDEe.bat` per aggiungere IDEe a **Apri con** e al menu contestuale di Esplora file. Non cambia automaticamente le app predefinite; puoi scegliere IDEe in Impostazioni > App > App predefinite > IDEe. Per rimuovere le voci usa `Unregister-IDEe.bat`.

## macOS (Homebrew)
1. `brew install cmake ninja pkg-config gtk4 gtksourceview5 libuv dylibbundler`
2. `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build`
3. `packaging/macos/package.sh` → `dist/IDEe.app` e `dist/IDEe-macos.dmg`.
4. L'app è firmata ad-hoc, non notarizzata: al primo avvio *tasto destro → Apri*
   (oppure `xattr -dr com.apple.quarantine IDEe.app`).

## Note per Windows/UCRT64
- Il rilevamento della RAM fisica usa `GlobalMemoryStatusEx()` su Windows, quindi non dipende da `g_get_physmem()` (non disponibile in tutte le versioni di GLib).
- GtkSourceView 5.16 o superiore è richiesto per `gtk_source_gutter_lines_get_line_extent()`.

## Differenze tra sistemi
- Comprimi/espandi tutti i blocchi: Ctrl+Alt+- / Ctrl+Alt++ (anche dal menu Visualizza).
- Scorciatoie: `Ctrl` su Linux/Windows, `Cmd` su macOS (accelerator `<Primary>`).
- Per compilare/eseguire i tuoi programmi dentro IDEe servono sul PC: `g++`/`gcc`
  (su Windows MSYS2, su Mac Xcode Command Line Tools), JDK per Java, Python
  (`python3`, su Windows `python`), tutti nel `PATH`.
- La configurazione sta in `~/.config/idee` (Linux, macOS) e `%APPDATA%\idee` (Windows).
  Il vecchio `myide` viene migrato automaticamente al primo avvio.


Aggiornamento: il capitolo `docs/31-ripristino-editor-funzioni-schede.md` descrive la colorazione sintattica, le funzioni pagina-locali della vista virtuale e il dimensionamento naturale delle schede.


## Esecuzione interattiva

La console supporta input a righe per `std::cin` e Python `input()`, oltre a EOF e Stop. Non è ancora un terminale TTY completo e non applica limiti di CPU/RAM al programma eseguito. Per i dettagli e i limiti vedere `docs/33-esecuzione-interattiva-e-reattivita.md`.
