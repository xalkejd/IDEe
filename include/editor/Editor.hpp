#pragma once

#include <gtk/gtk.h>
#include <gtksourceview/gtksource.h>

#include "editor/Structure.hpp"
#include "editor/PackedLineFlags.hpp"
#include "editor/VirtualTextDocument.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Un documento: GtkSourceView + minimap, con suggerimento grigio (ghost text),
// modalità Vim opzionale e marcatori di errore nella barra laterale.
class Editor
{
public:
    Editor();
    ~Editor();

    Editor(const Editor&) = delete;
    Editor& operator=(const Editor&) = delete;

    GtkWidget* widget() const { return root_; }
    void focus();
    // La minimappa viene creata solo per la scheda attiva e distrutta quando non serve.
    void setMinimapActive(bool active);
    void setMemoryConstrained(bool constrained);
    // La vista virtuale conserva l'indice ma rilascia la pagina quando la scheda non e' attiva.
    void setVirtualActive(bool active);

    bool loadFile(const std::string& path);
    // Apertura non bloccante: lettura su GIO e inserimento nel buffer a piccoli blocchi.
    void loadFileAsync(const std::string& path, std::function<void(bool)> done);
    // Scrive il testo in blocchi, includendo anche il testo nascosto dal folding.
    bool writeSnapshot(const std::string& path, GError** error) const;
    // Ripristina uno snapshot temporaneo mantenendo il percorso originale e lo stato modificato.
    bool loadSnapshot(const std::string& snapshotPath, const std::string& originalPath, bool modified);
    bool saveFile();                         // salva sul percorso corrente
    bool saveFileAs(const std::string& path);

    std::string text() const;
    void setText(const std::string& text);

    bool isModified() const;
    bool isVirtualized() const { return static_cast<bool>(virtualDocument_); }
    void markClean();
    const std::string& path() const { return path_; }
    std::string languageName() const;
    std::string selectedText() const;   // vuoto se nulla è selezionato

    // Cursore (1-based)
    void goTo(int line, int column = 1);

    // Suggerimento in grigio: Tab per accettare, Esc per nascondere
    void setGhostEnabled(bool on);
    bool ghostEnabled() const { return ghostEnabled_; }

    // Modalità Vim (GtkSourceVimIMContext)
    void setVimEnabled(bool on);
    bool vimEnabled() const { return vimIm_ != nullptr; }

    // Errori di compilazione nella barra dei numeri di riga
    void clearErrorMarks();
    void addErrorMark(int line);

    // Notifiche verso l'Application
    void onModifiedChanged(std::function<void()> cb) { modifiedCb_ = std::move(cb); }
    void onCursorMoved(std::function<void(int line, int col)> cb) { cursorCb_ = std::move(cb); }
    void onVimStatus(std::function<void(const std::string&)> cb) { vimStatusCb_ = std::move(cb); }
    // Comandi ":" non gestiti da GtkSourceView (es. q, wq). true = gestito.
    void onVimCommand(std::function<bool(const std::string&)> cb) { vimCmdCb_ = std::move(cb); }
    void onVimWrite(std::function<void()> cb) { vimWriteCb_ = std::move(cb); }
    void onVimEdit(std::function<void(const std::string&)> cb) { vimEditCb_ = std::move(cb); }

    // Annulla / ripeti (Ctrl+Z / Ctrl+Y)
    void undo();
    void redo();
    bool canUndo() const;
    bool canRedo() const;
    void onUndoChanged(std::function<void()> cb) { undoCb_ = std::move(cb); }

    // Cerca / sostituisci
    void searchSet(const std::string& text, bool caseSensitive, bool regex, bool wholeWord);
    bool searchNext(bool backward, bool includeCurrent = false);
    bool replaceCurrent(const std::string& replacement);
    int  replaceAll(const std::string& replacement);
    void searchStatus(int& position, int& total) const;   // -1 = ancora in calcolo
    bool searchHasError() const;                          // espressione regolare non valida
    void onSearchChanged(std::function<void()> cb) { searchCb_ = std::move(cb); }

