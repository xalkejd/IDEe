#include "ui/FindBar.hpp"
#include "app/I18n.hpp"

namespace {

GtkWidget* smallButton(const char* label, const char* tip)
{
    GtkWidget* b = gtk_button_new_with_label(label);
    gtk_widget_set_tooltip_text(b, tip);
    return b;
}

GtkWidget* toggle(const char* label, const char* tip)
{
    GtkWidget* b = gtk_toggle_button_new_with_label(label);
    gtk_widget_set_tooltip_text(b, tip);
    return b;
}

bool isOn(GtkWidget* t) { return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(t)); }

} // namespace

FindBar::FindBar(Hooks hooks) : hooks_(std::move(hooks))
{
    root_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(root_, "findbar");
    gtk_widget_set_visible(root_, FALSE);

    // Riga 1: cerca
    GtkWidget* row1 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    find_ = gtk_search_entry_new();
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(find_), I18n::tr("Trova").c_str());
    gtk_widget_set_hexpand(find_, TRUE);
    count_ = gtk_label_new("");
    gtk_widget_add_css_class(count_, "count");
    gtk_label_set_xalign(GTK_LABEL(count_), 1.0f);

    GtkWidget* prev  = smallButton("↑", I18n::tr("Risultato precedente (Maiusc+Invio)").c_str());
    GtkWidget* next  = smallButton("↓", I18n::tr("Risultato successivo (Invio)").c_str());
    caseBtn_  = toggle("Aa", I18n::tr("Maiuscole/minuscole").c_str());
    wordBtn_  = toggle("\\b", I18n::tr("Parola intera").c_str());
    regexBtn_ = toggle(".*", I18n::tr("Espressione regolare").c_str());
    GtkWidget* close = smallButton("✕", I18n::tr("Chiudi (Esc)").c_str());

    gtk_box_append(GTK_BOX(row1), find_);
    gtk_box_append(GTK_BOX(row1), count_);
    gtk_box_append(GTK_BOX(row1), prev);
    gtk_box_append(GTK_BOX(row1), next);
    gtk_box_append(GTK_BOX(row1), caseBtn_);
    gtk_box_append(GTK_BOX(row1), wordBtn_);
    gtk_box_append(GTK_BOX(row1), regexBtn_);
    gtk_box_append(GTK_BOX(row1), close);

    // Riga 2: sostituisci
    GtkWidget* row2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    replace_ = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(replace_), I18n::tr("Sostituisci con").c_str());
    gtk_widget_set_hexpand(replace_, TRUE);
    replaceButton_ = smallButton(I18n::tr("Sostituisci").c_str(), I18n::tr("Sostituisci questo risultato (Invio)").c_str());
    replaceAllButton_ = smallButton(I18n::tr("Sostituisci tutto").c_str(), I18n::tr("Sostituisci tutti i risultati").c_str());
    gtk_box_append(GTK_BOX(row2), replace_);
    gtk_box_append(GTK_BOX(row2), replaceButton_);
    gtk_box_append(GTK_BOX(row2), replaceAllButton_);

    gtk_box_append(GTK_BOX(root_), row1);
    gtk_box_append(GTK_BOX(root_), row2);

    g_signal_connect(find_, "search-changed",
        G_CALLBACK(+[](GtkSearchEntry*, gpointer d) { static_cast<FindBar*>(d)->searchChanged(); }), this);
    g_signal_connect(find_, "activate",
        G_CALLBACK(+[](GtkSearchEntry*, gpointer d) { static_cast<FindBar*>(d)->next(false); }), this);
    g_signal_connect(find_, "next-match",
        G_CALLBACK(+[](GtkSearchEntry*, gpointer d) { static_cast<FindBar*>(d)->next(false); }), this);
    g_signal_connect(find_, "previous-match",
        G_CALLBACK(+[](GtkSearchEntry*, gpointer d) { static_cast<FindBar*>(d)->next(true); }), this);
    g_signal_connect(replace_, "activate",
        G_CALLBACK(+[](GtkEntry*, gpointer d) { static_cast<FindBar*>(d)->replaceOne(); }), this);

    auto clicked = [&](GtkWidget* b, void (*fn)(GtkButton*, gpointer)) {
        g_signal_connect(b, "clicked", G_CALLBACK(fn), this);
    };
    clicked(prev,  +[](GtkButton*, gpointer d) { static_cast<FindBar*>(d)->next(true); });
    clicked(next,  +[](GtkButton*, gpointer d) { static_cast<FindBar*>(d)->next(false); });
    clicked(replaceButton_, +[](GtkButton*, gpointer d) { static_cast<FindBar*>(d)->replaceOne(); });
    clicked(replaceAllButton_, +[](GtkButton*, gpointer d) { static_cast<FindBar*>(d)->replaceEverything(); });
    clicked(close, +[](GtkButton*, gpointer d) { static_cast<FindBar*>(d)->hide(); });

    for (GtkWidget* t : {caseBtn_, wordBtn_, regexBtn_})
        g_signal_connect(t, "toggled",
            G_CALLBACK(+[](GtkToggleButton*, gpointer d) { static_cast<FindBar*>(d)->searchChanged(); }), this);

    // Esc chiude la barra da qualsiasi campo
    auto* esc = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(esc, GTK_PHASE_CAPTURE);
    g_signal_connect(esc, "key-pressed",
        G_CALLBACK(+[](GtkEventControllerKey*, guint keyval, guint, GdkModifierType, gpointer d) -> gboolean {
            if (keyval != GDK_KEY_Escape) return FALSE;
            static_cast<FindBar*>(d)->hide();
            return TRUE;
        }), this);
    gtk_widget_add_controller(root_, esc);

    // Maiusc+Invio nel campo Trova: risultato precedente
    auto* shiftEnter = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(shiftEnter, GTK_PHASE_CAPTURE);
    g_signal_connect(shiftEnter, "key-pressed",
        G_CALLBACK(+[](GtkEventControllerKey*, guint keyval, guint, GdkModifierType state, gpointer d) -> gboolean {
            if ((keyval != GDK_KEY_Return && keyval != GDK_KEY_KP_Enter) || !(state & GDK_SHIFT_MASK))
                return FALSE;
            static_cast<FindBar*>(d)->next(true);
            return TRUE;
        }), this);
    gtk_widget_add_controller(find_, shiftEnter);

    g_object_ref_sink(root_);
}

