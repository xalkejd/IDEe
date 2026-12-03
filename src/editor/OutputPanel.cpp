#include "editor/OutputPanel.hpp"
#include "app/I18n.hpp"

#include <regex>
#include <sstream>

bool OutputPanel::parseLocation(const std::string& line, Location& out)
{
    // gcc / g++ / javac:  percorso:riga[:colonna]:
    static const std::regex gcc(R"RX(^\s*((?:[A-Za-z]:)?[^\s:()"]+):(\d+)(?::(\d+))?:)RX");
    // Python:  File "percorso", line N
    static const std::regex py(R"RX(File "([^"]+)", line (\d+))RX");

    std::smatch m;
    if (std::regex_search(line, m, py)) {
        out.path  = m[1];
        out.line  = std::stoi(m[2]);
        out.col   = 1;
        out.begin = static_cast<size_t>(m.position(0));
        out.end   = out.begin + static_cast<size_t>(m.length(0));
        return true;
    }
    if (std::regex_search(line, m, gcc)) {
        out.path  = m[1];
        out.line  = std::stoi(m[2]);
        out.col   = m[3].matched ? std::stoi(m[3]) : 1;
        out.begin = static_cast<size_t>(m.position(1));
        out.end   = static_cast<size_t>(m.position(0)) + static_cast<size_t>(m.length(0)) - 1;
        return true;
    }
    return false;
}

OutputPanel::OutputPanel()
{
    root_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    title_ = gtk_label_new(I18n::tr("Esegui").c_str());
    gtk_label_set_xalign(GTK_LABEL(title_), 0.0f);
    gtk_widget_add_css_class(title_, "panel-title");
    gtk_box_append(GTK_BOX(root_), title_);

    view_ = gtk_text_view_new();
    gtk_widget_add_css_class(view_, "output");
    auto* tv = GTK_TEXT_VIEW(view_);
    gtk_text_view_set_editable(tv, FALSE);
    gtk_text_view_set_cursor_visible(tv, FALSE);
    gtk_text_view_set_monospace(tv, TRUE);
    // In output continuo, il wrapping di righe molto lunghe può diventare costoso.
    // La barra orizzontale permette di leggere il resto senza ricalcolare migliaia
    // di righe spezzate ad ogni aggiornamento.
    gtk_text_view_set_wrap_mode(tv, GTK_WRAP_NONE);
    gtk_text_view_set_left_margin(tv, 8);
    gtk_text_view_set_top_margin(tv, 4);

    buffer_   = gtk_text_view_get_buffer(tv);
    errorTag_ = gtk_text_buffer_create_tag(buffer_, "error", "foreground", "#FF6B68", nullptr);
    linkTag_  = gtk_text_buffer_create_tag(buffer_, "link", "foreground", "#589DF6",
                                           "underline", PANGO_UNDERLINE_SINGLE, nullptr);

    GtkTextIter end;
    gtk_text_buffer_get_end_iter(buffer_, &end);
    endMark_ = gtk_text_buffer_create_mark(buffer_, "end", &end, FALSE);

    scroll_ = gtk_scrolled_window_new();
    gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(scroll_), FALSE);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll_), GTK_POLICY_AUTOMATIC, GTK_POLICY_ALWAYS);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll_), view_);
    gtk_widget_set_vexpand(scroll_, TRUE);
    gtk_box_append(GTK_BOX(root_), scroll_);
    gtk_widget_set_size_request(root_, -1, 155);

    GtkWidget* inputRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_margin_start(inputRow, 6);
    gtk_widget_set_margin_end(inputRow, 6);
    gtk_widget_set_margin_top(inputRow, 4);
    gtk_widget_set_margin_bottom(inputRow, 4);
    GtkWidget* inputLabel = gtk_label_new(I18n::tr("Input").c_str());
    gtk_widget_add_css_class(inputLabel, "input-label");
    gtk_widget_set_tooltip_text(inputLabel,
        I18n::tr("Testo inviato allo standard input del programma").c_str());
    inputEntry_ = gtk_entry_new();
    gtk_widget_set_hexpand(inputEntry_, TRUE);
    gtk_entry_set_placeholder_text(GTK_ENTRY(inputEntry_),
        I18n::tr("Scrivi i dati per il programma e premi Invio…").c_str());
    sendButton_ = gtk_button_new_with_label(I18n::tr("Invia").c_str());
    eofButton_ = gtk_button_new_with_label("EOF");
    gtk_box_append(GTK_BOX(inputRow), inputLabel);
    gtk_box_append(GTK_BOX(inputRow), inputEntry_);
    gtk_box_append(GTK_BOX(inputRow), sendButton_);
    gtk_box_append(GTK_BOX(inputRow), eofButton_);
    gtk_box_append(GTK_BOX(root_), inputRow);
    setInputEnabled(false);

    g_signal_connect(inputEntry_, "activate", G_CALLBACK(+[](GtkEntry*, gpointer data) {
        static_cast<OutputPanel*>(data)->sendInputLine();
    }), this);
    g_signal_connect(sendButton_, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<OutputPanel*>(data)->sendInputLine();
    }), this);
    g_signal_connect(eofButton_, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        auto* self = static_cast<OutputPanel*>(data);
        if (self->closeInputCb_) self->closeInputCb_();
        self->setInputEnabled(false);
    }), this);

    auto* click = gtk_gesture_click_new();
    g_signal_connect(click, "released",
        G_CALLBACK(+[](GtkGestureClick*, gint n, gdouble x, gdouble y, gpointer d) {
            if (n == 1) static_cast<OutputPanel*>(d)->clicked(x, y);
        }), this);
    gtk_widget_add_controller(view_, GTK_EVENT_CONTROLLER(click));

    auto* motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "motion",
        G_CALLBACK(+[](GtkEventControllerMotion*, gdouble x, gdouble y, gpointer d) {
            static_cast<OutputPanel*>(d)->hover(x, y);
        }), this);
    gtk_widget_add_controller(view_, motion);

    g_object_ref_sink(root_);
}

