#include "app/Application.hpp"
#include "app/I18n.hpp"

#include "AppUtil.hpp"
#include "ui/HistoryDialog.hpp"
#include "ui/Theme.hpp"

#include <gtksourceview/gtksource.h>

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <utility>

using app_util::connectClicked;

namespace {

constexpr const char* kTemplate =
    "#include <iostream>\n"
    "\n"
    "int main()\n"
    "{\n"
    "    std::cout << \"Hello, IDEe!\" << std::endl;\n"
    "    return 0;\n"
    "}\n";

#ifdef _WIN32
void configureBundledRuntime(int argc, char** argv)
{
    namespace fs = std::filesystem;
    if (argc <= 0 || !argv || !argv[0]) return;
    std::error_code error;
    // argv[0] arriva da GLib/MSYS2 in UTF-8: usa char8_t per evitare
    // std::filesystem::u8path, deprecata in C++20.
    const auto* executableUtf8 = reinterpret_cast<const char8_t*>(argv[0]);
    fs::path executable = fs::absolute(fs::path(executableUtf8), error);
    if (error) return;
    const fs::path binDir = executable.parent_path();
    const fs::path rootDir = binDir.parent_path();
    const fs::path shareDir = rootDir / "share";
    if (!fs::exists(shareDir)) return; // esecuzione da una build locale, non dal pacchetto

    const fs::path schemas = shareDir / "glib-2.0" / "schemas";
    const fs::path pixbufCache = rootDir / "lib" / "gdk-pixbuf-2.0" / "2.10.0" / "loaders.cache";
    const std::string data = shareDir.string();
    g_setenv("XDG_DATA_DIRS", data.c_str(), TRUE);
    if (fs::exists(schemas)) {
        const std::string value = schemas.string();
        g_setenv("GSETTINGS_SCHEMA_DIR", value.c_str(), TRUE);
    }
    if (fs::exists(pixbufCache)) {
        const std::string value = pixbufCache.string();
        g_setenv("GDK_PIXBUF_MODULE_FILE", value.c_str(), TRUE);
    }
}
#endif

std::string baseName(const std::string& path)
{
    gchar* b = g_path_get_basename(path.c_str());
    std::string s = b;
    g_free(b);
    return s;
}

} // namespace

Application::Application() = default;

Application::~Application()
{
    runner_.stop();
    runner_.wait();
    guint pendingSource = 0;
    {
        std::lock_guard<std::mutex> lock(outputQueueMutex_);
        pendingSource = outputFlushSource_;
        outputFlushSource_ = 0;
        outputFlushScheduled_ = false;
        outputQueue_.clear();
        outputQueueBytes_ = 0;
    }
    if (pendingSource) g_source_remove(pendingSource);
    if (tabSelectIdle_) { g_source_remove(tabSelectIdle_); tabSelectIdle_ = 0; }
    if (tabSwitchIdle_) { g_source_remove(tabSwitchIdle_); tabSwitchIdle_ = 0; }
    if (tabRestoreIdle_) { g_source_remove(tabRestoreIdle_); tabRestoreIdle_ = 0; }
    if (runTimer_) { g_source_remove(runTimer_); runTimer_ = 0; }
    server_.stop();
}

int Application::run(int argc, char** argv)
{
#ifdef _WIN32
    configureBundledRuntime(argc, argv);
#endif
    loadSettings();
    gtk_source_init();

    app_ = gtk_application_new("com.idee.application", G_APPLICATION_HANDLES_OPEN);
    g_set_prgname("IDEe");
    gtk_window_set_default_icon_name("idee");
    g_signal_connect(app_, "activate",
        G_CALLBACK(+[](GtkApplication*, gpointer d) { static_cast<Application*>(d)->buildWindow(); }),
        this);

    // Windows Explorer (Apri con/doppio clic), il launcher e la riga di comando passano i file
    // tramite G_APPLICATION_HANDLES_OPEN. GApplication inoltra i file anche all'istanza
    // gia avviata; il callback crea una scheda per ciascun percorso.
    g_signal_connect(app_, "open",
        G_CALLBACK(+[](GApplication* a, GFile** files, int n, const char*, gpointer d) {
            auto* self = static_cast<Application*>(d);
            if (!self->window_) g_application_activate(a);
            for (int i = 0; i < n; ++i) {
                char* path = g_file_get_path(files[i]);
                if (path) { self->openFile(path); g_free(path); }
            }
        }),
        this);

    const int status = g_application_run(G_APPLICATION(app_), argc, argv);

    runner_.stop();
    runner_.wait();
    guint pendingOutputSource = 0;
    {
        std::lock_guard<std::mutex> lock(outputQueueMutex_);
        pendingOutputSource = outputFlushSource_;
        outputFlushSource_ = 0;
        outputFlushScheduled_ = false;
        outputQueue_.clear();
        outputQueueBytes_ = 0;
    }
    if (pendingOutputSource) g_source_remove(pendingOutputSource);
    if (tabSelectIdle_) { g_source_remove(tabSelectIdle_); tabSelectIdle_ = 0; }
    if (tabSwitchIdle_) { g_source_remove(tabSwitchIdle_); tabSwitchIdle_ = 0; }
    if (tabRestoreIdle_) { g_source_remove(tabRestoreIdle_); tabRestoreIdle_ = 0; }
    if (runTimer_) { g_source_remove(runTimer_); runTimer_ = 0; }
    if (memoryTimer_) { g_source_remove(memoryTimer_); memoryTimer_ = 0; }
    tabs_.clear();
    findBar_.reset();
    search_.reset();
    projectTrees_.clear();
    project_ = nullptr;
    output_.reset();
    g_object_unref(app_);
    app_ = nullptr;
    return status;
}

// ---------------------------------------------------------------------------
// Azioni e scorciatoie
// ---------------------------------------------------------------------------
void Application::addAction(const char* name, std::function<void()> fn)
{
    GSimpleAction* act = g_simple_action_new(name, nullptr);
    g_signal_connect_data(
        act, "activate",
        G_CALLBACK(+[](GSimpleAction*, GVariant*, gpointer d) {
            (*static_cast<std::function<void()>*>(d))();
        }),
        new std::function<void()>(std::move(fn)), app_util::destroyFn, static_cast<GConnectFlags>(0));
    g_action_map_add_action(G_ACTION_MAP(window_), G_ACTION(act));
    g_object_unref(act);
}

void Application::addToggle(const char* name, bool initial, std::function<void(bool)> fn)
{
    GSimpleAction* act = g_simple_action_new_stateful(name, nullptr, g_variant_new_boolean(initial));
    g_signal_connect_data(
        act, "change-state",
        G_CALLBACK(+[](GSimpleAction* a, GVariant* value, gpointer d) {
            g_simple_action_set_state(a, value);
            (*static_cast<std::function<void(bool)>*>(d))(g_variant_get_boolean(value));
        }),
        new std::function<void(bool)>(std::move(fn)),
        +[](gpointer d, GClosure*) { delete static_cast<std::function<void(bool)>*>(d); },
        static_cast<GConnectFlags>(0));
    g_action_map_add_action(G_ACTION_MAP(window_), G_ACTION(act));
    g_object_unref(act);
}

void Application::accel(const char* action, std::initializer_list<const char*> keys)
{
    std::vector<const char*> v(keys);
    v.push_back(nullptr);
    gtk_application_set_accels_for_action(app_, action, v.data());
}

