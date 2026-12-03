// File, esecuzione, comandi Vim e impostazioni di Application

#include "app/Application.hpp"
#include "app/I18n.hpp"

#include "AppUtil.hpp"
#include "compiler/Compiler.hpp"
#include "ui/Theme.hpp"
#include "util/Utf8.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <sstream>

using app_util::postToUi;

namespace {

std::string baseName(const std::string& path)
{
    gchar* b = g_path_get_basename(path.c_str());
    std::string s = b;
    g_free(b);
    return s;
}

std::string lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

void setInitialFolder(GtkFileDialog* dlg, const std::string& dir)
{
    if (dir.empty()) return;
    GFile* f = g_file_new_for_path(dir.c_str());
    gtk_file_dialog_set_initial_folder(dlg, f);
    g_object_unref(f);
}

} // namespace

// ---------------------------------------------------------------------------
// Salvataggio
// ---------------------------------------------------------------------------
void Application::confirmSave(Editor* ed, std::function<void()> proceed)
{
    struct Ctx { Application* self; Editor* ed; std::function<void()> next; };
    auto* ctx = new Ctx{this, ed, std::move(proceed)};

    const std::string name = ed->path().empty() ? I18n::tr("Senza titolo") : baseName(ed->path());
    GtkAlertDialog* dlg = gtk_alert_dialog_new(I18n::tr("Salvare le modifiche a \"%s\"?").c_str(), name.c_str());
    gtk_alert_dialog_set_detail(dlg, I18n::tr("Se non le salvi, andranno perse.").c_str());
    const std::string cancelLabel = I18n::tr("Annulla");
    const std::string discardLabel = I18n::tr("Scarta");
    const std::string saveLabel = I18n::tr("Salva");
    const char* buttons[] = {cancelLabel.c_str(), discardLabel.c_str(), saveLabel.c_str(), nullptr};
    gtk_alert_dialog_set_buttons(dlg, buttons);
    gtk_alert_dialog_set_cancel_button(dlg, 0);
    gtk_alert_dialog_set_default_button(dlg, 2);

    gtk_alert_dialog_choose(dlg, GTK_WINDOW(window_), nullptr,
        +[](GObject* src, GAsyncResult* res, gpointer d) {
            std::unique_ptr<Ctx> c(static_cast<Ctx*>(d));
            GError* err = nullptr;
            const int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(src), res, &err);
            if (err) { g_clear_error(&err); return; }
            if (c->self->indexOf(c->ed) < 0) return;

            if (choice == 1) {                     // Scarta
                c->ed->markClean();
                c->next();
            } else if (choice == 2) {              // Salva
                c->self->saveEditor(c->ed, std::move(c->next));
            }
        },
        ctx);
    g_object_unref(dlg);
}

void Application::saveEditor(Editor* ed, std::function<void()> then)
{
    if (indexOf(ed) < 0) return;
    if (ed->path().empty()) {
        saveAs(ed, std::move(then));
        return;
    }
    if (ed->saveFile()) {
        logSaved(ed, false);
        refreshTab(ed);
        if (then) then();
    } else {
        output_->append(I18n::tr("Salvataggio non riuscito: ") + ed->path() + "\n", true);
    }
}

void Application::saveAs(Editor* ed, std::function<void()> then)
{
    struct Ctx { Application* self; Editor* ed; std::function<void()> next; };
    auto* ctx = new Ctx{this, ed, std::move(then)};

    GtkFileDialog* dlg = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dlg, I18n::tr("Salva con nome").c_str());
    gtk_file_dialog_set_initial_name(dlg, "main.cpp");
    setInitialFolder(dlg, project_ ? project_->root() : std::string());

    gtk_file_dialog_save(dlg, GTK_WINDOW(window_), nullptr,
        +[](GObject* src, GAsyncResult* res, gpointer d) {
            std::unique_ptr<Ctx> c(static_cast<Ctx*>(d));
            GError* err = nullptr;
            GFile* file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(src), res, &err);
            g_clear_error(&err);
            if (!file) return;

            gchar* path = g_file_get_path(file);
            g_object_unref(file);
            if (!path || c->self->indexOf(c->ed) < 0) { g_free(path); return; }

            const bool wasNew = c->ed->path().empty();
            const bool ok = c->ed->saveFileAs(path);
            if (ok) c->self->logSaved(c->ed, wasNew);
            if (!ok)
                c->self->output_->append(I18n::tr("Salvataggio non riuscito: ") + path + "\n", true);
            g_free(path);

            c->self->refreshTab(c->ed);
            if (ok && c->next) c->next();
        },
        ctx);
    g_object_unref(dlg);
}

