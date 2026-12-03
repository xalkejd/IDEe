#include "editor/ProjectTree.hpp"
#include "app/I18n.hpp"

#include <cstring>
#include <memory>

namespace {
constexpr const char* kAttrs =
    "standard::name,standard::display-name,standard::icon,standard::type,"
    "standard::is-hidden,standard::file";

bool isDir(GFileInfo* info) { return g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY; }

int compareInfo(gconstpointer a, gconstpointer b, gpointer)
{
    auto* ia = G_FILE_INFO(const_cast<gpointer>(a));
    auto* ib = G_FILE_INFO(const_cast<gpointer>(b));
    const bool da = isDir(ia), db = isDir(ib);
    if (da != db) return da ? -1 : 1;
    gchar* ka = g_utf8_casefold(g_file_info_get_display_name(ia), -1);
    gchar* kb = g_utf8_casefold(g_file_info_get_display_name(ib), -1);
    const int result = g_utf8_collate(ka, kb);
    g_free(ka);
    g_free(kb);
    return result;
}

gboolean visible(gpointer item, gpointer)
{
    auto* info = G_FILE_INFO(item);
    const char* name = g_file_info_get_name(info);
    if (!name) return FALSE;
    return name[0] != '.' && std::strcmp(name, "build") != 0 &&
           std::strcmp(name, "node_modules") != 0;
}

GListModel* makeDirModel(GFile* dir)
{
    GtkDirectoryList* directory = gtk_directory_list_new(kAttrs, dir);
    gtk_directory_list_set_io_priority(directory, G_PRIORITY_DEFAULT);
    GtkFilter* filter = GTK_FILTER(gtk_custom_filter_new(visible, nullptr, nullptr));
    GtkFilterListModel* filtered = gtk_filter_list_model_new(G_LIST_MODEL(directory), filter);
    GtkSorter* sorter = GTK_SORTER(gtk_custom_sorter_new(compareInfo, nullptr, nullptr));
    return G_LIST_MODEL(gtk_sort_list_model_new(G_LIST_MODEL(filtered), sorter));
}

GListModel* createChildren(gpointer item, gpointer)
{
    auto* info = G_FILE_INFO(item);
    if (!isDir(info)) return nullptr;
    auto* file = G_FILE(g_file_info_get_attribute_object(info, "standard::file"));
    return file ? makeDirModel(file) : nullptr;
}

void setup(GtkSignalListItemFactory*, GObject* object, gpointer)
{
    auto* item = GTK_LIST_ITEM(object);
    GtkWidget* expander = gtk_tree_expander_new();
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_append(GTK_BOX(box), gtk_image_new());
    GtkWidget* label = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_box_append(GTK_BOX(box), label);
    gtk_tree_expander_set_child(GTK_TREE_EXPANDER(expander), box);
    gtk_list_item_set_child(item, expander);
}

void bind(GtkSignalListItemFactory*, GObject* object, gpointer)
{
    auto* item = GTK_LIST_ITEM(object);
    auto* row = GTK_TREE_LIST_ROW(gtk_list_item_get_item(item));
    auto* expander = GTK_TREE_EXPANDER(gtk_list_item_get_child(item));
    gtk_tree_expander_set_list_row(expander, row);
    auto* info = G_FILE_INFO(gtk_tree_list_row_get_item(row));
    if (!info) return;

    GtkWidget* box = gtk_tree_expander_get_child(expander);
    GtkWidget* image = gtk_widget_get_first_child(box);
    GtkWidget* label = gtk_widget_get_last_child(box);
    if (GIcon* icon = g_file_info_get_icon(info))
        gtk_image_set_from_gicon(GTK_IMAGE(image), icon);
    gtk_label_set_text(GTK_LABEL(label), g_file_info_get_display_name(info));
    g_object_unref(info);
}

bool removeRecursively(GFile* file, GError** error)
{
    GFileType type = g_file_query_file_type(file, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, nullptr);
    if (type == G_FILE_TYPE_DIRECTORY) {
        GFileEnumerator* enumerator = g_file_enumerate_children(
            file, "standard::name,standard::type", G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
            nullptr, error);
        if (!enumerator) return false;
        bool ok = true;
        while (ok) {
            GFileInfo* childInfo = g_file_enumerator_next_file(enumerator, nullptr, error);
            if (!childInfo) {
                if (error && *error) ok = false;
                break;
            }
            GFile* child = g_file_get_child(file, g_file_info_get_name(childInfo));
            ok = removeRecursively(child, error);
            g_object_unref(child);
            g_object_unref(childInfo);
        }
        g_file_enumerator_close(enumerator, nullptr, nullptr);
        g_object_unref(enumerator);
        if (!ok) return false;
    }
    return g_file_delete(file, nullptr, error);
}

bool validChildName(const char* name)
{
    if (!name || !*name || std::strcmp(name, ".") == 0 || std::strcmp(name, "..") == 0)
        return false;
    return std::strchr(name, '/') == nullptr && std::strchr(name, '\\') == nullptr;
}

} // namespace