// ---------------------------------------------------------------------------
// Finestra
// ---------------------------------------------------------------------------
GtkWidget* Application::buildMenu()
{
    GMenu* bar = g_menu_new();
    auto submenu = [&](const std::string& title,
                       std::initializer_list<std::pair<std::string, std::string>> items) {
        GMenu* m = g_menu_new();
        for (const auto& [label, action] : items)
            g_menu_append(m, label.c_str(), action.c_str());
        g_menu_append_submenu(bar, title.c_str(), G_MENU_MODEL(m));
        g_object_unref(m);
    };

    submenu("File", {{I18n::tr("Nuovo"), "win.new"},
                     {I18n::tr("Apri file…"), "win.open"},
                     {I18n::tr("Apri cartella…"), "win.open-folder"},
                     {I18n::tr("Salva"), "win.save"},
                     {I18n::tr("Salva con nome…"), "win.save-as"},
                     {I18n::tr("Chiudi scheda"), "win.close-tab"},
                     {I18n::tr("Riapri scheda chiusa"), "win.reopen-tab"},
                     {I18n::tr("Esci"), "win.quit"}});
    submenu(I18n::tr("Modifica"), {{I18n::tr("Annulla"), "win.undo"},
                         {I18n::tr("Ripeti"), "win.redo"},
                         {I18n::tr("Trova e sostituisci…"), "win.find"},
                         {I18n::tr("Cronologia…"), "win.history"}});
    submenu(I18n::tr("Esegui"), {{I18n::tr("Compila"), "win.build"},
                       {I18n::tr("Esegui"), "win.run"},
                       {I18n::tr("Stop"), "win.stop"}});
    submenu(I18n::tr("Visualizza"), {{I18n::tr("Pannello progetto"), "win.show-project"},
                           {I18n::tr("Pannello struttura"), "win.show-outline"},
                           {I18n::tr("Comprimi tutti i blocchi"), "win.fold-all"},
                           {I18n::tr("Espandi tutti i blocchi"), "win.unfold-all"},
                           {I18n::tr("Pannello console"), "win.show-console"},
                           {I18n::tr("Ingrandisci testo"), "win.zoom-in"},
                           {I18n::tr("Riduci testo"), "win.zoom-out"}});
    submenu(I18n::tr("Editor"), {{I18n::tr("Cerca sul web…"), "win.search"},
                       {I18n::tr("Suggerimenti in grigio"), "win.ghost"},
                       {I18n::tr("Modalità Vim"), "win.vim"}});

    const std::string itName = I18n::tr("Italiano");
    const std::string enName = I18n::tr("English");
    const std::string systemName = I18n::tr("Automatico (lingua di sistema)");
    const std::string itLabel = (language_ == "it" ? "✓ " : "") + itName;
    const std::string enLabel = (language_ == "en" ? "✓ " : "") + enName;
    const std::string systemLabel = (language_ == "system" ? "✓ " : "") + systemName;
    submenu(I18n::tr("Lingua"), {{itLabel, "win.language-it"},
                                 {enLabel, "win.language-en"},
                                 {systemLabel, "win.language-system"}});

    GtkWidget* menubar = gtk_popover_menu_bar_new_from_model(G_MENU_MODEL(bar));
    g_object_unref(bar);
    return menubar;
}

GtkWidget* Application::buildStatusBar()
{
    GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 18);
    gtk_widget_add_css_class(bar, "statusbar");

    statusMsg_ = gtk_label_new("");
    gtk_widget_add_css_class(statusMsg_, "vim-cmd");
    gtk_label_set_xalign(GTK_LABEL(statusMsg_), 0.0f);
    gtk_widget_set_hexpand(statusMsg_, TRUE);

    statusVim_ = gtk_label_new("VIM");
    gtk_widget_add_css_class(statusVim_, "vim-tag");
    gtk_widget_set_visible(statusVim_, vim_);

    statusPos_  = gtk_label_new(I18n::tr("Ln 1, Col 1").c_str());
    statusLang_ = gtk_label_new("");
    statusPerf_ = gtk_label_new("");
    gtk_widget_add_css_class(statusPerf_, "dim-label");
    gtk_widget_set_tooltip_text(statusPerf_, I18n::tr("Tempo dell'ultima apertura o esecuzione").c_str());

    gtk_box_append(GTK_BOX(bar), statusMsg_);
    gtk_box_append(GTK_BOX(bar), statusVim_);
    gtk_box_append(GTK_BOX(bar), statusPos_);
    gtk_box_append(GTK_BOX(bar), gtk_label_new("UTF-8"));
    gtk_box_append(GTK_BOX(bar), statusLang_);
    gtk_box_append(GTK_BOX(bar), statusPerf_);
    return bar;
}