OutputPanel::~OutputPanel() { g_object_unref(root_); }

void OutputPanel::setTitle(const std::string& title)
{
    gtk_label_set_text(GTK_LABEL(title_), title.c_str());
}

void OutputPanel::setInputEnabled(bool enabled)
{
    if (inputEntry_) gtk_widget_set_sensitive(inputEntry_, enabled);
    if (sendButton_) gtk_widget_set_sensitive(sendButton_, enabled);
    if (eofButton_) gtk_widget_set_sensitive(eofButton_, enabled);
    // Quando parte uno step interattivo il focus passa subito al campo input:
    // l'utente può digitare senza dover indovinare dove cliccare.
    if (inputEntry_) {
        gtk_entry_set_placeholder_text(GTK_ENTRY(inputEntry_), enabled
            ? I18n::tr("Programma in esecuzione: scrivi qui e premi Invio…").c_str()
            : I18n::tr("Input disponibile durante l'esecuzione").c_str());
    }
    if (enabled && inputEntry_) gtk_widget_grab_focus(inputEntry_);
}

void OutputPanel::sendInputLine()
{
    if (!inputEntry_ || !gtk_widget_get_sensitive(inputEntry_) || !inputCb_) return;
    const char* value = gtk_editable_get_text(GTK_EDITABLE(inputEntry_));
    std::string line = value ? value : "";
    // Mostra nella console ciò che è stato inviato, come in un terminale.
    append("» " + line + "\n", false);
    line.push_back('\n');
    inputCb_(line);
    gtk_editable_set_text(GTK_EDITABLE(inputEntry_), "");
    gtk_widget_grab_focus(inputEntry_);
}

