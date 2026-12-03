#include "ui/HistoryDialog.hpp"

#include "app/ActivityLog.hpp"
#include "app/I18n.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

namespace {

struct State
{
    std::function<void(const std::string&)> open;
    std::vector<std::string>                 words;     // parole cercate (minuscole)
    std::vector<ActivityEntry>               items;     // dalla più recente
    GtkWidget*                               window = nullptr;
    GtkWidget*                               list   = nullptr;
    GtkWidget*                               count  = nullptr;
};

std::string lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// Giorno locale come numero (per raggruppare)
int dayKey(std::time_t t)
{
    GDateTime* dt = g_date_time_new_from_unix_local(t);
    const gint64 local = g_date_time_to_unix(dt) +
                         g_date_time_get_utc_offset(dt) / G_TIME_SPAN_SECOND;
    g_date_time_unref(dt);
    return static_cast<int>(local / 86400);
}

std::string dayLabel(std::time_t t)
{
    static const char* kDaysIt[] = {"", "lunedì", "martedì", "mercoledì", "giovedì",
                                    "venerdì", "sabato", "domenica"};
    static const char* kDaysEn[] = {"", "Monday", "Tuesday", "Wednesday", "Thursday",
                                    "Friday", "Saturday", "Sunday"};
    static const char* kMonthsIt[] = {"", "gennaio", "febbraio", "marzo", "aprile", "maggio", "giugno",
                                      "luglio", "agosto", "settembre", "ottobre", "novembre", "dicembre"};
    static const char* kMonthsEn[] = {"", "January", "February", "March", "April", "May", "June",
                                      "July", "August", "September", "October", "November", "December"};
    const char* const* kDays = I18n::isEnglish() ? kDaysEn : kDaysIt;
    const char* const* kMonths = I18n::isEnglish() ? kMonthsEn : kMonthsIt;

    const int today = dayKey(std::time(nullptr));
    const int key   = dayKey(t);
    if (key == today)     return I18n::tr("Oggi");
    if (key == today - 1) return I18n::tr("Ieri");

    GDateTime* dt = g_date_time_new_from_unix_local(t);
    const std::string s = std::string(kDays[g_date_time_get_day_of_week(dt)]) + " " +
                          std::to_string(g_date_time_get_day_of_month(dt)) + " " +
                          kMonths[g_date_time_get_month(dt)] + " " +
                          std::to_string(g_date_time_get_year(dt));
    g_date_time_unref(dt);
    return s;
}

std::string timeText(std::time_t t)
{
    GDateTime* dt = g_date_time_new_from_unix_local(t);
    gchar* f = g_date_time_format(dt, "%H:%M");
    std::string s = f;
    g_free(f);
    g_date_time_unref(dt);
    return s;
}

// Testo in cui si cerca: tipo, dettaglio, file e data (gg/mm/aaaa)
std::string haystack(const ActivityEntry& e)
{
    GDateTime* dt = g_date_time_new_from_unix_local(e.when);
    gchar* d = g_date_time_format(dt, "%d/%m/%Y %H:%M");
    std::string s = I18n::tr(activityKindKey(e.kind)) + " " + e.detail + " " + e.info + " " + e.path + " " + d + " " + dayLabel(e.when);
    g_free(d);
    g_date_time_unref(dt);
    return lower(s);
}

GtkWidget* makeLabel(const std::string& text, const char* css, float xalign = 0.0f)
{
    GtkWidget* l = gtk_label_new(text.c_str());
    gtk_widget_add_css_class(l, css);
    gtk_label_set_xalign(GTK_LABEL(l), xalign);
    return l;
}

void fillRows(State* st)
{
    while (GtkWidget* c = gtk_widget_get_first_child(st->list))
        gtk_list_box_remove(GTK_LIST_BOX(st->list), c);

    st->items.assign(ActivityLog::instance().entries().rbegin(), ActivityLog::instance().entries().rend());

    for (size_t i = 0; i < st->items.size(); ++i) {
        const ActivityEntry& e = st->items[i];

        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
        gtk_widget_set_margin_start(box, 12);
        gtk_widget_set_margin_end(box, 12);
        gtk_widget_set_margin_top(box, 4);
        gtk_widget_set_margin_bottom(box, 4);

        GtkWidget* when = makeLabel(timeText(e.when), "hist-time");
        gtk_label_set_width_chars(GTK_LABEL(when), 5);
        GtkWidget* kind = makeLabel(I18n::tr(activityKindKey(e.kind)), "hist-kind");
        gtk_label_set_width_chars(GTK_LABEL(kind), 12);
        const std::string detailText = (e.detail == "IDEe avviato" || e.detail == "Senza titolo")
            ? I18n::tr(e.detail) : e.detail;
        GtkWidget* detail = makeLabel(detailText, "hist-detail");
        gtk_label_set_ellipsize(GTK_LABEL(detail), PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_set_hexpand(detail, TRUE);
        if (!e.path.empty()) gtk_widget_set_tooltip_text(detail, e.path.c_str());

        gtk_box_append(GTK_BOX(box), when);
        gtk_box_append(GTK_BOX(box), kind);
        gtk_box_append(GTK_BOX(box), detail);

        if (!e.info.empty()) {            // righe modificate, oppure "solo lettura"
            const std::string infoText = I18n::tr(e.info);
            GtkWidget* info = makeLabel(infoText, e.info == "solo lettura" ? "hist-ro" : "hist-info", 1.0f);
            gtk_label_set_ellipsize(GTK_LABEL(info), PANGO_ELLIPSIZE_END);
            gtk_label_set_max_width_chars(GTK_LABEL(info), 58);
            gtk_widget_set_tooltip_text(info, infoText.c_str());
            gtk_box_append(GTK_BOX(box), info);
        }

        GtkWidget* row = gtk_list_box_row_new();
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), !e.path.empty());
        g_object_set_data(G_OBJECT(row), "idx", GSIZE_TO_POINTER(i));
        g_object_set_data(G_OBJECT(row), "day", GINT_TO_POINTER(dayKey(e.when)));
        g_object_set_data_full(G_OBJECT(row), "hay", g_strdup(haystack(e).c_str()), g_free);
        gtk_list_box_append(GTK_LIST_BOX(st->list), row);
    }