void Application::buildWindow()
{
    Theme::apply();
    Theme::setFontSize(fontSize_);

    window_ = gtk_application_window_new(app_);
    gtk_window_set_default_size(GTK_WINDOW(window_), 1280, 800);

    projectNotebook_ = gtk_notebook_new();
    gtk_widget_add_css_class(projectNotebook_, "project-notebook");
    gtk_notebook_set_scrollable(GTK_NOTEBOOK(projectNotebook_), TRUE);
    gtk_notebook_set_show_border(GTK_NOTEBOOK(projectNotebook_), FALSE);
    g_signal_connect(projectNotebook_, "switch-page",
        G_CALLBACK(+[](GtkNotebook*, GtkWidget*, guint page, gpointer data) {
            auto* self = static_cast<Application*>(data);
            if (!self->projectSelectionTransition_)
                self->updateProjectSelection(static_cast<int>(page));
        }), this);

    projectPanel_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(projectPanel_, "project-panel");
    GtkWidget* projectToolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_margin_start(projectToolbar, 6);
    gtk_widget_set_margin_end(projectToolbar, 6);
    gtk_widget_set_margin_top(projectToolbar, 4);
    gtk_widget_set_margin_bottom(projectToolbar, 4);
    GtkWidget* projectCaption = gtk_label_new(I18n::tr("Progetti").c_str());
    gtk_widget_set_hexpand(projectCaption, TRUE);
    gtk_widget_set_halign(projectCaption, GTK_ALIGN_START);
    GtkWidget* addProjectButton = gtk_button_new_with_label("+");
    GtkWidget* closeProjectButton = gtk_button_new_with_label("×");
    GtkWidget* hideProjectButton = gtk_button_new_with_label("◀");
    gtk_widget_set_tooltip_text(addProjectButton, I18n::tr("Apri un altro progetto: aggiunge una scheda con un nuovo albero").c_str());
    gtk_widget_set_tooltip_text(closeProjectButton, I18n::tr("Chiudi il progetto selezionato").c_str());
    gtk_widget_set_tooltip_text(hideProjectButton, I18n::tr("Nascondi il pannello: i progetti restano aperti e riappaiono dal menu Visualizza").c_str());
    gtk_box_append(GTK_BOX(projectToolbar), projectCaption);
    gtk_box_append(GTK_BOX(projectToolbar), addProjectButton);
    gtk_box_append(GTK_BOX(projectToolbar), closeProjectButton);
    gtk_box_append(GTK_BOX(projectToolbar), hideProjectButton);
    gtk_box_append(GTK_BOX(projectPanel_), projectToolbar);
    gtk_box_append(GTK_BOX(projectPanel_), projectNotebook_);
    gtk_widget_set_vexpand(projectNotebook_, TRUE);
    g_signal_connect(addProjectButton, "clicked",
        G_CALLBACK(+[](GtkButton*, gpointer data) { static_cast<Application*>(data)->openFolderDialog(); }), this);
    g_signal_connect(closeProjectButton, "clicked",
        G_CALLBACK(+[](GtkButton*, gpointer data) { static_cast<Application*>(data)->closeCurrentProject(); }), this);
    g_signal_connect(hideProjectButton, "clicked",
        G_CALLBACK(+[](GtkButton*, gpointer data) {
            auto* self = static_cast<Application*>(data);
            if (self->projectPanel_) gtk_widget_set_visible(self->projectPanel_, FALSE);
            if (self->window_) {
                GAction* action = g_action_map_lookup_action(G_ACTION_MAP(self->window_), "show-project");
                if (action && G_IS_SIMPLE_ACTION(action))
                    g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(FALSE));
            }
        }), this);
    createProjectTree({});

    output_  = std::make_unique<OutputPanel>();
    outline_ = std::make_unique<OutlinePanel>();
    outline_->onJump([this](int line) {
        if (Editor* ed = currentEditor()) { ed->goTo(line); ed->focus(); }
    });
    output_->onInput([this](const std::string& text) { runner_.writeInput(text); });
    output_->onCloseInput([this] { runner_.closeInput(); });
    output_->onLocationClicked([this](const OutputPanel::Location& l) { openAt(l.path, l.line, l.col); });

    // Barra del titolo: menu a sinistra, esegui/stop a destra
    GtkWidget* header = gtk_header_bar_new();
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), buildMenu());

    // Frecce indietro / avanti = annulla (Ctrl+Z) / ripeti (Ctrl+Y)
    undoBtn_ = gtk_button_new_with_label("\u2190");
    redoBtn_ = gtk_button_new_with_label("\u2192");
    gtk_widget_set_tooltip_text(undoBtn_, I18n::tr("Annulla (Ctrl+Z)").c_str());
    gtk_widget_set_tooltip_text(redoBtn_, I18n::tr("Ripeti (Ctrl+Y)").c_str());
    gtk_actionable_set_action_name(GTK_ACTIONABLE(undoBtn_), "win.undo");
    gtk_actionable_set_action_name(GTK_ACTIONABLE(redoBtn_), "win.redo");
    gtk_widget_add_css_class(undoBtn_, "arrow-btn");
    gtk_widget_add_css_class(redoBtn_, "arrow-btn");
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), undoBtn_);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), redoBtn_);
    titleLabel_ = gtk_label_new("IDEe");
    gtk_header_bar_set_title_widget(GTK_HEADER_BAR(header), titleLabel_);

    auto button = [&](const char* label, const char* action, const char* css, const char* tip) {
        GtkWidget* b = gtk_button_new_with_label(label);
        gtk_actionable_set_action_name(GTK_ACTIONABLE(b), action);
        gtk_widget_add_css_class(b, css);
        gtk_widget_set_tooltip_text(b, tip);
        gtk_header_bar_pack_end(GTK_HEADER_BAR(header), b);
    };
    search_ = std::make_unique<WebSearch>();
    search_->onSearch([](const std::string& query, const std::string& engine) {
        ActivityLog::instance().add(ActivityKind::WebSearch,
                                    query + " (" + I18n::tr(engine) + ")");
    });
    search_->setEngine(searchEngine_);
    search_->setCustomTemplate(searchCustom_);
    search_->onSettingsChanged([this] {
        searchEngine_ = search_->engine();
        searchCustom_ = search_->customTemplate();
        saveSettings();
    });

    button("■", "win.stop", "stop-btn", I18n::tr("Stop (Maiusc+F5)").c_str());
    button("▶", "win.run", "run-btn", I18n::tr("Esegui (F5)").c_str());
    button(I18n::tr("Compila").c_str(), "win.build", "build-btn", I18n::tr("Compila (Ctrl+F9)").c_str());
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), search_->button());
    gtk_window_set_titlebar(GTK_WINDOW(window_), header);

    // Schede
    notebook_ = gtk_notebook_new();
    gtk_widget_add_css_class(notebook_, "editor-notebook");
    gtk_notebook_set_scrollable(GTK_NOTEBOOK(notebook_), TRUE);
    // GtkNotebook non riduce da solo le schede quando è scrollabile. Controlliamo
    // la larghezza assegnata dal layout e ricalcoliamo le schede solo quando cambia.
    gtk_widget_add_tick_callback(notebook_,
        +[](GtkWidget* widget, GdkFrameClock*, gpointer data) -> gboolean {
            auto* self = static_cast<Application*>(data);
            const int width = gtk_widget_get_width(widget);
            if (width > 0 && width != self->lastTabAllocationWidth_) {
                self->lastTabAllocationWidth_ = width;
                self->updateTabWidths();
            }
            return G_SOURCE_CONTINUE;
        }, this, nullptr);
    gtk_notebook_set_show_border(GTK_NOTEBOOK(notebook_), FALSE);
    g_signal_connect(notebook_, "switch-page",
        G_CALLBACK(+[](GtkNotebook*, GtkWidget*, guint page, gpointer d) {
            auto* self = static_cast<Application*>(d);
            if (self->memoryTransition_) return;
            if (page >= self->tabs_.size()) return;
            auto& selectedTab = self->tabs_[static_cast<size_t>(page)];
            if (!self->restoringSession_) self->saveSettings();
            if (selectedTab.hibernated()) {
                self->deferRestoreTab(selectedTab.id);
                return;
            }
            Editor* active = selectedTab.editor();
            if (!active) return;
            const std::uint64_t selectedId = selectedTab.id;
            self->updateStatus(static_cast<int>(page));
            self->updateTabWidths(); // la X resta visibile almeno sulla scheda attiva
            // Coalesciamo i cambi rapidi: una sola callback idle elabora sempre
            // l'ultima scheda selezionata. Non modifichiamo la gerarchia GTK dentro
            // switch-page e non lasciamo in coda callback obsolete per ogni tasto.
            self->pendingTabSwitchId_ = selectedId;
            if (!self->tabSwitchIdle_) {
                self->tabSwitchIdle_ = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE,
                    +[](gpointer data) -> gboolean {
                        auto* app = static_cast<Application*>(data);
                        app->tabSwitchIdle_ = 0;
                        const std::uint64_t id = app->pendingTabSwitchId_;
                        app->pendingTabSwitchId_ = 0;
                        if (!app->notebook_) return G_SOURCE_REMOVE;
                        const auto it = std::find_if(app->tabs_.begin(), app->tabs_.end(),
                            [id](const Tab& tab) { return tab.id == id; });
                        if (it == app->tabs_.end()) return G_SOURCE_REMOVE;
                        const int current = gtk_notebook_get_current_page(GTK_NOTEBOOK(app->notebook_));
                        if (current != static_cast<int>(std::distance(app->tabs_.begin(), it)))
                            return G_SOURCE_REMOVE;
                        Editor* activeEditor = it->editor();
                        if (!activeEditor) return G_SOURCE_REMOVE;
                        for (auto& tab : app->tabs_) {
                            if (Editor* editor = tab.editor()) {
                                if (editor->isVirtualized()) editor->setVirtualActive(editor == activeEditor);
                                else editor->setMinimapActive(editor == activeEditor);
                            }
                        }
                        if (app->findBar_) app->findBar_->reapply();
                        app->updateUndoButtons();
                        app->refreshOutline();
                        app->maintainMemory();
                        return G_SOURCE_REMOVE;
                    }, self, nullptr);
            }
        }), this);

    // Progetto | (schede / console)
    GtkWidget* vpaned = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    findBar_ = std::make_unique<FindBar>(FindBar::Hooks{
        [this] { return currentEditor(); },
        [this] {
            for (auto& t : tabs_) if (Editor* ed = t.editor()) ed->searchSet("", false, false, false);   // spegne l'evidenziazione
            if (Editor* e = currentEditor()) e->focus();
        }});
    gtk_widget_set_vexpand(notebook_, TRUE);
    GtkWidget* editorArea = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(editorArea), findBar_->widget());
    gtk_box_append(GTK_BOX(editorArea), notebook_);
    gtk_paned_set_start_child(GTK_PANED(vpaned), editorArea);
    gtk_paned_set_end_child(GTK_PANED(vpaned), output_->widget());
    gtk_paned_set_resize_start_child(GTK_PANED(vpaned), TRUE);
    gtk_paned_set_resize_end_child(GTK_PANED(vpaned), FALSE);
    gtk_paned_set_shrink_start_child(GTK_PANED(vpaned), FALSE);
    gtk_paned_set_shrink_end_child(GTK_PANED(vpaned), FALSE);
    gtk_paned_set_position(GTK_PANED(vpaned), 560);

    GtkWidget* hpaned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    // Colonna sinistra: progetto sopra, struttura (funzioni/classi) sotto
    leftPane_ = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    gtk_paned_set_start_child(GTK_PANED(leftPane_), projectPanel_);
    gtk_paned_set_end_child(GTK_PANED(leftPane_), outline_->widget());
    gtk_paned_set_resize_start_child(GTK_PANED(leftPane_), TRUE);
    gtk_paned_set_resize_end_child(GTK_PANED(leftPane_), TRUE);
    gtk_paned_set_shrink_start_child(GTK_PANED(leftPane_), FALSE);
    gtk_paned_set_shrink_end_child(GTK_PANED(leftPane_), FALSE);
    gtk_paned_set_position(GTK_PANED(leftPane_), 330);
    gtk_paned_set_start_child(GTK_PANED(hpaned), leftPane_);
    gtk_paned_set_end_child(GTK_PANED(hpaned), vpaned);
    gtk_paned_set_resize_start_child(GTK_PANED(hpaned), FALSE);
    gtk_paned_set_shrink_start_child(GTK_PANED(hpaned), FALSE);
    gtk_paned_set_position(GTK_PANED(hpaned), 250);
    gtk_widget_set_vexpand(hpaned, TRUE);

    GtkWidget* vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(vbox), hpaned);
    gtk_box_append(GTK_BOX(vbox), buildStatusBar());
    gtk_window_set_child(GTK_WINDOW(window_), vbox);

    // Azioni
    addAction("new",         [this] { newTab(); ActivityLog::instance().add(ActivityKind::NewTab, "Senza titolo"); });
    addAction("reopen-tab",  [this] { reopenClosedTab(); });
    addAction("undo",        [this] { if (auto* e = currentEditor()) { e->undo(); e->focus(); } });
    addAction("redo",        [this] { if (auto* e = currentEditor()) { e->redo(); e->focus(); } });
    addAction("find",        [this] { findBar_->show(currentEditor() ? currentEditor()->selectedText() : std::string()); });
    addAction("history",     [this] {
        HistoryDialog::show(GTK_WINDOW(window_), [this](const std::string& p) { openFile(p); });
    });
    addAction("open",        [this] { openFileDialog(); });
    addAction("open-folder", [this] { openFolderDialog(); });
    addAction("close-project", [this] { closeCurrentProject(); });
    addAction("save",        [this] { if (auto* e = currentEditor()) saveEditor(e); });
    addAction("save-as",     [this] { if (auto* e = currentEditor()) saveAs(e); });
    addAction("close-tab",   [this] { if (auto* e = currentEditor()) closeTab(e); });
    addAction("quit",        [this] { gtk_window_close(GTK_WINDOW(window_)); });
    addAction("build",       [this] { execute(false); });
    addAction("run",         [this] { execute(true); });
    addAction("stop",        [this] { stopAll(); });
    addAction("search",      [this] { search_->open(currentEditor() ? currentEditor()->selectedText() : std::string()); });
    addAction("zoom-in",     [this] { zoom(+1); });
    addAction("zoom-out",    [this] { zoom(-1); });
    addAction("language-it", [this] { changeLanguage("it"); });
    addAction("language-en", [this] { changeLanguage("en"); });
    addAction("language-system", [this] { changeLanguage("system"); });

    // Ctrl+1..Ctrl+9 seleziona schede tramite azioni GTK; il cambio viene
    // rinviato al main loop per non sostituire pagine mentre GTK gestisce un tasto.
    for (int number = 1; number <= 9; ++number) {
        const std::string action = "tab-" + std::to_string(number);
        addAction(action.c_str(), [this, number] { deferSelectTab(number - 1); });
        const std::string detailed = "win." + action;
        const std::string key = "<Primary>" + std::to_string(number);
        accel(detailed.c_str(), {key.c_str()});
    }
    addAction("tab-last", [this] { deferSelectTab(static_cast<int>(tabs_.size()) - 1); });
    accel("win.tab-last", {"<Primary>0"});

    addToggle("show-project", true, [this](bool on) { if (projectPanel_) gtk_widget_set_visible(projectPanel_, on); });
    addToggle("show-outline", true, [this](bool on) { gtk_widget_set_visible(outline_->widget(), on); });
    addAction("fold-all",   [this] { if (Editor* e = currentEditor()) e->foldAll(true); });
    addAction("unfold-all", [this] { if (Editor* e = currentEditor()) e->foldAll(false); });
    addToggle("show-console", true, [this](bool on) { gtk_widget_set_visible(output_->widget(), on); });
    addToggle("ghost", ghost_, [this](bool on) {
        ghost_ = on;
        for (auto& t : tabs_) if (Editor* ed = t.editor()) ed->setGhostEnabled(on);
        saveSettings();
    });
    addToggle("vim", vim_, [this](bool on) {
        vim_ = on;
        for (auto& t : tabs_) if (Editor* ed = t.editor()) ed->setVimEnabled(on);
        gtk_widget_set_visible(statusVim_, on);
        if (!on) gtk_label_set_text(GTK_LABEL(statusMsg_), "");
        saveSettings();
    });

    accel("win.new",         {"<Primary>n", "<Primary>t"});
    accel("win.reopen-tab",  {"<Primary><Shift>Tab", "<Primary><Shift>ISO_Left_Tab", "<Primary><Shift>t"});
    accel("win.find",        {"<Primary>f"});
    accel("win.history",     {"<Primary>h"});
    accel("win.open",        {"<Primary>o"});
    accel("win.open-folder", {"<Primary><Shift>o"});
    accel("win.save",        {"<Primary>s"});
    accel("win.save-as",     {"<Primary><Shift>s"});
    accel("win.close-tab",   {"<Primary>w"});
    accel("win.build",       {"<Primary>F9"});
    accel("win.run",         {"F5", "<Shift>F10"});
    accel("win.stop",        {"<Shift>F5", "<Primary>F2"});
    accel("win.search",      {"<Primary>k"});
    accel("win.zoom-in",     {"<Primary>plus", "<Primary>equal"});
    accel("win.fold-all",    {"<Primary><Alt>minus", "<Primary><Shift>underscore", "<Primary><Alt>KP_Subtract"});
    accel("win.unfold-all",  {"<Primary><Alt>plus", "<Primary><Alt>equal", "<Primary><Alt>KP_Add"});
    accel("win.zoom-out",    {"<Primary>minus"});

    g_signal_connect(window_, "close-request",
        G_CALLBACK(+[](GtkWindow*, gpointer d) -> gboolean {
            return static_cast<Application*>(d)->handleCloseRequest() ? FALSE : TRUE;
        }), this);

    if (!lastProject_.empty() && g_file_test(lastProject_.c_str(), G_FILE_TEST_IS_DIR))
        setProject(lastProject_);

    if (!sessionRestoreTabs_.empty()) restoreNextSessionTab();
    else newTab();
    if (!memoryManager_.available())
        output_->append(I18n::tr("MemoryManager non disponibile: ") + memoryManager_.error() +
                        I18n::tr("\nLe schede resteranno residenti in memoria.\n"), true);
    ActivityLog::instance().add(ActivityKind::Startup, "IDEe avviato");
    gtk_window_present(GTK_WINDOW(window_));
    memoryTimer_ = g_timeout_add_seconds(3, +[](gpointer data) -> gboolean {
        static_cast<Application*>(data)->maintainMemory();
        return G_SOURCE_CONTINUE;
    }, this);
}