void OutputPanel::append(const std::string& text, bool isError)
{
    GtkAdjustment* adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll_));
    const double oldValue = gtk_adjustment_get_value(adjustment);
    const double oldUpper = gtk_adjustment_get_upper(adjustment);
    const double pageSize = gtk_adjustment_get_page_size(adjustment);
    const bool followOutput = oldValue >= oldUpper - pageSize - 5.0;

    // L'output dei processi può contenere byte non UTF-8
    gchar* valid = g_utf8_make_valid(text.c_str(), static_cast<gssize>(text.size()));

    GtkTextIter end;
    gtk_text_buffer_get_end_iter(buffer_, &end);
    const int startOffset = gtk_text_iter_get_offset(&end);

    if (isError)
        gtk_text_buffer_insert_with_tags(buffer_, &end, valid, -1, errorTag_, nullptr);
    else
        gtk_text_buffer_insert(buffer_, &end, valid, -1);

    // Evidenzia le posizioni nel codice
    // Le regex per i collegamenti a file/riga sono utili sugli errori del
    // compilatore, ma inutili e costose su output stdout continuo (es. while True).
    if (isError) {
        const std::string s = valid;
        std::istringstream in(s);
        std::string line;
        size_t lineByte = 0;
        unsigned int checkedLines = 0;
        while (std::getline(in, line) && checkedLines < 25) {
            Location loc;
            if (parseLocation(line, loc)) {
                const int b = startOffset + static_cast<int>(
                    g_utf8_pointer_to_offset(valid, valid + lineByte + loc.begin));
                const int e = startOffset + static_cast<int>(
                    g_utf8_pointer_to_offset(valid, valid + lineByte + loc.end));
                GtkTextIter ib, ie;
                gtk_text_buffer_get_iter_at_offset(buffer_, &ib, b);
                gtk_text_buffer_get_iter_at_offset(buffer_, &ie, e);
                gtk_text_buffer_apply_tag(buffer_, linkTag_, &ib, &ie);
            }
            lineByte += line.size() + 1;
            ++checkedLines;
        }
    }
    g_free(valid);

    // Console limitata: mantiene la coda recente evitando crescita illimitata.
    constexpr int kMaxOutputCharacters = 40000;
    constexpr int kRetainedOutputCharacters = 30000;
    const int charCount = gtk_text_buffer_get_char_count(buffer_);
    if (charCount > kMaxOutputCharacters) {
        GtkTextIter first, cut;
        gtk_text_buffer_get_start_iter(buffer_, &first);
        gtk_text_buffer_get_iter_at_offset(buffer_, &cut,
            charCount - kRetainedOutputCharacters);
        if (!gtk_text_iter_ends_line(&cut)) gtk_text_iter_forward_to_line_end(&cut);
        if (!gtk_text_iter_is_end(&cut)) gtk_text_iter_forward_char(&cut);
        gtk_text_buffer_delete(buffer_, &first, &cut);
    }

    gtk_text_buffer_get_end_iter(buffer_, &end);
    gtk_text_buffer_move_mark(buffer_, endMark_, &end);
    if (followOutput)
        gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(view_), endMark_, 0.0, FALSE, 0.0, 0.0);
}

void OutputPanel::clear()
{
    gtk_text_buffer_set_text(buffer_, "", 0);
}

bool OutputPanel::linkAt(double x, double y, GtkTextIter* iter) const
{
    int bx = 0, by = 0;
    gtk_text_view_window_to_buffer_coords(GTK_TEXT_VIEW(view_), GTK_TEXT_WINDOW_WIDGET,
                                          static_cast<int>(x), static_cast<int>(y), &bx, &by);
    if (!gtk_text_view_get_iter_at_location(GTK_TEXT_VIEW(view_), iter, bx, by))
        return false;
    return gtk_text_iter_has_tag(iter, linkTag_);
}

void OutputPanel::hover(double x, double y)
{
    GtkTextIter it;
    gtk_widget_set_cursor_from_name(view_, linkAt(x, y, &it) ? "pointer" : "text");
}

void OutputPanel::clicked(double x, double y)
{
    if (!clickCb_ || gtk_text_buffer_get_has_selection(buffer_)) return;

    GtkTextIter it;
    if (!linkAt(x, y, &it)) return;

    GtkTextIter ls = it, le = it;
    gtk_text_iter_set_line_offset(&ls, 0);
    if (!gtk_text_iter_ends_line(&le)) gtk_text_iter_forward_to_line_end(&le);

    gchar* t = gtk_text_buffer_get_text(buffer_, &ls, &le, FALSE);
    Location loc;
    if (parseLocation(t ? t : "", loc))
        clickCb_(loc);
    g_free(t);
}