ProjectTree::ProjectTree()
{
    root_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(root_, "sidebar");

    title_ = gtk_label_new(I18n::tr("Progetto").c_str());
    gtk_label_set_xalign(GTK_LABEL(title_), 0.0f);
    gtk_widget_add_css_class(title_, "panel-title");
    gtk_box_append(GTK_BOX(root_), title_);

    toolbar_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_margin_start(toolbar_, 6);
    gtk_widget_set_margin_end(toolbar_, 6);
    gtk_widget_set_margin_bottom(toolbar_, 4);
    addFileButton_ = gtk_button_new_with_label("+ File");
    addFolderButton_ = gtk_button_new_with_label("+ Cartella");
    deleteButton_ = gtk_button_new_with_label("− Elimina");
    gtk_widget_set_hexpand(addFileButton_, FALSE);
    gtk_widget_set_hexpand(addFolderButton_, FALSE);
    gtk_widget_set_hexpand(deleteButton_, FALSE);
    gtk_box_append(GTK_BOX(toolbar_), addFileButton_);
    gtk_box_append(GTK_BOX(toolbar_), addFolderButton_);
    gtk_box_append(GTK_BOX(toolbar_), deleteButton_);
    gtk_box_append(GTK_BOX(root_), toolbar_);

    g_signal_connect(addFileButton_, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<ProjectTree*>(data)->promptCreate(false);
    }), this);
    g_signal_connect(addFolderButton_, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<ProjectTree*>(data)->promptCreate(true);
    }), this);
    g_signal_connect(deleteButton_, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<ProjectTree*>(data)->deleteSelected();
    }), this);

    scroll_ = gtk_scrolled_window_new();
    gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(scroll_), FALSE);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll_), GTK_POLICY_AUTOMATIC, GTK_POLICY_ALWAYS);
    gtk_widget_set_vexpand(scroll_, TRUE);
    gtk_box_append(GTK_BOX(root_), scroll_);
    GtkWidget* hint = gtk_label_new(I18n::tr("Nessuna cartella aperta\n\nFile › Apri cartella\n(Ctrl+Maiusc+O)").c_str());
    gtk_label_set_justify(GTK_LABEL(hint), GTK_JUSTIFY_CENTER);
    gtk_widget_set_opacity(hint, 0.6);
    gtk_widget_set_valign(hint, GTK_ALIGN_START);
    gtk_widget_set_margin_top(hint, 24);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll_), hint);

    g_object_ref_sink(root_);
}

ProjectTree::~ProjectTree() { g_object_unref(root_); }

void ProjectTree::setRoot(const std::string& dir)
{
    rootDir_ = dir;
    if (dir.empty()) return;

    GFile* file = g_file_new_for_path(dir.c_str());
    gchar* base = g_file_get_basename(file);
    gtk_label_set_text(GTK_LABEL(title_), (I18n::tr("Progetto") + "  —  " + (base ? base : "")).c_str());
    g_free(base);

    // Sostituisce il vecchio modello; GtkDirectoryList aggiorna poi i figli in asincrono.
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll_), nullptr);
    GListModel* top = makeDirModel(file);
    g_object_unref(file);
    GtkTreeListModel* tree = gtk_tree_list_model_new(top, FALSE, FALSE, createChildren, nullptr, nullptr);
    GtkSingleSelection* selection = gtk_single_selection_new(G_LIST_MODEL(tree));
    GtkListItemFactory* factory = gtk_signal_list_item_factory_new();
    g_signal_connect(factory, "setup", G_CALLBACK(setup), nullptr);
    g_signal_connect(factory, "bind", G_CALLBACK(bind), nullptr);
    list_ = gtk_list_view_new(GTK_SELECTION_MODEL(selection), factory);
    g_signal_connect(list_, "activate", G_CALLBACK(+[](GtkListView*, guint position, gpointer data) {
        static_cast<ProjectTree*>(data)->activated(position);
    }), this);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll_), list_);
}