// ---------------------------------------------------------------------------
// Schede
// ---------------------------------------------------------------------------
Editor* Application::editorAt(int index)
{
    if (index < 0 || index >= static_cast<int>(tabs_.size())) return nullptr;
    Tab& tab = tabs_[static_cast<size_t>(index)];
    if (tab.hibernated()) {
        if (notebook_ && gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook_)) == index)
            deferRestoreTab(tab.id);
        return nullptr;
    }
    tab.lastUsedMicros = g_get_monotonic_time();
    return tab.editor();
}

Editor* Application::currentEditor()
{
    return notebook_ ? editorAt(gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook_))) : nullptr;
}

Editor* Application::restoreTab(int index)
{
    if (index < 0 || index >= static_cast<int>(tabs_.size()) || !notebook_) return nullptr;
    Tab& tab = tabs_[static_cast<size_t>(index)];
    if (!tab.hibernated()) return tab.editor();

    const std::string snapshotPath = memoryManager_.snapshotPath(tab.id);
    if (snapshotPath.empty() || !g_file_test(snapshotPath.c_str(), G_FILE_TEST_EXISTS)) return nullptr;

    // Non ibernare altri editor da dentro switch-page. Farlo qui causava una
    // sequenza annidata remove/insert/switch-page che poteva terminare in crash
    // quando si selezionava una scheda con Ctrl+numero.
    auto restored = makeEditor();
    const bool constrained = memoryManager_.underMemoryPressure();
    restored->setMemoryConstrained(constrained);
    if (!restored->loadSnapshot(snapshotPath, tab.path(), tab.modified)) {
        if (output_) output_->append(I18n::tr("Impossibile ripristinare la scheda ibernata: ") + tab.path() + "\n", true);
        return nullptr;
    }

    Editor* raw = restored.get();
    raw->goTo(tab.line, tab.col);
    raw->onStructureChanged([this, raw] {
        if (currentEditor() == raw) refreshOutline();
    });

    GtkWidget* oldPage = gtk_notebook_get_nth_page(GTK_NOTEBOOK(notebook_), index);
    GtkWidget* tabLabel = oldPage ? gtk_notebook_get_tab_label(GTK_NOTEBOOK(notebook_), oldPage) : nullptr;
    if (!oldPage || !tabLabel) {
        if (output_) output_->append(I18n::tr("Impossibile ricostruire la scheda: etichetta GTK non disponibile.\n"), true);
        return nullptr;
    }

    g_object_ref(tabLabel);
    const int currentPage = gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook_));
    memoryTransition_ = true;
    gtk_notebook_remove_page(GTK_NOTEBOOK(notebook_), index);
    const int newPage = gtk_notebook_insert_page(GTK_NOTEBOOK(notebook_), raw->widget(), tabLabel, index);
    if (newPage >= 0) {
        gtk_notebook_set_tab_reorderable(GTK_NOTEBOOK(notebook_), raw->widget(), FALSE);
        tab.setEditor(std::move(restored));
        tab.placeholder = nullptr;
        tab.lastUsedMicros = g_get_monotonic_time();
        memoryManager_.removeSnapshot(tab.id);
    } else {
        GtkWidget* fallback = gtk_label_new(I18n::tr("Scheda sospesa (ripristino non riuscito)").c_str());
        gtk_notebook_insert_page(GTK_NOTEBOOK(notebook_), fallback, tabLabel, index);
        tab.placeholder = fallback;
    }
    if (currentPage >= 0)
        gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook_), currentPage);
    g_object_unref(tabLabel);
    memoryTransition_ = false;

    if (!tab.editor()) return nullptr;
    tab.editor()->setMinimapActive(!constrained &&
        gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook_)) == index);
    updateTabLabel(index);
    if (gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook_)) == index) {
        updateStatus(index);
        refreshOutline();
        updateUndoButtons();
    }
    return tab.editor();
}