FindBar::~FindBar() { g_object_unref(root_); }

bool FindBar::visible() const { return gtk_widget_get_visible(root_); }

std::string FindBar::text() const { return gtk_editable_get_text(GTK_EDITABLE(find_)); }
std::string FindBar::replacement() const { return gtk_editable_get_text(GTK_EDITABLE(replace_)); }

void FindBar::applyTo(Editor* ed) const
{
    ed->searchSet(text(), isOn(caseBtn_), isOn(regexBtn_), isOn(wordBtn_));
}

void FindBar::show(const std::string& prefill)
{
    gtk_widget_set_visible(root_, TRUE);
    if (!prefill.empty() && prefill.find('\n') == std::string::npos)
        gtk_editable_set_text(GTK_EDITABLE(find_), prefill.c_str());

    gtk_widget_grab_focus(find_);
    gtk_editable_select_region(GTK_EDITABLE(find_), 0, -1);
    searchChanged();
}

void FindBar::hide()
{
    gtk_widget_set_visible(root_, FALSE);
    if (hooks_.closed) hooks_.closed();
}

void FindBar::reapply()
{
    if (!visible()) return;
    if (Editor* ed = hooks_.current()) {
        applyTo(ed);
        updateStatus();
    }
}

void FindBar::searchChanged()
{
    Editor* ed = hooks_.current();
    if (!ed) return;
    applyTo(ed);
    // Avoid a full-file scan on every keystroke for large virtual documents.
    // In that mode the search starts when the user presses Enter/Next.
    if (!text().empty() && !ed->isVirtualized()) ed->searchNext(false, true);
    updateStatus();
}

void FindBar::next(bool backward)
{
    if (Editor* ed = hooks_.current()) {
        ed->searchNext(backward);
        updateStatus();
    }
}

void FindBar::replaceOne()
{
    if (Editor* ed = hooks_.current()) {
        applyTo(ed);
        ed->replaceCurrent(replacement());
        updateStatus();
    }
}

void FindBar::replaceEverything()
{
    Editor* ed = hooks_.current();
    if (!ed || text().empty()) return;

    applyTo(ed);
    if (ed->searchHasError()) { updateStatus(); return; }
    const int n = ed->replaceAll(replacement());
    gtk_label_set_text(GTK_LABEL(count_),
                       (std::to_string(n) + " " + I18n::tr(n == 1 ? "sostituzione" : "sostituzioni")).c_str());
}

void FindBar::updateStatus()
{
    Editor* ed = hooks_.current();
    if (!ed || !visible()) return;

    const bool empty = text().empty();
    const bool canReplace = true; // il documento virtuale supporta replace e replace-all su disco
    gtk_widget_set_sensitive(replace_, canReplace);
    gtk_widget_set_sensitive(replaceButton_, canReplace);
    gtk_widget_set_sensitive(replaceAllButton_, canReplace);
    int pos = 0, total = 0;
    ed->searchStatus(pos, total);

    std::string msg;
    bool bad = false;
    if (empty)                        msg = "";
    else if (ed->searchHasError())    {
        msg = ed->isVirtualized()
            ? I18n::tr("Regex non supportate nei file virtuali")
            : I18n::tr("Espressione non valida");
        bad = true;
    }
    else if (total < 0)               msg = ed->isVirtualized()
        ? I18n::tr("Ricerca nell'intero documento") : "…";
    else if (total == 0)              { msg = I18n::tr("Nessun risultato"); bad = true; }
    else if (ed->isVirtualized() && total > 0)
        msg = std::to_string(total) + " " + I18n::tr("risultati nella pagina corrente");
    else if (pos > 0)                 msg = std::to_string(pos) + (I18n::isEnglish() ? " of " : " di ") + std::to_string(total);
    else                              msg = std::to_string(total) + " " + I18n::tr(total == 1 ? "risultato" : "risultati");

    gtk_label_set_text(GTK_LABEL(count_), msg.c_str());
    if (bad) gtk_widget_add_css_class(find_, "error");
    else     gtk_widget_remove_css_class(find_, "error");
}