void Application::saveAll()
{
    for (auto& t : tabs_) {
        const std::string& path = t.path();
        if (!t.modified || path.empty()) continue;
        if (Editor* ed = t.editor()) {
            if (ed->saveFile()) logSaved(ed, false);
            refreshTab(ed);
            continue;
        }

        // Copia lo snapshot direttamente su file: il testo non passa in RAM.
        const std::string snapshot = memoryManager_.snapshotPath(t.id);
        if (snapshot.empty() || !g_file_test(snapshot.c_str(), G_FILE_TEST_EXISTS)) {
            output_->append(I18n::tr("Salvataggio della scheda ibernata non riuscito: snapshot mancante per ") +
                            path + "\n", true);
            continue;
        }
        GFile* source = g_file_new_for_path(snapshot.c_str());
        GFile* destination = g_file_new_for_path(path.c_str());
        GError* error = nullptr;
        const gboolean ok = g_file_copy(source, destination, G_FILE_COPY_OVERWRITE,
                                        nullptr, nullptr, nullptr, &error);
        g_object_unref(source);
        g_object_unref(destination);
        if (!ok) {
            output_->append(I18n::tr("Salvataggio della scheda ibernata non riuscito: ") + path +
                            (error ? std::string(" ( ") + error->message + " )" : "") + "\n", true);
            g_clear_error(&error);
            continue;
        }
        g_clear_error(&error);
        ActivityLog::instance().add(ActivityKind::Saved, baseName(path), path,
                                    I18n::tr("contenuto ibernato salvato su disco"));
        t.modified = false;
        updateTabLabel(static_cast<int>(&t - tabs_.data()));
    }
}

// ---------------------------------------------------------------------------
// Apri file / cartella
// ---------------------------------------------------------------------------
void Application::openFileDialog()
{
    GtkFileDialog* dlg = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dlg, I18n::tr("Apri file").c_str());
    setInitialFolder(dlg, project_ ? project_->root() : std::string());

    gtk_file_dialog_open(dlg, GTK_WINDOW(window_), nullptr,
        +[](GObject* src, GAsyncResult* res, gpointer d) {
            GError* err = nullptr;
            GFile* file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, &err);
            g_clear_error(&err);
            if (!file) return;
            if (gchar* path = g_file_get_path(file)) {
                static_cast<Application*>(d)->openFile(path);
                g_free(path);
            }
            g_object_unref(file);
        },
        this);
    g_object_unref(dlg);
}

void Application::openFolderDialog()
{
    GtkFileDialog* dlg = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dlg, I18n::tr("Apri cartella").c_str());
    setInitialFolder(dlg, project_ ? project_->root() : std::string());

    gtk_file_dialog_select_folder(dlg, GTK_WINDOW(window_), nullptr,
        +[](GObject* src, GAsyncResult* res, gpointer d) {
            GError* err = nullptr;
            GFile* file = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(src), res, &err);
            g_clear_error(&err);
            if (!file) return;
            if (gchar* path = g_file_get_path(file)) {
                ActivityLog::instance().add(ActivityKind::Project, baseName(path), path);
                static_cast<Application*>(d)->setProject(path);
                g_free(path);
            }
            g_object_unref(file);
        },
        this);
    g_object_unref(dlg);
}