bool Application::hibernateTab(int index)
{
    if (index < 0 || index >= static_cast<int>(tabs_.size()) || !notebook_) return false;
    if (index == gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook_))) return false;
    Tab& tab = tabs_[static_cast<size_t>(index)];
    if (!tab.editor()) return true;
    // La vista virtuale conserva solo una pagina e un indice sparso su disco:
    // ibernarla produrrebbe una copia inutile dell'intero file.
    if (tab.editor()->isVirtualized()) return true;

    const std::string originalPath = tab.editor()->path();
    if (!memoryManager_.writeSnapshot(
            tab.id, [&tab](const std::string& path, GError** error) {
                return tab.editor() && tab.editor()->writeSnapshot(path, error);
            })) {
        if (output_) output_->append(I18n::tr("Ibernazione annullata: ") + memoryManager_.error() + "\n", true);
        return false;
    }

    tab.modified = tab.editor()->isModified();
    GtkWidget* oldPage = tab.editor()->widget();
    GtkWidget* tabLabel = gtk_notebook_get_tab_label(GTK_NOTEBOOK(notebook_), oldPage);
    if (!tabLabel) {
        memoryManager_.removeSnapshot(tab.id);
        return false;
    }
    g_object_ref(tabLabel);

    GtkWidget* placeholder = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget* message = gtk_label_new(I18n::tr("Scheda ibernata · contenuto conservato temporaneamente").c_str());
    gtk_widget_add_css_class(message, "dim-label");
    gtk_widget_set_hexpand(message, TRUE);
    gtk_widget_set_vexpand(message, TRUE);
    gtk_widget_set_valign(message, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(placeholder), message);

    const int currentPage = gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook_));
    memoryTransition_ = true;
    gtk_notebook_remove_page(GTK_NOTEBOOK(notebook_), index);
    const int newPage = gtk_notebook_insert_page(GTK_NOTEBOOK(notebook_), placeholder, tabLabel, index);
    if (newPage < 0) {
        gtk_notebook_insert_page(GTK_NOTEBOOK(notebook_), oldPage, tabLabel, index);
        memoryTransition_ = false;
        g_object_unref(tabLabel);
        memoryManager_.removeSnapshot(tab.id);
        return false;
    }

    tab.placeholder = placeholder;
    gtk_widget_set_tooltip_text(placeholder, I18n::tr("Il testo completo e' conservato in uno snapshot temporaneo.").c_str());
    if (currentPage >= 0)
        gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook_), currentPage);
    g_object_unref(tabLabel);

    tab.editor()->clearCallbacks();
    auto released = std::move(tab.editorPtr());
    tab.setHibernated(originalPath);
    released.reset();
    memoryTransition_ = false;
    updateTabLabel(index);
    return true;
}

void Application::maintainMemory()
{
    if (memoryTransition_ || !notebook_) return;
    const int active = gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook_));
    const bool constrained = memoryManager_.underMemoryPressure();

    // Per ora non iberniamo automaticamente schede GTK: la sostituzione di pagine
    // durante un cambio rapido (Ctrl+1...Ctrl+9) puo' introdurre transizioni fragili.
    // I file molto grandi sono gia' gestiti dal documento virtualizzato; sotto
    // pressione disattiviamo invece minimappa e funzioni accessorie di ogni scheda.
    for (size_t i = 0; i < tabs_.size(); ++i) {
        if (!tabs_[i].editor()) continue;
        Editor* editor = tabs_[i].editor();
        editor->setMemoryConstrained(constrained);
        if (editor->isVirtualized())
            editor->setVirtualActive(static_cast<int>(i) == active);
        else
            editor->setMinimapActive(static_cast<int>(i) == active);
    }
}

void Application::closeTabById(std::uint64_t id)
{
    for (size_t i = 0; i < tabs_.size(); ++i) {
        if (tabs_[i].id != id) continue;
        if (tabs_[i].editor()) {
            closeTab(tabs_[i].editor());
        } else if (tabs_[i].modified) {
            const int index = static_cast<int>(i);
            pendingCloseTabId_ = id;
            gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook_), index);
            deferRestoreTab(id);
        } else {
            removeTab(static_cast<int>(i));
        }
        return;
    }
}

int Application::indexOf(const Editor* ed) const
{
    if (!ed) return -1;
    for (size_t i = 0; i < tabs_.size(); ++i)
        if (tabs_[i].editor() == ed) return static_cast<int>(i);
    return -1;
}

int Application::indexOfPath(const std::string& path) const
{
    for (size_t i = 0; i < tabs_.size(); ++i)
        if (!path.empty() && tabs_[i].path() == path) return static_cast<int>(i);
    return -1;
}