    // Righe modificate (per la cronologia). Segue le righe anche quando se ne inseriscono o cancellano.
    int         lineCount() const;
    std::string modifiedSummary(bool sinceLastSave) const;   // "righe 5\u201312 (8 righe)"; vuoto se nessuna
    bool        hasUnsavedLines() const;
    void        resetModifiedLines();   // dopo apertura del file
    void        resetUnsaved();         // dopo un salvataggio

    // Struttura (funzioni/classi) e blocchi comprimibili (frecce > nella barra dei numeri)
    const std::vector<Structure::Symbol>& symbols() const { return structure_.symbols; }
    void onStructureChanged(std::function<void()> cb) { structureCb_ = std::move(cb); }
    void foldAll(bool fold);
    void refreshStructure();           // ricalcola subito (di solito parte da solo dopo 700 ms)
    void toggleFoldAtLine(int line);   // 0-based
    void foldClicked(double x, double y);

    // Da chiamare prima di distruggere l'editor, per non ricevere più notifiche
    void clearCallbacks()
    {
        modifiedCb_ = nullptr; cursorCb_ = nullptr; vimStatusCb_ = nullptr;
        vimCmdCb_ = nullptr; vimWriteCb_ = nullptr; vimEditCb_ = nullptr;
        undoCb_ = nullptr; searchCb_ = nullptr; structureCb_ = nullptr;
    }

    // Uso interno dai callback GTK
    void undoChanged() { if (undoCb_) undoCb_(); }
    void searchUpdated() { if (searchCb_) searchCb_(); }
    void textInserting(const GtkTextIter* loc) { insertCol_ = gtk_text_iter_get_line_offset(loc); }
    void textInserted(const GtkTextIter* loc, const char* text, int len);
    void textDeleting(const GtkTextIter* start, const GtkTextIter* end);
    void modifiedChanged() { if (modifiedCb_) modifiedCb_(); }
    void cursorChanged();
    void updateGhost();
    bool onKey(guint keyval, GdkModifierType state);
    void vimStatusChanged();
    bool vimCommand(const char* cmd);
    void vimWrite();
    void vimEdit(const char* path);

private:
    void setLanguageFromPath(const std::string& path);
    bool loadFullFile(const std::string& path);
    bool enterVirtualMode(const std::string& path, GError** error);
    bool installVirtualDocument(std::unique_ptr<VirtualTextDocument> document,
                                VirtualTextDocument::Page&& firstPage, const std::string& path);
    bool loadVirtualPage(std::uint64_t firstLine, bool keepScrollPosition = false);
    bool loadVirtualWindow(std::uint64_t byteOffset, bool keepScrollPosition = false);
    bool reloadVirtualAt(std::uint64_t byteOffset, bool keepScrollPosition = false);
    bool installVirtualPage(VirtualTextDocument::Page&& page, bool keepScrollPosition);
    void adjustVirtualMapForInsert(const GtkTextIter& where, std::string_view text);
    void adjustVirtualMapForDelete(const GtkTextIter& where, std::size_t deletedBytes,
                                   std::size_t deletedNewlines);
    void leaveVirtualMode();
    void updateVirtualInfo();
    void ensureSearchContext();
    void hideGhost();
    bool acceptGhost();
    void scheduleStructure();
    void applyStructureResult(Structure::Result&& result);
    void updateFoldMarks();
    bool isFolded(const Structure::Fold& f) const;
    void setFolded(const Structure::Fold& f, bool fold);
    void revealCursor();
    bool virtualOffsetForIter(const GtkTextIter& iter, std::uint64_t& byteOffset) const;
    void rebuildVirtualPageMap();
    void showVirtualError(const std::string& message);
    bool virtualSearchAndSelect(bool backward, bool includeCurrent);

    std::string findSuggestion(const std::string& prefix) const;