void Application::setProject(const std::string& dir)
{
    if (dir.empty() || !projectNotebook_) return;

    if (projectPanel_) gtk_widget_set_visible(projectPanel_, TRUE);
    if (window_) {
        GAction* action = g_action_map_lookup_action(G_ACTION_MAP(window_), "show-project");
        if (action && G_IS_SIMPLE_ACTION(action))
            g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(TRUE));
    }

    gchar* canonical = g_canonicalize_filename(dir.c_str(), nullptr);
    const std::string normalized = canonical ? canonical : dir;
    g_free(canonical);

    // Riaprire una cartella gia' presente seleziona la sua scheda invece di
    // crearne una copia. Una cartella diversa diventa un secondo progetto.
    for (size_t i = 0; i < projectTrees_.size(); ++i) {
        const std::string& existing = projectTrees_[i]->root();
#ifdef _WIN32
        const bool same = !existing.empty() && g_ascii_strcasecmp(existing.c_str(), normalized.c_str()) == 0;
#else
        const bool same = !existing.empty() && existing == normalized;
#endif
        if (same) {
            project_ = projectTrees_[i].get();
            gtk_notebook_set_current_page(GTK_NOTEBOOK(projectNotebook_), static_cast<int>(i));
            lastProject_ = normalized;
            saveSettings();
            updateStatus();
            return;
        }
    }

    if (project_ && project_->root().empty()) {
        project_->setRoot(normalized);
        const int page = gtk_notebook_page_num(GTK_NOTEBOOK(projectNotebook_), project_->widget());
        if (page >= 0) {
            gchar* base = g_path_get_basename(normalized.c_str());
            GtkWidget* label = gtk_notebook_get_tab_label(GTK_NOTEBOOK(projectNotebook_), project_->widget());
            if (label && GTK_IS_LABEL(label)) gtk_label_set_text(GTK_LABEL(label), base);
            g_free(base);
        }
    } else {
        project_ = createProjectTree(normalized);
    }

    lastProject_ = normalized;
    saveSettings();
    updateStatus();
}

// Conserva solo la coda dell'output: evita una seconda copia illimitata
// delle diagnostiche del compilatore in memoria.
void Application::rememberOutput(const std::string& text)
{
    // Basta una coda breve di diagnostiche; una stderr infinita non deve
    // provocare una scansione regex enorme quando l'utente preme Stop.
    constexpr std::size_t kMaxRememberedOutput = 256u * 1024u;
    if (text.size() >= kMaxRememberedOutput) {
        lastOutput_.assign(text.data() + (text.size() - kMaxRememberedOutput),
                           kMaxRememberedOutput);
        return;
    }
    const std::size_t combined = lastOutput_.size() + text.size();
    if (combined > kMaxRememberedOutput)
        lastOutput_.erase(0, combined - kMaxRememberedOutput);
    lastOutput_.append(text);
}

// Le callback libuv non devono creare migliaia di sorgenti idle GTK. I blocchi
// vengono raccolti in una coda limitata e consumati a piccoli lotti dal main loop.
void Application::queueProcessOutput(const std::string& text, bool isError)
{
    constexpr std::size_t kMaxQueuedBytes = 128u * 1024u;
    std::string chunk = text;
    if (chunk.size() > kMaxQueuedBytes) {
        chunk.erase(0, chunk.size() - kMaxQueuedBytes);
        chunk.insert(0, "\n[... output precedente scartato ...]\n");
    }

    {
        std::lock_guard<std::mutex> lock(outputQueueMutex_);
        const std::size_t incomingBytes = chunk.size();
        if (!outputQueue_.empty() && !outputQueue_.back().action &&
            outputQueue_.back().isError == isError) {
            outputQueue_.back().text += chunk;
        } else {
            outputQueue_.push_back({std::move(chunk), isError, {}});
        }
        outputQueueBytes_ += incomingBytes;
        while (outputQueueBytes_ > kMaxQueuedBytes) {
            auto it = std::find_if(outputQueue_.begin(), outputQueue_.end(),
                [](const PendingOutput& item) { return !item.action && !item.text.empty(); });
            if (it == outputQueue_.end()) break;
            const std::size_t excess = outputQueueBytes_ - kMaxQueuedBytes;
            if (it->text.size() <= excess) {
                outputQueueBytes_ -= it->text.size();
                outputQueue_.erase(it);
            } else {
                it->text.erase(0, excess);
                outputQueueBytes_ -= excess;
            }
        }
        if (!outputFlushScheduled_) {
            outputFlushScheduled_ = true;
            outputFlushSource_ = g_timeout_add(40, +[](gpointer data) -> gboolean {
                return static_cast<Application*>(data)->flushProcessOutput() ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
            }, this);
        }
    }
}

void Application::queueProcessAction(std::function<void()> action)
{
    std::lock_guard<std::mutex> lock(outputQueueMutex_);
    outputQueue_.push_back({{}, false, std::move(action)});
    if (!outputFlushScheduled_) {
        outputFlushScheduled_ = true;
        outputFlushSource_ = g_timeout_add(40, +[](gpointer data) -> gboolean {
            return static_cast<Application*>(data)->flushProcessOutput() ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
        }, this);
    }
}