std::unique_ptr<Editor> Application::makeEditor()
{
    auto ed = std::make_unique<Editor>();
    Editor* raw = ed.get();

    ed->onModifiedChanged([this, raw] { refreshTab(raw); });
    ed->onCursorMoved([this, raw](int line, int col) {
        const int i = indexOf(raw);
        if (i < 0) return;
        tabs_[static_cast<size_t>(i)].line = line;
        tabs_[static_cast<size_t>(i)].col  = col;
        tabs_[static_cast<size_t>(i)].lastUsedMicros = g_get_monotonic_time();
        if (i == gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook_))) updateStatus(i);
    });
    ed->onVimStatus([this, raw](const std::string& s) {
        if (raw == currentEditor()) gtk_label_set_text(GTK_LABEL(statusMsg_), s.c_str());
    });
    ed->onVimCommand([this, raw](const std::string& c) { return vimCommand(raw, c); });
    ed->onVimWrite([this, raw] { saveEditor(raw); });
    ed->onVimEdit([this](const std::string& p) { openFile(p); });

    ed->onUndoChanged([this, raw] { if (raw == currentEditor()) updateUndoButtons(); });
    ed->onSearchChanged([this, raw] { if (findBar_ && raw == currentEditor()) findBar_->updateStatus(); });

    ed->setGhostEnabled(ghost_);
    ed->setVimEnabled(vim_);
    return ed;
}

Editor* Application::addTab(std::unique_ptr<Editor> ed)
{
    Editor* raw = ed.get();
    const std::uint64_t id = nextTabId_++;

    GtkWidget* tabBox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* label  = gtk_label_new("");
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_label_set_width_chars(GTK_LABEL(label), 1);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 30);
    gtk_widget_set_size_request(label, 24, -1);
    gtk_widget_set_hexpand(label, TRUE);
    gtk_widget_set_halign(label, GTK_ALIGN_FILL);
    GtkWidget* close  = gtk_button_new_with_label("✕");
    gtk_widget_set_size_request(close, 18, 20);
    gtk_widget_add_css_class(close, "flat");
    gtk_widget_add_css_class(close, "tab-close");
    gtk_box_append(GTK_BOX(tabBox), label);
    gtk_box_append(GTK_BOX(tabBox), close);
    connectClicked(close, [this, id] { closeTabById(id); });

    Tab tab;
    tab.id = id;
    tab.modified = raw->isModified();
    tab.setEditor(std::move(ed));
    tab.label = label;
    tab.closeButton = close;
    tab.lastUsedMicros = g_get_monotonic_time();
    tabs_.push_back(std::move(tab));

    const int page = gtk_notebook_append_page(GTK_NOTEBOOK(notebook_), raw->widget(), tabBox);
    updateTabWidths();
    gtk_notebook_set_tab_reorderable(GTK_NOTEBOOK(notebook_), raw->widget(), FALSE);

    raw->onStructureChanged([this, raw] { if (currentEditor() == raw) refreshOutline(); });
    refreshTab(raw);
    gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook_), page);
    // Applica subito il profilo RAM: evita di creare la minimappa se il budget
    // e' gia' superato al momento dell'apertura della scheda.
    const bool constrained = memoryManager_.underMemoryPressure();
    for (auto& tabEntry : tabs_) {
        if (!tabEntry.editor()) continue;
        tabEntry.editor()->setMemoryConstrained(constrained);
        if (tabEntry.editor()->isVirtualized())
            tabEntry.editor()->setVirtualActive(tabEntry.editor() == raw);
        else
            tabEntry.editor()->setMinimapActive(!constrained && tabEntry.editor() == raw);
    }
    updateStatus(page);
    refreshOutline();
    updateUndoButtons();
    // Aggiorna il profilo RAM e le funzioni accessorie senza rimuovere schede.
    maintainMemory();
    return raw;
}

void Application::newTab()
{
    auto ed = makeEditor();
    ed->setText(kTemplate);
    ed->markClean();
    addTab(std::move(ed))->focus();
}

void Application::openFile(const std::string& path,
                           std::function<void(Editor*, bool)> done)
{
    gchar* abs = g_canonicalize_filename(
        path.c_str(), (project_ && !project_->root().empty()) ? project_->root().c_str() : nullptr);
    const std::string p = abs;
    g_free(abs);

    if (const int existing = indexOfPath(p); existing >= 0) {
        selectTab(existing);
        if (done) done(editorAt(existing), true);
        return;
    }

    // Il caricamento I/O non viene piu' eseguito nel thread GTK. La lettura avviene
    // tramite GIO asincrono; il GtkTextBuffer riceve blocchi piccoli tra un frame e l'altro.
    Editor* current = currentEditor();
    const bool reuse = current && current->path().empty() && !current->isModified();
    Editor* target = reuse ? current : addTab(makeEditor());
    if (!target) {
        if (done) done(nullptr, false);
        return;
    }

    const std::string originalText = reuse ? current->text() : std::string();
    const gint64 started = g_get_monotonic_time();
    if (GtkWidget* tabBox = gtk_notebook_get_tab_label(GTK_NOTEBOOK(notebook_), target->widget())) {
        GtkWidget* tabName = gtk_widget_get_first_child(tabBox);
        if (tabName && GTK_IS_LABEL(tabName)) {
            const std::string loadingName = I18n::tr("Apertura… ") + baseName(p);
            gtk_label_set_text(GTK_LABEL(tabName), loadingName.c_str());
            gtk_widget_set_tooltip_text(tabName, p.c_str());
        }
    }

    target->loadFileAsync(p, [this, target, p, originalText, reuse, started,
                              done = std::move(done)](bool ok) mutable {
        const int index = indexOf(target);
        if (index < 0) {
            if (done) done(nullptr, false);
            return; // scheda chiusa durante il caricamento
        }
        if (!ok) {
            if (reuse) {
                target->setText(originalText);
                target->markClean();
                target->setMinimapActive(true);
                refreshTab(target);
            } else {
                closeTab(target, false);
            }
            if (output_) output_->append(I18n::tr("Impossibile aprire il file (serve UTF-8 o il file non e' accessibile): ") + p + "\n", true);
            if (done) done(nullptr, false);
            return;
        }

        refreshTab(target);
        ActivityLog::instance().add(ActivityKind::Opened, baseName(p), p);
        const double elapsedMs = static_cast<double>(g_get_monotonic_time() - started) / 1000.0;
        if (statusPerf_) {
            char message[128];
            const int lines = target->lineCount();
            const double seconds = std::max(0.000001, elapsedMs / 1000.0);
            const double linesPerSecond = static_cast<double>(lines) / seconds;
            g_snprintf(message, sizeof(message), "Apertura %.1f ms · %d righe · %.0f righe/s",
                       elapsedMs, lines, linesPerSecond);
            gtk_label_set_text(GTK_LABEL(statusPerf_), message);
        }
        if (target == currentEditor()) target->focus();

        if (!project_ || project_->root().empty()) {
            gchar* dir = g_path_get_dirname(p.c_str());
            setProject(dir);
            g_free(dir);
        }
        if (!restoringSession_) saveSettings();
        if (done) done(target, true);
    });
    target->focus();
}

void Application::restoreNextSessionTab()
{
    if (sessionRestoreIndex_ >= sessionRestoreTabs_.size()) {
        restoringSession_ = false;
        sessionRestoreTabs_.clear();
        sessionRestoreIndex_ = 0;

        if (tabs_.empty()) newTab();
        int active = indexOfPath(sessionRestoreActivePath_);
        if (active < 0) active = 0;
        if (!tabs_.empty()) {
            selectTab(active);
            if (Editor* ed = editorAt(active)) ed->focus();
        }
        sessionRestoreActivePath_.clear();
        saveSettings();
        return;
    }

    const SessionTab entry = sessionRestoreTabs_[sessionRestoreIndex_++];
    openFile(entry.path, [this, entry](Editor* ed, bool ok) {
        if (ok && ed) {
            ed->goTo(entry.line, entry.col);
            const int index = indexOf(ed);
            if (index >= 0) {
                tabs_[static_cast<size_t>(index)].line = entry.line;
                tabs_[static_cast<size_t>(index)].col = entry.col;
            }
        }
        restoreNextSessionTab();
    });
}

