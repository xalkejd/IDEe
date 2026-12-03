#include "ui/OutlinePanel.hpp"
#include "app/I18n.hpp"

#include <algorithm>
#include <cstdlib>
#include <string>

namespace {

// Ogni riga del modello è un GtkStringObject che contiene l'indice del simbolo.
GListModel* makeLevel(const OutlinePanel& panel, const std::vector<Structure::Symbol>& syms, int parent)
{
    (void)panel;
    GListStore* store = g_list_store_new(GTK_TYPE_STRING_OBJECT);
    for (size_t i = 0; i < syms.size(); ++i) {
        if (syms[i].parent != parent) continue;
        GtkStringObject* o = gtk_string_object_new(std::to_string(i).c_str());
        g_list_store_append(store, o);
        g_object_unref(o);
    }
    return G_LIST_MODEL(store);
}

const char* badge(Structure::SymbolKind kind)
{
    using K = Structure::SymbolKind;
    switch (kind) {
    case K::Class: case K::Interface: return "C";
    case K::Struct: case K::Union: return "S";
    case K::Enum: return "E";
    case K::Namespace: return "N";
    case K::Method: return "m";
    case K::Function: return "f";
    default: return "?";
    }
}

const char* cssKind(Structure::SymbolKind kind)
{
    using K = Structure::SymbolKind;
    switch (kind) {
    case K::Class: case K::Interface: return "class";
    case K::Struct: case K::Union: return "struct";
    case K::Enum: return "enum";
    case K::Namespace: return "namespace";
    case K::Method: return "method";
    case K::Function: return "function";
    default: return "function";
    }
}

void setup(GtkSignalListItemFactory*, GObject* obj, gpointer)
{
    auto* item = GTK_LIST_ITEM(obj);
    GtkWidget* expander = gtk_tree_expander_new();
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* b = gtk_label_new("");
    gtk_widget_add_css_class(b, "sym-badge");
    GtkWidget* name = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(name), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
    gtk_box_append(GTK_BOX(box), b);
    gtk_box_append(GTK_BOX(box), name);
    gtk_tree_expander_set_child(GTK_TREE_EXPANDER(expander), box);
    gtk_list_item_set_child(item, expander);
}

void bind(GtkSignalListItemFactory*, GObject* obj, gpointer data)
{
    auto* self = static_cast<OutlinePanel*>(data);
    auto* item = GTK_LIST_ITEM(obj);
    auto* row  = GTK_TREE_LIST_ROW(gtk_list_item_get_item(item));
    auto* expander = GTK_TREE_EXPANDER(gtk_list_item_get_child(item));
    gtk_tree_expander_set_list_row(expander, row);

    gpointer so = gtk_tree_list_row_get_item(row);   // nuovo riferimento
    if (!so) return;
    if (const auto* sym = self->symbolOf(so)) {
        GtkWidget* box   = gtk_tree_expander_get_child(expander);
        GtkWidget* badgeW = gtk_widget_get_first_child(box);
        GtkWidget* name  = gtk_widget_get_last_child(box);
        gtk_label_set_text(GTK_LABEL(badgeW), badge(sym->kind));
        for (const char* k : {"sym-class", "sym-struct", "sym-enum", "sym-namespace", "sym-method", "sym-function"})
            gtk_widget_remove_css_class(badgeW, k);
        const std::string css = std::string("sym-") + cssKind(sym->kind);
        gtk_widget_add_css_class(badgeW, css.c_str());
        gtk_label_set_text(GTK_LABEL(name), sym->name.c_str());
        gtk_widget_set_tooltip_text(name, (sym->name + "  (" + I18n::tr("riga") + " " + std::to_string(sym->line) + ")").c_str());
    }
    g_object_unref(so);
}

GListModel* createChildren(gpointer item, gpointer data)
{
    return static_cast<const OutlinePanel*>(data)->childrenOf(item);
}

} // namespace