bool Application::flushProcessOutput()
{
    constexpr std::size_t kBatchBytes = 6u * 1024u;
    std::vector<PendingOutput> batch;
    std::size_t consumed = 0;
    bool finished = false;
    {
        std::lock_guard<std::mutex> lock(outputQueueMutex_);
        while (!outputQueue_.empty()) {
            PendingOutput& front = outputQueue_.front();
            if (!front.action && consumed >= kBatchBytes) break;
            if (front.action) {
                batch.push_back({{}, false, std::move(front.action)});
                outputQueue_.pop_front();
                continue;
            }
            const std::size_t allowance = kBatchBytes - consumed;
            const std::size_t take = std::min(front.text.size(), std::max<std::size_t>(allowance, 1u));
            PendingOutput item;
            item.text.assign(front.text.data(), take);
            item.isError = front.isError;
            batch.push_back(std::move(item));
            front.text.erase(0, take);
            outputQueueBytes_ -= take;
            consumed += take;
            if (front.text.empty()) outputQueue_.pop_front();
        }
        if (outputQueue_.empty()) {
            outputFlushScheduled_ = false;
            outputFlushSource_ = 0;
            finished = true;
        }
    }

    for (auto& item : batch) {
        if (item.action) {
            item.action();
        } else if (!item.text.empty() && output_) {
            // markErrors analizza solo stderr: non deve scandire centinaia di
            // migliaia di righe stdout dopo aver fermato un ciclo infinito.
            if (item.isError) rememberOutput(item.text);
            output_->append(item.text, item.isError);
        }
    }
    return !finished;
}

// ---------------------------------------------------------------------------
// Compilazione ed esecuzione
// ---------------------------------------------------------------------------
void Application::execute(bool runAfter)
{
    Editor* ed = currentEditor();
    if (!ed || runner_.running()) return;

    if (ed->path().empty()) {                       // prima va salvato
        saveAs(ed, [this, runAfter] { execute(runAfter); });
        return;
    }
    saveAll();

    for (auto& t : tabs_) if (Editor* ed = t.editor()) ed->clearErrorMarks();
    lastOutput_.clear();
    {
        std::lock_guard<std::mutex> lock(outputQueueMutex_);
        outputQueue_.clear();
        outputQueueBytes_ = 0;
    }
    output_->setInputEnabled(false);
    // Un programma interattivo deve avere sempre la console visibile, anche se
    // l'utente l'aveva nascosta in precedenza.
    if (output_) gtk_widget_set_visible(output_->widget(), TRUE);
    if (window_) {
        GAction* consoleAction = g_action_map_lookup_action(G_ACTION_MAP(window_), "show-console");
        if (consoleAction && G_IS_SIMPLE_ACTION(consoleAction))
            g_simple_action_set_state(G_SIMPLE_ACTION(consoleAction), g_variant_new_boolean(TRUE));
    }
    output_->clear();
    output_->setTitle(I18n::tr("Esegui") + ": " + baseName(ed->path()));

    const std::string path = ed->path();
    lastRunDir_ = util::toUtf8(util::fromUtf8(path).parent_path());

    if (Compiler::isWebFile(path)) {
        startWeb(path);
        return;
    }

    auto plan = Compiler::plan(path, runAfter);
    if (!plan) {
        output_->append(I18n::tr("Tipo di file non supportato: ") + path + "\n" +
                        I18n::tr("Supportati: .c .cpp .py .java .html") + "\n", true);
        return;
    }

    // Tempo di esecuzione misurato con clock monotono, aggiornato mentre il
    // programma gira. Non e' una misura CPU: e' il tempo reale trascorso.
    if (runTimer_) { g_source_remove(runTimer_); runTimer_ = 0; }
    runStartedMicros_ = g_get_monotonic_time();
    if (statusPerf_) gtk_label_set_text(GTK_LABEL(statusPerf_), "Tempo totale: 0.0 s");

    // Le callback libuv accodano i dati; la UI li consuma a intervalli regolari
    // e con un budget di byte per frame, così uno stdout infinito non monopolizza GTK.
    runner_.start(
        std::move(*plan),
        [this](const std::string& text, bool isErr) {
            queueProcessOutput(text, isErr);
        },
        [this, runAfter, path](int code) {
            queueProcessAction([this, code, runAfter, path] {
                if (output_) output_->setInputEnabled(false);
                if (runTimer_) { g_source_remove(runTimer_); runTimer_ = 0; }
                if (statusPerf_ && runStartedMicros_ != 0) {
                    const double seconds = static_cast<double>(g_get_monotonic_time() - runStartedMicros_) / 1000000.0;
                    char duration[96];
                    g_snprintf(duration, sizeof(duration), "Tempo totale: %.3f s", seconds);
                    gtk_label_set_text(GTK_LABEL(statusPerf_), duration);
                    runStartedMicros_ = 0;
                }
                ActivityLog::instance().add(
                    code == 0 ? (runAfter ? ActivityKind::Run : ActivityKind::Built) : ActivityKind::Error,
                    baseName(path) + (code == 0 ? "" : " (codice " + std::to_string(code) + ")"), path);
                if (output_) output_->append("\n[" + I18n::tr("Terminato con codice") + " " + std::to_string(code) + "]\n", code != 0);
                if (code != 0) markErrors();
            });
        },
        [this](bool enabled) {
            queueProcessAction([this, enabled] {
                if (output_) output_->setInputEnabled(enabled);
            });
        });

    runTimer_ = g_timeout_add(150, +[](gpointer data) -> gboolean {
        auto* self = static_cast<Application*>(data);
        if (!self->statusPerf_ || self->runStartedMicros_ == 0) {
            self->runTimer_ = 0;
            return G_SOURCE_REMOVE;
        }
        const double seconds = static_cast<double>(g_get_monotonic_time() - self->runStartedMicros_) / 1000000.0;
        char message[96];
        g_snprintf(message, sizeof(message), "Tempo totale: %.1f s", seconds);
        gtk_label_set_text(GTK_LABEL(self->statusPerf_), message);
        if (!self->runner_.running()) {
            self->runTimer_ = 0;
            return G_SOURCE_REMOVE;
        }
        return G_SOURCE_CONTINUE;
    }, this);
}