    gtk_label_set_text(GTK_LABEL(st->count),
                       (std::to_string(st->items.size()) + " " + I18n::tr(st->items.size() == 1 ? "voce" : "voci")).c_str());
}

} // namespace

void HistoryDialog::show(GtkWindow* parent, std::function<void(const std::string&)> openFile)
{
    auto* st = new State;
    st->open = std::move(openFile);

    GtkWidget* win = gtk_window_new();
    st->window = win;
    gtk_window_set_title(GTK_WINDOW(win), I18n::tr("Cronologia").c_str());
    gtk_window_set_transient_for(GTK_WINDOW(win), parent);
    gtk_window_set_modal(GTK_WINDOW(win), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(win), 700, 580);
    gtk_widget_add_css_class(win, "history");
    g_object_set_data_full(G_OBJECT(win), "state", st,
                           +[](gpointer d) { delete static_cast<State*>(d); });

    GtkWidget* vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    GtkWidget* search = gtk_search_entry_new();
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(search),
        I18n::tr("Cerca nella cronologia: file, azione, giorno (es. salvato main.cpp 10/11)").c_str());
    gtk_widget_set_margin_start(search, 10);
    gtk_widget_set_margin_end(search, 10);
    gtk_widget_set_margin_top(search, 10);
    gtk_widget_set_margin_bottom(search, 10);
    gtk_box_append(GTK_BOX(vbox), search);

    st->list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(st->list), GTK_SELECTION_SINGLE);

    gtk_list_box_set_header_func(GTK_LIST_BOX(st->list),
        +[](GtkListBoxRow* row, GtkListBoxRow* before, gpointer d) {
            auto* s = static_cast<State*>(d);
            const int day = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "day"));
            if (before && GPOINTER_TO_INT(g_object_get_data(G_OBJECT(before), "day")) == day) {
                gtk_list_box_row_set_header(row, nullptr);
                return;
            }
            const size_t idx = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(row), "idx"));
            GtkWidget* h = makeLabel(dayLabel(s->items[idx].when), "hist-head");
            gtk_list_box_row_set_header(row, h);
        },
        st, nullptr);

    gtk_list_box_set_filter_func(GTK_LIST_BOX(st->list),
        +[](GtkListBoxRow* row, gpointer d) -> gboolean {
            auto* s = static_cast<State*>(d);
            const char* hay = static_cast<const char*>(g_object_get_data(G_OBJECT(row), "hay"));
            for (const auto& w : s->words)                    // tutte le parole devono comparire
                if (!hay || !std::strstr(hay, w.c_str())) return FALSE;
            return TRUE;
        },
        st, nullptr);

    GtkWidget* scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), st->list);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_box_append(GTK_BOX(vbox), scroll);

    // Barra in basso: numero di voci + cancella
    GtkWidget* foot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_add_css_class(foot, "statusbar");
    st->count = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(st->count), 0.0f);
    gtk_widget_set_hexpand(st->count, TRUE);
    GtkWidget* clear = gtk_button_new_with_label(I18n::tr("Cancella cronologia").c_str());
    gtk_box_append(GTK_BOX(foot), st->count);
    gtk_box_append(GTK_BOX(foot), clear);
    gtk_box_append(GTK_BOX(vbox), foot);
    gtk_window_set_child(GTK_WINDOW(win), vbox);

    fillRows(st);

    g_signal_connect(search, "search-changed",
        G_CALLBACK(+[](GtkSearchEntry* e, gpointer d) {
            auto* s = static_cast<State*>(d);
            s->words.clear();
            std::string q = lower(gtk_editable_get_text(GTK_EDITABLE(e)));
            size_t i = 0;
            while (i < q.size()) {
                while (i < q.size() && q[i] == ' ') ++i;
                size_t j = i;
                while (j < q.size() && q[j] != ' ') ++j;
                if (j > i) s->words.push_back(q.substr(i, j - i));
                i = j;
            }
            gtk_list_box_invalidate_filter(GTK_LIST_BOX(s->list));
            gtk_list_box_invalidate_headers(GTK_LIST_BOX(s->list));
        }), st);
    g_signal_connect(search, "stop-search",
        G_CALLBACK(+[](GtkSearchEntry*, gpointer d) { gtk_window_close(GTK_WINDOW(static_cast<State*>(d)->window)); }),
        st);

    g_signal_connect(st->list, "row-activated",
        G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer d) {
            auto* s = static_cast<State*>(d);
            const size_t idx = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(row), "idx"));
            const std::string path = s->items[idx].path;
            if (path.empty() || !g_file_test(path.c_str(), G_FILE_TEST_IS_REGULAR)) return;
            auto open = s->open;
            gtk_window_close(GTK_WINDOW(s->window));     // distrugge lo stato: prima si copia tutto
            if (open) open(path);
        }), st);

    g_signal_connect(clear, "clicked",
        G_CALLBACK(+[](GtkButton*, gpointer d) {
            ActivityLog::instance().clear();
            fillRows(static_cast<State*>(d));
        }), st);

    gtk_window_present(GTK_WINDOW(win));
    gtk_widget_grab_focus(search);
}