void Application::openAt(const std::string& path, int line, int col)
{
    gchar* abs = g_canonicalize_filename(path.c_str(), lastRunDir_.empty() ? nullptr : lastRunDir_.c_str());
    const std::string p = abs;
    g_free(abs);

    openFile(p);
    const int i = indexOfPath(p);
    if (i >= 0) {
        if (tabs_[static_cast<size_t>(i)].hibernated()) {
            pendingNavigationTabId_ = tabs_[static_cast<size_t>(i)].id;
            pendingNavigationLine_ = line;
            pendingNavigationColumn_ = col;
            selectTab(i);
        } else if (Editor* ed = editorAt(i)) {
            ed->goTo(line, col);
            ed->focus();
        }
    }
}

void Application::closeTab(Editor* ed, bool ask)
{
    const int i = indexOf(ed);
    if (i < 0) return;

    if (ask && ed->isModified()) {
        gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook_), i);
        confirmSave(ed, [this, ed] { closeTab(ed, false); });
        return;
    }
    removeTab(i);
}

void Application::removeTab(int index)
{
    if (index < 0 || index >= static_cast<int>(tabs_.size())) return;
    const size_t i = static_cast<size_t>(index);
    Tab& tab = tabs_[i];
    if (!tab.path().empty()) {           // si ricorda per "Riapri scheda chiusa"
        const std::string p = tab.path();
        closedTabs_.push_back({p, tab.line, tab.col});
        if (closedTabs_.size() > 25) closedTabs_.erase(closedTabs_.begin());
        std::string info;
        if (tab.editor()) {
            info = tab.editor()->modifiedSummary(false);
            if (info.empty())
                info = tab.editor()->isModified() ? "modifiche non salvate" : "solo lettura";
            else if (tab.editor()->hasUnsavedLines()) info += " · non salvate";
        } else {
            info = tab.modified ? "ibernata · modifiche non salvate" : "ibernata";
        }
        ActivityLog::instance().add(ActivityKind::Closed, baseName(p), p, info);
    }
    if (tab.editor()) tab.editor()->clearCallbacks();
    memoryManager_.removeSnapshot(tab.id);

    std::unique_ptr<Editor> dead;
    if (tab.editor()) dead = std::move(tab.editorPtr()); // tolto dal vettore prima di distruggerlo
    memoryTransition_ = true;
    gtk_notebook_remove_page(GTK_NOTEBOOK(notebook_), index);
    tabs_.erase(tabs_.begin() + index);
    memoryTransition_ = false;
    updateTabWidths();
    dead.reset();

    if (tabs_.empty()) newTab();
    else { updateStatus(); refreshOutline(); updateUndoButtons(); }
    if (!restoringSession_) saveSettings();
}

void Application::refreshOutline()
{
    if (!outline_) return;
    Editor* ed = currentEditor();
    if (ed) outline_->setSymbols(ed->symbols());
    else outline_->setSymbols({});
}

ProjectTree* Application::createProjectTree(const std::string& dir)
{
    if (!projectNotebook_) return nullptr;
    auto tree = std::make_unique<ProjectTree>();
    ProjectTree* raw = tree.get();
    raw->onOpenFile([this](const std::string& path) { openFile(path); });
    if (!dir.empty()) raw->setRoot(dir);

    gchar* base = dir.empty() ? g_strdup(I18n::tr("Progetto").c_str())
                              : g_path_get_basename(dir.c_str());
    GtkWidget* tabLabel = gtk_label_new(base ? base : I18n::tr("Progetto").c_str());
    g_free(base);
    const int page = gtk_notebook_append_page(GTK_NOTEBOOK(projectNotebook_), raw->widget(), tabLabel);
    gtk_notebook_set_tab_reorderable(GTK_NOTEBOOK(projectNotebook_), raw->widget(), FALSE);
    projectTrees_.push_back(std::move(tree));
    project_ = raw;
    if (projectPanel_) gtk_widget_set_visible(projectPanel_, TRUE);
    if (window_) {
        GAction* action = g_action_map_lookup_action(G_ACTION_MAP(window_), "show-project");
        if (action && G_IS_SIMPLE_ACTION(action))
            g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(TRUE));
    }
    if (page >= 0) gtk_notebook_set_current_page(GTK_NOTEBOOK(projectNotebook_), page);
    return raw;
}

void Application::updateProjectSelection(int page)
{
    if (page < 0 || page >= static_cast<int>(projectTrees_.size())) {
        project_ = nullptr;
        return;
    }
    project_ = projectTrees_[static_cast<size_t>(page)].get();
    if (project_ && !project_->root().empty()) {
        lastProject_ = project_->root();
        saveSettings();
    }
}

void Application::closeCurrentProject()
{
    if (!projectNotebook_) return;
    const int page = gtk_notebook_get_current_page(GTK_NOTEBOOK(projectNotebook_));
    if (page < 0 || page >= static_cast<int>(projectTrees_.size())) return;

    projectSelectionTransition_ = true;
    gtk_notebook_remove_page(GTK_NOTEBOOK(projectNotebook_), page);
    projectTrees_.erase(projectTrees_.begin() + page);
    projectSelectionTransition_ = false;

    const int remaining = gtk_notebook_get_current_page(GTK_NOTEBOOK(projectNotebook_));
    if (remaining >= 0 && remaining < static_cast<int>(projectTrees_.size()))
        updateProjectSelection(remaining);
    else {
        project_ = nullptr;
        lastProject_.clear();
        saveSettings();
    }
}

void Application::updateTabWidths()
{
    if (!notebook_ || tabs_.empty()) return;

    // Il comportamento imita le tab di Chrome: larghe quando sono poche,
    // progressivamente più strette quando aumentano, con un limite minimo.
    const int allocated = gtk_widget_get_width(notebook_);
    const int available = allocated > 0 ? std::max(1, allocated - 16) : 960;
    const int count = static_cast<int>(tabs_.size());
    const int tabWidth = std::clamp(available / std::max(1, count), 64, 224);
    const int activePage = gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook_));

    for (size_t i = 0; i < tabs_.size(); ++i) {
        Tab& tab = tabs_[i];
        if (!tab.label) continue;

        // Nelle schede molto strette il pulsante di chiusura compare solo sulla
        // scheda attiva, come avviene nei browser per preservare spazio al titolo.
        const bool showClose = tabWidth >= 112 || static_cast<int>(i) == activePage;
        if (tab.closeButton) gtk_widget_set_visible(tab.closeButton, showClose);

        const int closeSpace = showClose ? 24 : 0;
        const int labelWidth = std::max(18, tabWidth - closeSpace - 18);
        gtk_label_set_ellipsize(GTK_LABEL(tab.label), PANGO_ELLIPSIZE_END);
        gtk_label_set_width_chars(GTK_LABEL(tab.label), 1);
        gtk_label_set_max_width_chars(GTK_LABEL(tab.label), std::max(3, labelWidth / 7));
        gtk_widget_set_size_request(tab.label, labelWidth, -1);
        gtk_widget_set_hexpand(tab.label, TRUE);
        gtk_widget_set_halign(tab.label, GTK_ALIGN_FILL);

        if (GtkWidget* tabBox = gtk_widget_get_parent(tab.label)) {
            gtk_widget_set_size_request(tabBox, tabWidth, -1);
            gtk_widget_set_hexpand(tabBox, FALSE);
            gtk_widget_set_halign(tabBox, GTK_ALIGN_FILL);
            gtk_widget_queue_resize(tabBox);
        }
        updateTabLabel(static_cast<int>(i));
    }
}