void Application::markErrors()
{
    struct Hit { OutputPanel::Location loc; bool isError; bool isFrame; };
    std::vector<Hit> hits;

    std::istringstream in(lastOutput_);
    std::string line;
    while (std::getline(in, line)) {
        OutputPanel::Location loc;
        if (!OutputPanel::parseLocation(line, loc)) continue;

        gchar* abs = g_canonicalize_filename(loc.path.c_str(), lastRunDir_.c_str());
        loc.path = abs;
        g_free(abs);

        hits.push_back({loc, lower(line).find("error") != std::string::npos,
                        line.find("File \"") != std::string::npos});
    }
    if (hits.empty()) return;

    for (const auto& h : hits) {
        if (!h.isError && !h.isFrame) continue;
        if (const int i = indexOfPath(h.loc.path); i >= 0)
            if (Editor* ed = editorAt(i)) ed->addErrorMark(h.loc.line);
    }

    // Come Code::Blocks: salta al primo errore (o all'ultimo frame di un traceback Python)
    const Hit* target = &hits.back();
    for (const auto& h : hits)
        if (h.isError) { target = &h; break; }
    openAt(target->loc.path, target->loc.line, target->loc.col);
}

void Application::startWeb(const std::string& path)
{
    const std::filesystem::path p = util::fromUtf8(path);
    const std::string dir  = util::toUtf8(p.parent_path());
    const std::string name = util::toUtf8(p.filename());

    const int port = server_.start(dir);
    if (port < 0) {
        output_->append(I18n::tr("Impossibile avviare il server locale.\n"), true);
        return;
    }

    gchar* escaped = g_uri_escape_string(name.c_str(), nullptr, FALSE);
    const std::string url = "http://127.0.0.1:" + std::to_string(port) + "/" + escaped;
    g_free(escaped);

    output_->append(I18n::tr("Server locale attivo: ") + url + "\n");

    GError* err = nullptr;
    if (!g_app_info_launch_default_for_uri(url.c_str(), nullptr, &err)) {
        output_->append(I18n::tr("Impossibile aprire il browser: ") +
                        (err ? err->message : I18n::tr("errore sconosciuto")) + "\n", true);
        g_clear_error(&err);
    }
}

void Application::stopAll()
{
    runner_.stop();
    if (output_) output_->setInputEnabled(false);
    if (server_.running()) {
        server_.stop();
        output_->append(I18n::tr("Server locale fermato.\n"));
    }
}