void ProjectTree::activated(guint position)
{
    if (!list_) return;
    auto* selection = GTK_SINGLE_SELECTION(gtk_list_view_get_model(GTK_LIST_VIEW(list_)));
    auto* tree = GTK_TREE_LIST_MODEL(gtk_single_selection_get_model(selection));
    GtkTreeListRow* row = gtk_tree_list_model_get_row(tree, position);
    if (!row) return;
    auto* info = G_FILE_INFO(gtk_tree_list_row_get_item(row));
    if (info) {
        if (isDir(info)) {
            gtk_tree_list_row_set_expanded(row, !gtk_tree_list_row_get_expanded(row));
        } else if (auto* file = G_FILE(g_file_info_get_attribute_object(info, "standard::file"))) {
            if (gchar* path = g_file_get_path(file)) {
                if (openCb_) openCb_(path);
                g_free(path);
            }
        }
        g_object_unref(info);
    }
    g_object_unref(row);
}

void ProjectTree::promptCreate(bool directory)
{
    if (rootDir_.empty()) {
        showError(I18n::tr("Apri prima una cartella di progetto."));
        return;
    }

    // GtkDialog e gtk_dialog_get_content_area sono deprecati in GTK4.
    // Una semplice GtkWindow modale evita le API legacy e mantiene il dialogo leggero.
    GtkWidget* dialog = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(dialog),
        directory ? I18n::tr("Nuova cartella").c_str() : I18n::tr("Nuovo file").c_str());
    gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
    gtk_window_set_resizable(GTK_WINDOW(dialog), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 380, -1);
    gtk_window_set_destroy_with_parent(GTK_WINDOW(dialog), TRUE);

    if (GtkRoot* parent = gtk_widget_get_root(root_); parent && GTK_IS_WINDOW(parent))
        gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(parent));

    GtkWidget* content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_top(content, 16);
    gtk_widget_set_margin_bottom(content, 16);
    gtk_widget_set_margin_start(content, 16);
    gtk_widget_set_margin_end(content, 16);
    gtk_window_set_child(GTK_WINDOW(dialog), content);

    GtkWidget* description = gtk_label_new(
        directory ? I18n::tr("Nome della nuova cartella:").c_str()
                  : I18n::tr("Nome del nuovo file:").c_str());
    gtk_label_set_xalign(GTK_LABEL(description), 0.0f);
    gtk_box_append(GTK_BOX(content), description);

    GtkWidget* entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry),
        directory ? "nome-cartella" : "nome-file.cpp");
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_box_append(GTK_BOX(content), entry);

    GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(content), buttons);

    GtkWidget* cancelButton = gtk_button_new_with_label(I18n::tr("Annulla").c_str());
    GtkWidget* createButton = gtk_button_new_with_label(I18n::tr("Crea").c_str());
    gtk_widget_add_css_class(createButton, "suggested-action");
    gtk_window_set_default_widget(GTK_WINDOW(dialog), createButton);
    gtk_box_append(GTK_BOX(buttons), cancelButton);
    gtk_box_append(GTK_BOX(buttons), createButton);

    struct CreateContext {
        ProjectTree* self;
        GtkWidget* entry;
        bool directory;
    };
    auto* context = new CreateContext{this, entry, directory};
    g_object_set_data_full(G_OBJECT(dialog), "idee-create-context", context,
        +[](gpointer data) { delete static_cast<CreateContext*>(data); });

    g_signal_connect(cancelButton, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        gtk_window_destroy(GTK_WINDOW(data));
    }), dialog);

    g_signal_connect(createButton, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        auto* window = GTK_WINDOW(data);
        auto* context = static_cast<CreateContext*>(
            g_object_get_data(G_OBJECT(window), "idee-create-context"));
        if (!context) return;

        const char* name = gtk_editable_get_text(GTK_EDITABLE(context->entry));
        if (!validChildName(name)) {
            context->self->showError(
                I18n::tr("Nome non valido. Usa un nome semplice, senza percorsi."));
            gtk_widget_grab_focus(context->entry);
            return;
        }

        GFile* root = g_file_new_for_path(context->self->rootDir_.c_str());
        GFile* child = g_file_get_child(root, name);
        GError* error = nullptr;
        bool ok = false;
        if (context->directory) {
            ok = g_file_make_directory(child, nullptr, &error);
        } else {
            GFileOutputStream* stream = g_file_create(
                child, G_FILE_CREATE_NONE, nullptr, &error);
            if (stream) {
                ok = g_output_stream_close(G_OUTPUT_STREAM(stream), nullptr, &error);
                g_object_unref(stream);
            }
        }

        if (ok) {
            gchar* path = g_file_get_path(child);
            const std::string projectRoot = context->self->rootDir_;
            context->self->setRoot(projectRoot);
            if (!context->directory && path && context->self->openCb_)
                context->self->openCb_(path);
            g_free(path);
            gtk_window_destroy(window);
        } else {
            context->self->showError(
                error ? error->message : I18n::tr("Operazione non riuscita"));
        }

        g_clear_error(&error);
        g_object_unref(child);
        g_object_unref(root);
    }), dialog);

    gtk_window_present(GTK_WINDOW(dialog));
    gtk_widget_grab_focus(entry);
}