const Structure::Symbol* OutlinePanel::symbolOf(gpointer item) const
{
    const char* s = gtk_string_object_get_string(GTK_STRING_OBJECT(item));
    const size_t i = s ? static_cast<size_t>(std::atoi(s)) : symbols_.size();
    return i < symbols_.size() ? &symbols_[i] : nullptr;
}

GListModel* OutlinePanel::childrenOf(gpointer item) const
{
    const char* s = gtk_string_object_get_string(GTK_STRING_OBJECT(item));
    const int idx = s ? std::atoi(s) : -1;
    GListModel* m = makeLevel(*this, symbols_, idx);
    if (g_list_model_get_n_items(m) == 0) { g_object_unref(m); return nullptr; }
    return m;
}

OutlinePanel::OutlinePanel()
{
    root_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(root_, "sidebar");

    GtkWidget* title = gtk_label_new(I18n::tr("Struttura").c_str());
    gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
    gtk_widget_add_css_class(title, "panel-title");
    gtk_box_append(GTK_BOX(root_), title);

    scroll_ = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(scroll_, TRUE);
    gtk_box_append(GTK_BOX(root_), scroll_);

    hint_ = gtk_label_new(I18n::tr("Nessuna funzione o classe").c_str());
    gtk_widget_set_opacity(hint_, 0.6);
    gtk_widget_set_valign(hint_, GTK_ALIGN_START);
    gtk_widget_set_margin_top(hint_, 16);
    g_object_ref_sink(hint_);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll_), hint_);

    g_object_ref_sink(root_);
}

OutlinePanel::~OutlinePanel()
{
    g_object_unref(hint_);
    g_object_unref(root_);
}

void OutlinePanel::setSymbols(const std::vector<Structure::Symbol>& symbols)
{
    auto same = [](const Structure::Symbol& a, const Structure::Symbol& b) {
        return a.name == b.name && a.kind == b.kind && a.line == b.line && a.parent == b.parent;
    };
    if (symbols.size() == symbols_.size() && (list_ || symbols.empty()) &&
        std::equal(symbols.begin(), symbols.end(), symbols_.begin(), same))
        return;                       // nulla di cambiato: si tiene lo scorrimento attuale
    symbols_ = symbols;
    if (symbols_.empty()) {
        list_ = nullptr;
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll_), hint_);
        return;
    }

    GtkTreeListModel* tree = gtk_tree_list_model_new(makeLevel(*this, symbols_, -1), FALSE, TRUE,
                                                     createChildren, this, nullptr);
    GtkSingleSelection* sel = gtk_single_selection_new(G_LIST_MODEL(tree));
    gtk_single_selection_set_autoselect(sel, FALSE);
    gtk_single_selection_set_can_unselect(sel, TRUE);

    GtkListItemFactory* factory = gtk_signal_list_item_factory_new();
    g_signal_connect(factory, "setup", G_CALLBACK(setup), nullptr);
    g_signal_connect(factory, "bind",  G_CALLBACK(bind),  this);

    list_ = gtk_list_view_new(GTK_SELECTION_MODEL(sel), factory);
    gtk_list_view_set_single_click_activate(GTK_LIST_VIEW(list_), TRUE);
    g_signal_connect(list_, "activate",
        G_CALLBACK(+[](GtkListView*, guint pos, gpointer d) {
            static_cast<OutlinePanel*>(d)->activated(pos);
        }), this);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll_), list_);
}

void OutlinePanel::activated(guint position)
{
    auto* sel  = GTK_SINGLE_SELECTION(gtk_list_view_get_model(GTK_LIST_VIEW(list_)));
    auto* tree = GTK_TREE_LIST_MODEL(gtk_single_selection_get_model(sel));
    GtkTreeListRow* row = gtk_tree_list_model_get_row(tree, position);
    if (!row) return;
    if (gpointer so = gtk_tree_list_row_get_item(row)) {
        if (const auto* sym = symbolOf(so)) if (jumpCb_) jumpCb_(sym->line);
        g_object_unref(so);
    }
    g_object_unref(row);
}