// ---------------------------------------------------------------------------
// Chiusura e Vim
// ---------------------------------------------------------------------------
// true = la finestra può chiudersi
bool Application::handleCloseRequest()
{
    for (size_t i = 0; i < tabs_.size(); ++i) {
        if (!tabs_[i].modified) continue;

        gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook_), static_cast<int>(i));
        Editor* ed = editorAt(static_cast<int>(i));
        if (!ed) return false; // snapshot intatto: non chiudere se il ripristino fallisce
        // Dopo "Salva"/"Scarta" richiude la finestra: si passa al prossimo file modificato
        confirmSave(ed, [this] { gtk_window_close(GTK_WINDOW(window_)); });
        return false;
    }
    runner_.stop();
    server_.stop();
    saveSettings();
    return true;
}

bool Application::vimCommand(Editor* ed, const std::string& raw)
{
    std::string c = raw;
    if (!c.empty() && c[0] == ':') c.erase(0, 1);
    while (!c.empty() && std::isspace(static_cast<unsigned char>(c.back()))) c.pop_back();

    // La chiusura distrugge l'editor che sta emettendo il segnale: va rimandata
    if (c == "q" || c == "quit" || c == "close") {
        postToUi([this, ed] { closeTab(ed); });
        return true;
    }
    if (c == "q!") {
        postToUi([this, ed] { closeTab(ed, false); });
        return true;
    }
    if (c == "wq" || c == "x") {
        postToUi([this, ed] { saveEditor(ed, [this, ed] { closeTab(ed, false); }); });
        return true;
    }
    if (c == "wa") { postToUi([this] { saveAll(); }); return true; }
    if (c == "qa" || c == "qall") {
        postToUi([this] { gtk_window_close(GTK_WINDOW(window_)); });
        return true;
    }
    if (c == "qa!") {
        postToUi([this] {
            for (auto& t : tabs_) {
                if (Editor* ed = t.editor()) ed->markClean();
                t.modified = false;
                if (Editor* ed = t.editor()) refreshTab(ed);
                else updateTabLabel(static_cast<int>(&t - tabs_.data()));
            }
            gtk_window_close(GTK_WINDOW(window_));
        });
        return true;
    }
    return false;   // :w, :e ... li gestisce GtkSourceView (segnali write/edit)
}

// ---------------------------------------------------------------------------
// Zoom e impostazioni
// ---------------------------------------------------------------------------
void Application::zoom(int delta)
{
    fontSize_ = std::clamp(fontSize_ + delta, 8, 32);
    Theme::setFontSize(fontSize_);
    saveSettings();
}

void Application::loadSettings()
{
    gchar* path = g_build_filename(g_get_user_config_dir(), "idee", "settings.ini", nullptr);
    GKeyFile* kf = g_key_file_new();

    if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, nullptr)) {
        GError* e = nullptr;

        gboolean b = g_key_file_get_boolean(kf, "editor", "vim", &e);
        if (!e) vim_ = b;
        g_clear_error(&e);

        b = g_key_file_get_boolean(kf, "editor", "ghost", &e);
        if (!e) ghost_ = b;
        g_clear_error(&e);

        const int n = g_key_file_get_integer(kf, "editor", "font_size", &e);
        if (!e) fontSize_ = std::clamp(n, 8, 32);
        g_clear_error(&e);

        if (gchar* s = g_key_file_get_string(kf, "search", "engine", nullptr)) {
            searchEngine_ = s;
            g_free(s);
        }
        if (gchar* s = g_key_file_get_string(kf, "search", "custom", nullptr)) {
            searchCustom_ = s;
            g_free(s);
        }
        if (gchar* s = g_key_file_get_string(kf, "project", "last", nullptr)) {
            lastProject_ = s;
            g_free(s);
        }
        if (gchar* s = g_key_file_get_string(kf, "general", "language", nullptr)) {
            language_ = s;
            g_free(s);
        }

        // Ultima sessione: file aperti, posizione del cursore e scheda attiva.
        gsize fileCount = 0;
        gchar** files = g_key_file_get_string_list(kf, "session", "files", &fileCount, nullptr);
        if (files) {
            gsize lineCount = 0;
            gsize columnCount = 0;
            GError* listError = nullptr;
            gint* lines = g_key_file_get_integer_list(kf, "session", "lines", &lineCount, &listError);
            g_clear_error(&listError);
            gint* columns = g_key_file_get_integer_list(kf, "session", "columns", &columnCount, &listError);
            g_clear_error(&listError);

            GError* activeError = nullptr;
            const gint storedActive = g_key_file_get_integer(kf, "session", "active", &activeError);
            const bool hasActive = activeError == nullptr;
            g_clear_error(&activeError);

            for (gsize i = 0; i < fileCount; ++i) {
                if (!files[i] || !*files[i]) continue;
                SessionTab tab;
                tab.path = files[i];
                if (lines && i < lineCount) tab.line = std::max(1, static_cast<int>(lines[i]));
                if (columns && i < columnCount) tab.col = std::max(1, static_cast<int>(columns[i]));
                sessionRestoreTabs_.push_back(std::move(tab));
            }

            if (!sessionRestoreTabs_.empty()) {
                const gint requested = hasActive ? storedActive : 0;
                const auto activeIndex = static_cast<size_t>(std::clamp(
                    requested, 0, static_cast<gint>(sessionRestoreTabs_.size() - 1)));
                sessionRestoreActivePath_ = sessionRestoreTabs_[activeIndex].path;
                restoringSession_ = true;
            }

            g_free(lines);
            g_free(columns);
            g_strfreev(files);
        }
    }
    g_key_file_free(kf);
    g_free(path);
    I18n::configure(language_);
}

