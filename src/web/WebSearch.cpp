#include "web/WebSearch.hpp"
#include "app/I18n.hpp"

#include <cstring>
#include <string>

namespace {

struct Engine { const char* name; const char* url; };

// %s viene sostituito dal testo cercato
constexpr Engine kEngines[] = {
    {"Google",         "https://www.google.com/search?q=%s"},
    {"DuckDuckGo",     "https://duckduckgo.com/?q=%s"},
    {"Bing",           "https://www.bing.com/search?q=%s"},
    {"Brave Search",   "https://search.brave.com/search?q=%s"},
    {"Ecosia",         "https://www.ecosia.org/search?q=%s"},
    {"Startpage",      "https://www.startpage.com/do/search?q=%s"},
    {"Qwant",          "https://www.qwant.com/?q=%s"},
    {"Yahoo",          "https://search.yahoo.com/search?p=%s"},
    {"Yandex",         "https://yandex.com/search/?text=%s"},
    {"Wikipedia",      "https://it.wikipedia.org/w/index.php?search=%s"},
    {"Stack Overflow", "https://stackoverflow.com/search?q=%s"},
    {"GitHub",         "https://github.com/search?q=%s"},
};
constexpr guint kCount       = sizeof(kEngines) / sizeof(kEngines[0]);
constexpr guint kCustomIndex = kCount;   // ultima voce: etichetta tradotta "Personalizzato…"

std::string trim(std::string s)
{
    const char* ws = " \t\r\n";
    s.erase(0, s.find_first_not_of(ws) == std::string::npos ? s.size() : s.find_first_not_of(ws));
    s.erase(s.find_last_not_of(ws) == std::string::npos ? 0 : s.find_last_not_of(ws) + 1);
    return s;
}

} // namespace

WebSearch::WebSearch()
{
    // Pulsante: lente + "www"
    GtkWidget* content = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_append(GTK_BOX(content), gtk_image_new_from_icon_name("system-search-symbolic"));
    gtk_box_append(GTK_BOX(content), gtk_label_new("www"));

    button_ = gtk_menu_button_new();
    gtk_menu_button_set_child(GTK_MENU_BUTTON(button_), content);
    gtk_widget_set_tooltip_text(button_, I18n::tr("Cerca sul web (Ctrl+K)").c_str());
    gtk_widget_add_css_class(button_, "search-btn");

    // Riquadro con motore + campo di ricerca
    popover_ = gtk_popover_new();
    gtk_widget_add_css_class(popover_, "search-pop");
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(button_), popover_);

    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(box, 10);
    gtk_widget_set_margin_end(box, 10);
    gtk_widget_set_margin_top(box, 10);
    gtk_widget_set_margin_bottom(box, 10);
    gtk_widget_set_size_request(box, 380, -1);

    GtkWidget* caption = gtk_label_new(I18n::tr("Cerca sul web con:").c_str());
    gtk_label_set_xalign(GTK_LABEL(caption), 0.0f);
    gtk_box_append(GTK_BOX(box), caption);

    const char* names[kCount + 2] = {};
    for (guint i = 0; i < kCount; ++i) names[i] = kEngines[i].name;
    const std::string customDisplayName = I18n::tr("Personalizzato…");
    names[kCustomIndex] = customDisplayName.c_str();
    GtkStringList* list = gtk_string_list_new(names);
    dropdown_ = gtk_drop_down_new(G_LIST_MODEL(list), nullptr);
    gtk_box_append(GTK_BOX(box), dropdown_);

    custom_ = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(custom_), I18n::tr("https://esempio.it/cerca?q=%s").c_str());
    gtk_widget_set_visible(custom_, FALSE);
    gtk_box_append(GTK_BOX(box), custom_);

    GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    entry_ = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry_), I18n::tr("Scrivi cosa cercare o un indirizzo web").c_str());
    gtk_widget_set_hexpand(entry_, TRUE);
    GtkWidget* go = gtk_button_new_with_label(I18n::tr("Cerca").c_str());
    gtk_widget_add_css_class(go, "suggested-action");
    gtk_box_append(GTK_BOX(row), entry_);
    gtk_box_append(GTK_BOX(row), go);
    gtk_box_append(GTK_BOX(box), row);

    status_ = gtk_label_new("");
    gtk_widget_add_css_class(status_, "search-status");
    gtk_label_set_xalign(GTK_LABEL(status_), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(status_), TRUE);
    gtk_widget_set_visible(status_, FALSE);
    gtk_box_append(GTK_BOX(box), status_);

    gtk_popover_set_child(GTK_POPOVER(popover_), box);

    g_signal_connect(entry_, "activate",
        G_CALLBACK(+[](GtkEntry*, gpointer d) { static_cast<WebSearch*>(d)->submit(); }), this);
    g_signal_connect(go, "clicked",
        G_CALLBACK(+[](GtkButton*, gpointer d) { static_cast<WebSearch*>(d)->submit(); }), this);
    g_signal_connect(dropdown_, "notify::selected",
        G_CALLBACK(+[](GObject*, GParamSpec*, gpointer d) { static_cast<WebSearch*>(d)->engineChanged(); }),
        this);
    g_signal_connect(custom_, "changed",
        G_CALLBACK(+[](GtkEditable*, gpointer d) {
            auto* self = static_cast<WebSearch*>(d);
            if (self->changedCb_) self->changedCb_();
        }), this);

    g_object_ref_sink(button_);
}