void ProjectTree::deleteSelected()
{
    if (!list_) return;
    auto* selection = GTK_SINGLE_SELECTION(gtk_list_view_get_model(GTK_LIST_VIEW(list_)));
    // GTK restituisce gpointer (void*): passalo direttamente al cast GTK.
    auto* row = GTK_TREE_LIST_ROW(gtk_single_selection_get_selected_item(selection));
    if (!row) {
        showError(I18n::tr("Seleziona prima un file o una cartella."));
        return;
    }
    auto* info = G_FILE_INFO(gtk_tree_list_row_get_item(row));
    GFile* file = info ? G_FILE(g_file_info_get_attribute_object(info, "standard::file")) : nullptr;
    if (file) g_object_ref(file);
    gchar* name = info ? g_strdup(g_file_info_get_display_name(info)) : g_strdup("");
    g_clear_object(&info);
    if (!file) {
        g_free(name);
        showError(I18n::tr("Impossibile individuare l'elemento selezionato."));
        return;
    }

    GtkAlertDialog* alert = gtk_alert_dialog_new(I18n::tr("Eliminare '%s'?").c_str(), name);
    gtk_alert_dialog_set_detail(alert, I18n::tr("L'eliminazione di una cartella rimuove anche tutto il suo contenuto.").c_str());
    // Le stringhe dei pulsanti restano vive almeno fino alla chiamata set_buttons.
    const std::string cancel = I18n::tr("Annulla");
    const std::string remove = I18n::tr("Elimina");
    const char* stableButtons[] = {cancel.c_str(), remove.c_str(), nullptr};
    gtk_alert_dialog_set_buttons(alert, stableButtons);
    gtk_alert_dialog_set_cancel_button(alert, 0);
    gtk_alert_dialog_set_default_button(alert, 0);
    struct DeleteContext { ProjectTree* self; GFile* file; };
    auto* context = new DeleteContext{this, file};
    gtk_alert_dialog_choose(alert, GTK_WINDOW(gtk_widget_get_root(root_)), nullptr,
        +[](GObject* source, GAsyncResult* result, gpointer data) {
            std::unique_ptr<DeleteContext> context(static_cast<DeleteContext*>(data));
            GError* error = nullptr;
            const int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, &error);
            g_clear_error(&error);
            if (choice == 1) {
                GError* deleteError = nullptr;
                if (removeRecursively(context->file, &deleteError)) {
                    context->self->setRoot(context->self->rootDir_);
                } else {
                    context->self->showError(deleteError ? deleteError->message : I18n::tr("Eliminazione non riuscita"));
                }
                g_clear_error(&deleteError);
            }
            g_object_unref(context->file);
        }, context);
    g_object_unref(alert);
    g_free(name);
}

void ProjectTree::showError(const std::string& message)
{
    GtkAlertDialog* alert = gtk_alert_dialog_new("%s", message.c_str());
    gtk_alert_dialog_show(alert, GTK_WINDOW(gtk_widget_get_root(root_)));
    g_object_unref(alert);
}