void Application::saveSettings()
{
    // Durante il ripristino asincrono non salvare una sessione parziale.
    if (restoringSession_) return;

    GKeyFile* kf = g_key_file_new();
    g_key_file_set_boolean(kf, "editor", "vim", vim_);
    g_key_file_set_boolean(kf, "editor", "ghost", ghost_);
    g_key_file_set_integer(kf, "editor", "font_size", fontSize_);
    g_key_file_set_string(kf, "project", "last", lastProject_.c_str());
    g_key_file_set_string(kf, "search", "engine", searchEngine_.c_str());
    g_key_file_set_string(kf, "search", "custom", searchCustom_.c_str());
    g_key_file_set_string(kf, "general", "language", language_.c_str());

    // Conserva solo le schede associate a file reali: una scheda chiusa con la X
    // viene rimossa da tabs_ e quindi non comparira' al prossimo avvio.
    std::vector<const gchar*> sessionFiles;
    std::vector<gint> sessionLines;
    std::vector<gint> sessionColumns;
    const int activePage = notebook_
        ? gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook_)) : -1;
    gint activeSessionIndex = 0;
    gint sessionIndex = 0;
    bool activeFileStored = false;
    for (size_t i = 0; i < tabs_.size(); ++i) {
        const std::string& filePath = tabs_[i].path();
        if (filePath.empty()) continue;
        sessionFiles.push_back(filePath.c_str());
        sessionLines.push_back(std::max(1, tabs_[i].line));
        sessionColumns.push_back(std::max(1, tabs_[i].col));
        if (static_cast<int>(i) == activePage) {
            activeSessionIndex = sessionIndex;
            activeFileStored = true;
        }
        ++sessionIndex;
    }
    if (!sessionFiles.empty()) {
        if (!activeFileStored) activeSessionIndex = 0;
        g_key_file_set_string_list(kf, "session", "files",
                                   sessionFiles.data(), sessionFiles.size());
        g_key_file_set_integer_list(kf, "session", "lines",
                                    sessionLines.data(), sessionLines.size());
        g_key_file_set_integer_list(kf, "session", "columns",
                                    sessionColumns.data(), sessionColumns.size());
        g_key_file_set_integer(kf, "session", "active", activeSessionIndex);
    }

    gchar* dir  = g_build_filename(g_get_user_config_dir(), "idee", nullptr);
    gchar* path = g_build_filename(dir, "settings.ini", nullptr);
    g_mkdir_with_parents(dir, 0755);

    gsize len = 0;
    gchar* data = g_key_file_to_data(kf, &len, nullptr);
    g_file_set_contents(path, data, static_cast<gssize>(len), nullptr);

    g_free(data);
    g_free(path);
    g_free(dir);
    g_key_file_free(kf);
}

// Registra un salvataggio con le righe modificate dall'ultimo salvataggio
void Application::logSaved(Editor* ed, bool isNew)
{
    std::string info;
    if (isNew) {
        const int n = ed->lineCount();
        info = I18n::tr("nuovo file") + " \u00b7 " + std::to_string(n) +
               " " + I18n::tr(n == 1 ? "riga" : "righe");
    } else {
        info = ed->modifiedSummary(true);
        if (info.empty()) info = "solo lettura";
    }
    ActivityLog::instance().add(ActivityKind::Saved, baseName(ed->path()), ed->path(), info);
    ed->resetUnsaved();
}