void Application::selectTab(int index)
{
    if (!notebook_ || index < 0 || index >= static_cast<int>(tabs_.size())) return;
    gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook_), index);
    if (tabs_[static_cast<size_t>(index)].hibernated())
        deferRestoreTab(tabs_[static_cast<size_t>(index)].id);
}

void Application::deferSelectTab(int index)
{
    if (index < 0 || index >= static_cast<int>(tabs_.size())) return;
    const std::uint64_t id = tabs_[static_cast<size_t>(index)].id;
    if (tabSelectIdle_) g_source_remove(tabSelectIdle_);
    struct Request { Application* self; std::uint64_t id; };
    auto* request = new Request{this, id};
    tabSelectIdle_ = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE,
        +[](gpointer data) -> gboolean {
            auto* request = static_cast<Request*>(data);
            Application* self = request->self;
            self->tabSelectIdle_ = 0;
            const auto it = std::find_if(self->tabs_.begin(), self->tabs_.end(),
                [id = request->id](const Tab& tab) { return tab.id == id; });
            if (it != self->tabs_.end())
                self->selectTab(static_cast<int>(std::distance(self->tabs_.begin(), it)));
            return G_SOURCE_REMOVE;
        }, request, +[](gpointer data) { delete static_cast<Request*>(data); });
}

void Application::deferRestoreTab(std::uint64_t id)
{
    pendingRestoreTabId_ = id;
    if (tabRestoreIdle_) return;
    tabRestoreIdle_ = g_idle_add(+[](gpointer data) -> gboolean {
        auto* self = static_cast<Application*>(data);
        self->tabRestoreIdle_ = 0;
        const std::uint64_t id = self->pendingRestoreTabId_;
        self->pendingRestoreTabId_ = 0;
        if (!self->notebook_) return G_SOURCE_REMOVE;
        const auto it = std::find_if(self->tabs_.begin(), self->tabs_.end(),
            [id](const Tab& tab) { return tab.id == id; });
        if (it == self->tabs_.end()) return G_SOURCE_REMOVE;
        const int index = static_cast<int>(std::distance(self->tabs_.begin(), it));
        if (gtk_notebook_get_current_page(GTK_NOTEBOOK(self->notebook_)) != index || !it->hibernated())
            return G_SOURCE_REMOVE;
        Editor* restored = self->restoreTab(index);
        if (!restored) return G_SOURCE_REMOVE;
        for (auto& tab : self->tabs_) {
            if (Editor* editor = tab.editor()) {
                if (editor->isVirtualized()) editor->setVirtualActive(editor == restored);
                else editor->setMinimapActive(editor == restored && !self->memoryManager_.underMemoryPressure());
            }
        }
        self->updateStatus(index);
        self->refreshOutline();
        self->updateUndoButtons();
        if (self->pendingNavigationTabId_ == id) {
            restored->goTo(self->pendingNavigationLine_, self->pendingNavigationColumn_);
            self->pendingNavigationTabId_ = 0;
        }
        restored->focus();
        if (self->pendingCloseTabId_ == id) {
            self->pendingCloseTabId_ = 0;
            self->closeTab(restored);
        }
        return G_SOURCE_REMOVE;
    }, this);
}

void Application::changeLanguage(const std::string& language)
{
    if (language != "system" && language != "it" && language != "en") return;
    language_ = language;
    saveSettings();
    if (output_) {
        const std::string message = I18n::isEnglish()
            ? "Language preference saved. Restart IDEe to apply it.\n"
            : "Preferenza lingua salvata. Riavvia IDEe per applicarla.\n";
        output_->append(message);
    }
}

void Application::updateTabLabel(int index)
{
    if (index < 0 || index >= static_cast<int>(tabs_.size())) return;
    Tab& tab = tabs_[static_cast<size_t>(index)];
    const std::string& path = tab.path();
    const std::string name = path.empty() ? I18n::tr("Senza titolo") : baseName(path);
    gchar* esc = g_markup_escape_text(name.c_str(), -1);
    std::string markup;
    if (tab.modified) markup += "<span foreground=\"#E5B567\">●</span> ";
    if (!tab.editor()) markup += "<span foreground=\"#7C8B9A\">◌</span> ";
    markup += esc;
    g_free(esc);
    gtk_label_set_markup(GTK_LABEL(tab.label), markup.c_str());

    std::string tooltip;
    if (!tab.editor()) {
        tooltip = I18n::tr("Scheda ibernata: testo conservato in uno snapshot temporaneo");
        if (!path.empty()) tooltip += "\n" + path;
    } else {
        tooltip = path;
    }
    if (index < 9) {
        if (!tooltip.empty()) tooltip += "\n";
        tooltip += "Ctrl+" + std::to_string(index + 1);
    }
    if (index == static_cast<int>(tabs_.size()) - 1) {
        if (!tooltip.empty()) tooltip += "\n";
        tooltip += "Ctrl+0";
    }
    gtk_widget_set_tooltip_text(tab.label, tooltip.empty() ? nullptr : tooltip.c_str());
}

void Application::refreshTab(Editor* ed)
{
    const int i = indexOf(ed);
    if (i < 0) return;
    Tab& tab = tabs_[static_cast<size_t>(i)];
    tab.modified = ed->isModified();
    tab.lastUsedMicros = g_get_monotonic_time();
    updateTabLabel(i);
    if (i == gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook_))) updateStatus(i);
}

void Application::updateStatus(int index)
{
    if (!statusPos_) return;
    if (index < 0) index = gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook_));

    Editor* ed = editorAt(index);
    if (!ed) return;
    Tab& t = tabs_[static_cast<size_t>(index)];
    t.modified = ed->isModified();

    gtk_label_set_text(GTK_LABEL(statusPos_),
                       (I18n::tr("Ln ") + std::to_string(t.line) + I18n::tr(", Col ") + std::to_string(t.col)).c_str());
    gtk_label_set_text(GTK_LABEL(statusLang_), ed->languageName().c_str());

    const std::string file = ed->path().empty() ? I18n::tr("Senza titolo") : baseName(ed->path());
    std::string title = file;
    if (project_ && !project_->root().empty())
        title = baseName(project_->root()) + "  ›  " + file;
    if (ed->isModified()) title += " •";
    gtk_label_set_text(GTK_LABEL(titleLabel_), title.c_str());
    gtk_window_set_title(GTK_WINDOW(window_), (file + " — IDEe").c_str());
}

// ---------------------------------------------------------------------------
// Riapri scheda chiusa / frecce annulla-ripeti
// ---------------------------------------------------------------------------
void Application::reopenClosedTab()
{
    while (!closedTabs_.empty()) {
        const ClosedTab c = closedTabs_.back();
        closedTabs_.pop_back();

        if (indexOfPath(c.path) >= 0) continue;                         // è già aperta
        if (!g_file_test(c.path.c_str(), G_FILE_TEST_IS_REGULAR)) continue;   // nel frattempo cancellata

        openFile(c.path);
        if (const int i = indexOfPath(c.path); i >= 0)
            if (Editor* ed = editorAt(i)) ed->goTo(c.line, c.col);
        return;
    }

    gtk_label_set_text(GTK_LABEL(statusMsg_), I18n::tr("Nessuna scheda chiusa da riaprire").c_str());
    g_object_ref(statusMsg_);
    g_timeout_add_seconds(3, +[](gpointer w) -> gboolean {
        gtk_label_set_text(GTK_LABEL(w), "");
        g_object_unref(w);
        return G_SOURCE_REMOVE;
    }, statusMsg_);
}

void Application::updateUndoButtons()
{
    if (!undoBtn_ || !redoBtn_) return;
    Editor* e = currentEditor();
    gtk_widget_set_sensitive(undoBtn_, e && e->canUndo());
    gtk_widget_set_sensitive(redoBtn_, e && e->canRedo());
}