    GtkWidget*       root_   = nullptr;   // toolbar + editor body
    GtkWidget*       body_   = nullptr;   // scroll + global scrollbar + minimap
    GtkWidget*       scroll_ = nullptr;
    GtkWidget*       view_   = nullptr;
    GtkWidget*       minimap_ = nullptr;
    GtkWidget*       virtualToolbar_ = nullptr;
    GtkWidget*       virtualInfo_ = nullptr;
    GtkWidget*       virtualGotoEntry_ = nullptr;
    GtkWidget*       virtualScrollBar_ = nullptr;
    GtkWidget*       virtualEditButton_ = nullptr;
    GtkWidget*       virtualPreviousButton_ = nullptr;
    GtkWidget*       virtualNextButton_ = nullptr;
    GtkAdjustment*   virtualAdjustment_ = nullptr;
    GtkWidget*       ghost_  = nullptr;   // overlay con il testo grigio
    GtkSourceBuffer* buffer_ = nullptr;
    GtkEventController* keyCtrl_ = nullptr;
    GtkEventController* vimKey_  = nullptr;
    GtkIMContext*    vimIm_  = nullptr;

    std::string path_;
    std::string ghostText_;
    bool        ghostEnabled_ = true;
    bool        ghostVisible_ = false;
    bool        suppressGhost_ = false;
    bool        loading_ = false;           // evita analisi ripetute durante il caricamento a blocchi
    guint       syntaxIdle_ = 0;
    guint       asyncLoadIdle_ = 0;
    std::uint64_t asyncLoadGeneration_ = 0;
    bool        asyncLoading_ = false;
    std::shared_ptr<int> lifetimeToken_ = std::make_shared<int>(0);
    bool        largeDocument_ = false;     // riduce le funzioni costose per file molto grandi
    bool        lowMemoryMode_ = false;     // modalità adattiva quando il sistema è sotto pressione
    bool        trackLineDiffs_ = true;     // disattiva il tracciamento compresso per file enormi
    bool        virtualUpdating_ = false;
    bool        virtualPageLoaded_ = false;
    bool        virtualPageTruncated_ = false;
    bool        virtualEditSyncing_ = false;
    std::uint64_t virtualPageFirstLine_ = 0;
    std::uint64_t virtualPageLineCount_ = 0;
    std::uint64_t virtualPageByteStart_ = 0;
    std::uint64_t virtualPageByteLength_ = 0;
    bool virtualPageStartsMidLine_ = false;
    bool virtualPageContinuesLine_ = false;
    std::uint64_t virtualPendingLine_ = 0;
    guint       virtualScrollTimer_ = 0;
    std::vector<std::uint32_t> virtualPageLineByteStarts_;
    std::unique_ptr<VirtualTextDocument> virtualDocument_;
    std::string virtualSearchText_;
    bool virtualSearchCaseSensitive_ = false;
    bool virtualSearchWholeWord_ = false;
    bool virtualSearchRegex_ = false;
    bool virtualSearchError_ = false;

    // Quattro righe per byte: ogni riga usa 2 bit per i due stati di modifica.
    PackedLineFlags dirtyFlags_;
    bool              trackDirty_ = true;
    int               insertCol_  = 0;   // colonna dell'inserimento in corso

    Structure::Result structure_;
    std::uint64_t     structureGeneration_ = 0;
    GtkTextTag*       foldTag_       = nullptr;
    guint             structTimer_   = 0;
    bool              structDirty_   = true;
    bool              inFoldUpdate_  = false;
    std::function<void()> structureCb_;

    GtkSourceSearchSettings* searchSettings_ = nullptr;
    GtkSourceSearchContext*  searchCtx_      = nullptr;

    std::function<void()>                         undoCb_;
    std::function<void()>                         searchCb_;
    std::function<void()>                         modifiedCb_;
    std::function<void(int, int)>                 cursorCb_;
    std::function<void(const std::string&)>       vimStatusCb_;
    std::function<bool(const std::string&)>       vimCmdCb_;
    std::function<void()>                         vimWriteCb_;
    std::function<void(const std::string&)>       vimEditCb_;
};
