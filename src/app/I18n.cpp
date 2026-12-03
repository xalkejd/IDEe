#include "app/I18n.hpp"

#include <glib.h>

#include <algorithm>
#include <iterator>
#include <string_view>
#include <utility>

namespace I18n {
namespace {
std::string gLanguage = "it";

const auto& englishTable()
{
    static constexpr std::pair<std::string_view, std::string_view> table[] = {
        {"\nLe schede resteranno residenti in memoria.\n", "\nTabs will remain resident in memory.\n"},
        {"\n[Terminato con codice ", "\n[Process exited with code "},
        {" · non salvate", " · unsaved"},
        {", Col ", ", Col "},
        {"Annulla", "Undo"},
        {"Annulla (Ctrl+Z)", "Undo (Ctrl+Z)"},
        {"Aperto", "Opened"},
        {"Apri cartella", "Open Folder"},
        {"Apri cartella…", "Open Folder…"},
        {"Apri file", "Open File"},
        {"Apri file…", "Open File…"},
        {"Automatico (lingua di sistema)", "Automatic (system language)"},
        {"Avvio", "Started"},
        {"Cancella cronologia", "Clear History"},
        {"Carica l'intero file nella memoria per abilitarne la modifica", "Load the entire file into memory to enable editing"},
        {"Carica tutto per modificare", "Load full file to edit"},
        {"Cartella temporanea non disponibile", "Temporary folder is unavailable"},
        {"Cerca", "Search"},
        {"Cerca nella cronologia: file, azione, giorno (es. salvato main.cpp 10/11)", "Search history: file, action, day (e.g. saved main.cpp 10/11)"},
        {"Cerca sul web (Ctrl+K)", "Search the web (Ctrl+K)"},
        {"Cerca sul web con:", "Search the web with:"},
        {"Cerca sul web…", "Search the Web…"},
        {"Chiudi (Esc)", "Close (Esc)"},
        {"Chiudi scheda", "Close Tab"},
        {"Chiuso", "Closed"},
        {"Compila", "Build"},
        {"Compila (Ctrl+F9)", "Build (Ctrl+F9)"},
        {"Compilato", "Built"},
        {"Comprimi tutti i blocchi", "Fold All"},
        {"Cronologia", "History"},
        {"Cronologia…", "History…"},
        {"Editor", "Editor"},
        {"Editor virtualizzato · modificabile", "Virtualized editor · editable"},
        {"English", "English"},
        {"Errore", "Error"},
        {"Esci", "Quit"},
        {"Esegui", "Run"},
        {"Esegui (F5)", "Run (F5)"},
        {"Eseguito", "Ran"},
        {"Espandi tutti i blocchi", "Unfold All"},
        {"Espressione non valida", "Invalid expression"},
        {"Espressione regolare", "Regular expression"},
        {"File", "File"},
        {"IDEe avviato", "IDEe started"},
        {"Ibernata", "Hibernated"},
        {"Ibernazione annullata: ", "Hibernation cancelled: "},
        {"Ieri", "Yesterday"},
        {"Il file non contiene testo UTF-8 valido", "The file does not contain valid UTF-8 text"},
        {"Il file termina con una sequenza UTF-8 incompleta", "The file ends with an incomplete UTF-8 sequence"},
        {"Il risultato attraversa il limite della pagina virtuale", "The match crosses the virtual page boundary"},
        {"Il testo completo e' conservato in uno snapshot temporaneo.", "The complete text is kept in a temporary snapshot."},
        {"Impossibile aprire il browser: ", "Unable to open the browser: "},
        {"Impossibile aprire il file (serve UTF-8): ", "Unable to open file (UTF-8 required): "},
        {"Impossibile avanzare nella lettura del GtkTextBuffer", "Unable to advance while reading the GtkTextBuffer"},
        {"Impossibile avviare '", "Unable to start '"},
        {"Impossibile avviare il server locale.\n", "Unable to start the local server.\n"},
        {"Impossibile caricare il file completo; la vista virtuale resta disponibile.", "Could not load the full file; the virtual view is still available."},
        {"Impossibile creare il percorso dello snapshot", "Unable to create the snapshot path"},
        {"Impossibile creare la cartella cache privata di IDEe", "Unable to create IDEe's private cache directory"},
        {"Impossibile creare la sessione privata di ibernazione", "Unable to create the private hibernation session"},
        {"Apri un altro progetto: aggiunge una scheda con un nuovo albero", "Open another project: adds a tab with a new project tree"},
        {"Nascondi il pannello: i progetti restano aperti e riappaiono dal menu Visualizza", "Hide the panel: projects stay open and can be shown again from the View menu"},
        {"Impossibile determinare la posizione del cursore virtuale", "Unable to determine the virtual cursor position"},
        {"Impossibile determinare la posizione della selezione virtuale", "Unable to determine the virtual selection position"},
        {"Impossibile leggere un blocco del documento", "Unable to read a document block"},
        {"Impossibile ricostruire la scheda: etichetta GTK non disponibile.\n", "Unable to rebuild tab: GTK tab label is unavailable.\n"},
        {"Impossibile ripristinare la scheda ibernata: ", "Unable to restore hibernated tab: "},
        {"Ingrandisci testo", "Increase Text Size"},
        {"Testo inviato allo standard input del programma", "Text sent to the program's standard input"},
        {"Scrivi i dati per il programma e premi Invio…", "Type input for the program and press Enter…"},
        {"Programma in esecuzione: scrivi qui e premi Invio…", "Program running: type here and press Enter…"},
        {"Input disponibile durante l'esecuzione", "Input is available while the program is running"},
        {"Inserimento troppo grande per la finestra virtuale: dividi il testo in più operazioni", "Insertion is too large for the virtual window: split it into smaller operations"},
        {"Italiano", "Italian"},
        {"L'indirizzo personalizzato deve contenere %s nel punto dove va il testo cercato.", "The custom URL must contain %s where the search text should go."},
        {"La pagina contiene una riga abbreviata: modifica disabilitata per evitare perdita di testo", "This page contains a shortened line: editing is disabled to prevent text loss"},
        {"Language preference saved. Restart IDEe to apply it.", "Language preference saved. Restart IDEe to apply it."},
        {"Lingua", "Language"},
        {"Ln ", "Ln "},
        {"Ln 1, Col 1", "Ln 1, Col 1"},
        {"Maiusc", "Shift"},
        {"Maiuscole/minuscole", "Match case"},
        {"MemoryManager non disponibile", "MemoryManager unavailable"},
        {"MemoryManager non disponibile: ", "MemoryManager unavailable: "},
        {"Modalità Vim", "Vim Mode"},
        {"Modifica", "Edit"},
        {"Nessun risultato", "No results"},
        {"Nessuna cartella aperta\n\nFile › Apri cartella\n(Ctrl+Maiusc+O)", "No folder open\n\nFile › Open Folder\n(Ctrl+Shift+O)"},
        {"Nessuna funzione o classe", "No functions or classes"},
        {"Nessuna scheda chiusa da riaprire", "No closed tab to reopen"},
        {"Nuova scheda", "New tab"},
        {"Nuovo", "New"},
        {"Nuovo file", "New file"},
        {"Oggi", "Today"},
        {"Pagina abbreviata: sola lettura", "Shortened page: read-only"},
        {"Pagina precedente", "Previous page"},
        {"Pagina successiva", "Next page"},
        {"Pannello console", "Console Panel"},
        {"Pannello progetto", "Project Panel"},
        {"Pannello struttura", "Structure Panel"},
        {"Parola intera", "Whole word"},
        {"Personalizzato", "Custom"},
        {"Personalizzato…", "Custom…"},
        {"Preferenza lingua salvata. Riavvia IDEe per applicarla.", "Language preference saved. Restart IDEe to apply it."},
        {"Progetto", "Project"},
        {"Project", "Project"},
        {"Regex non supportate nei file virtuali", "Regular expressions are not supported in virtual files"},
        {"Riapri scheda chiusa", "Reopen Closed Tab"},
        {"Ricerca nell'intero documento", "Searching the entire document"},
        {"Ricerca web", "Web search"},
        {"Riduci testo", "Decrease Text Size"},
        {"Ripeti", "Redo"},
        {"Ripeti (Ctrl+Y)", "Redo (Ctrl+Y)"},
        {"Ripristino rinviato: non e' stato possibile liberare la scheda attiva.\n", "Restore postponed: the active tab could not be released.\n"},
        {"Risultato precedente (Maiusc+Invio)", "Previous result (Shift+Enter)"},
        {"Risultato successivo (Invio)", "Next result (Enter)"},
        {"Run", "Run"},
        {"Run: ", "Run: "},
        {"Salva", "Save"},
        {"Salva con nome", "Save As"},
        {"Salva con nome…", "Save As…"},
        {"Salvare le modifiche a \"%s\"?", "Save changes to \"%s\"?"},
        {"Salvataggio della scheda ibernata non riuscito: ", "Unable to save hibernated tab: "},
        {"Salvataggio della scheda ibernata non riuscito: snapshot mancante per ", "Unable to save hibernated tab: snapshot missing for "},
        {"Salvataggio non riuscito", "Save failed"},
        {"Salvataggio non riuscito: ", "Save failed: "},
        {"Salvato", "Saved"},
        {"Scarta", "Discard"},
        {"Scheda", "Tab"},
        {"Scheda ibernata · contenuto conservato temporaneamente", "Tab hibernated · content kept temporarily"},
        {"Scheda ibernata: testo conservato in uno snapshot temporaneo", "Hibernated tab: text is kept in a temporary snapshot"},
        {"Scheda sospesa (ripristino non riuscito)", "Suspended tab (restore failed)"},
        {"Scrittura dello snapshot non riuscita", "Snapshot write failed"},
        {"Scrittura incompleta del documento", "Incomplete document write"},
        {"Scrivi cosa cercare o un indirizzo web", "Enter a search or web address"},
        {"Se non le salvi, andranno perse.", "If you don't save them, they will be lost."},
        {"Senza titolo", "Untitled"},
        {"Server locale attivo: ", "Local server running: "},
        {"Server locale fermato.\n", "Local server stopped.\n"},
        {"Sostituisci", "Replace"},
        {"Sostituisci con", "Replace with"},
        {"Sostituisci questo risultato (Invio)", "Replace this match (Enter)"},
        {"Sostituisci tutti i risultati", "Replace all matches"},
        {"Sostituisci tutto", "Replace All"},
        {"Stop", "Stop"},
        {"Stop (Maiusc+F5)", "Stop (Shift+F5)"},
        {"Struttura", "Structure"},
        {"Suggerimenti in grigio", "Ghost Text Suggestions"},
        {"Supportati: .c .cpp .py .java .html", "Supported: .c .cpp .py .java .html"},
        {"Terminato con codice", "Exited with code"},
        {"Testo semplice", "Plain Text"},
        {"Tipo di file non supportato: ", "Unsupported file type: "},
        {"Trova", "Find"},
        {"Trova e sostituisci…", "Find and Replace…"},
        {"Vai", "Go"},
        {"Vai a riga", "Go to line"},
        {"Vista virtuale di sola lettura", "Virtual read-only view"},
        {"Visualizza", "View"},
        {"contenuto ibernato salvato su disco", "hibernated content saved to disk"},
        {"errore sconosciuto", "unknown error"},
        {"gruppi", "groups"},
        {"https://esempio.it/cerca?q=%s", "https://example.com/search?q=%s"},
        {"ibernata", "hibernated"},
        {"ibernata · modifiche non salvate", "hibernated · unsaved changes"},
        {"indirizzo", "address"},
        {"modifiche non salvate", "unsaved changes"},
        {"nel punto dove va il testo cercato.", "where the search text belongs."},
        {"nuovo file", "new file"},
        {"pagina abbreviata: sola lettura", "shortened page: read-only"},
        {"porzione di riga", "line segment"},
        {"riga", "line"},
        {"righe", "lines"},
        {"risultati", "results"},
        {"risultati nella pagina corrente", "results on the current page"},
        {"risultato", "result"},
        {"scheda", "tab"},
        {"solo lettura", "read-only"},
        {"sostituzione", "replacement"},
        {"sostituzioni", "replacements"},
        {"totale", "total"},
        {"una riga molto lunga è abbreviata nella vista", "a very long line is shortened in the view"},
        {"voce", "entry"},
        {"voci", "entries"},
    };
    return table;
}
} // namespace

void configure(const std::string& preference)
{
    if (preference == "it" || preference == "en") {
        gLanguage = preference;
        return;
    }

    gLanguage = "it";
    const gchar* const* names = g_get_language_names();
    if (names) {
        for (int i = 0; names[i]; ++i) {
            if (g_str_has_prefix(names[i], "en")) {
                gLanguage = "en";
                break;
            }
            if (g_str_has_prefix(names[i], "it")) {
                gLanguage = "it";
                break;
            }
        }
    }
}

const std::string& language() { return gLanguage; }
bool isEnglish() { return gLanguage == "en"; }

std::string tr(const std::string& italianText)
{
    if (!isEnglish()) return italianText;
    const auto& table = englishTable();
    const std::string_view key(italianText);
    const auto it = std::lower_bound(std::begin(table), std::end(table), key,
        [](const auto& entry, std::string_view value) { return entry.first < value; });
    return it == std::end(table) || it->first != key ? italianText : std::string(it->second);
}

} // namespace I18n