WebSearch::~WebSearch()
{
    g_object_unref(button_);
}

std::string WebSearch::engine() const
{
    const guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(dropdown_));
    return i < kCount ? kEngines[i].name : "Personalizzato";
}

void WebSearch::setEngine(const std::string& name)
{
    guint idx = 0;                                   // predefinito: Google
    if (name == "Personalizzato" || name == "Custom") idx = kCustomIndex;
    for (guint i = 0; i < kCount; ++i)
        if (name == kEngines[i].name) idx = i;
    gtk_drop_down_set_selected(GTK_DROP_DOWN(dropdown_), idx);
}

void WebSearch::setCustomTemplate(const std::string& url)
{
    gtk_editable_set_text(GTK_EDITABLE(custom_), url.c_str());
}

std::string WebSearch::customTemplate() const
{
    return gtk_editable_get_text(GTK_EDITABLE(custom_));
}

void WebSearch::engineChanged()
{
    const bool isCustom = gtk_drop_down_get_selected(GTK_DROP_DOWN(dropdown_)) == kCustomIndex;
    gtk_widget_set_visible(custom_, isCustom);
    gtk_widget_set_visible(status_, FALSE);
    if (changedCb_) changedCb_();
}

void WebSearch::open(const std::string& text)
{
    if (!text.empty()) gtk_editable_set_text(GTK_EDITABLE(entry_), text.c_str());
    gtk_widget_set_visible(status_, FALSE);
    gtk_menu_button_popup(GTK_MENU_BUTTON(button_));
    gtk_widget_grab_focus(entry_);
    gtk_editable_select_region(GTK_EDITABLE(entry_), 0, -1);
}

void WebSearch::submit()
{
    const std::string text = trim(gtk_editable_get_text(GTK_EDITABLE(entry_)));
    if (text.empty()) return;

    std::string url;
    const bool looksLikeUrl = text.find(' ') == std::string::npos &&
        (text.rfind("http://", 0) == 0 || text.rfind("https://", 0) == 0 || text.rfind("www.", 0) == 0);

    if (looksLikeUrl) {
        // "www" davanti a un indirizzo: si apre direttamente
        url = text.rfind("www.", 0) == 0 ? "https://" + text : text;
    } else {
        const guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(dropdown_));
        std::string tmpl = i < kCount ? kEngines[i].url : trim(customTemplate());

        const size_t pos = tmpl.find("%s");
        if (pos == std::string::npos) {
            gtk_label_set_text(GTK_LABEL(status_), I18n::tr("L'indirizzo personalizzato deve contenere %s nel punto dove va il testo cercato.").c_str());
            gtk_widget_set_visible(status_, TRUE);
            return;
        }
        gchar* escaped = g_uri_escape_string(text.c_str(), nullptr, FALSE);
        url = tmpl.replace(pos, 2, escaped);
        g_free(escaped);
    }

    GError* err = nullptr;
    if (!g_app_info_launch_default_for_uri(url.c_str(), nullptr, &err)) {
        gtk_label_set_text(GTK_LABEL(status_),
                           (I18n::tr("Impossibile aprire il browser: ") +
                            (err ? err->message : I18n::tr("errore sconosciuto"))).c_str());
        gtk_widget_set_visible(status_, TRUE);
        g_clear_error(&err);
        return;
    }
    if (searchCb_) searchCb_(text, looksLikeUrl ? std::string("indirizzo") : engine());
    gtk_widget_set_visible(status_, FALSE);
    gtk_popover_popdown(GTK_POPOVER(popover_));
}
