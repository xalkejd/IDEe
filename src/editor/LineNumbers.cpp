#include "editor/LineNumbers.hpp"

#include <string>
#include <cstdint>

extern "C" {

typedef struct _IdeeLineNumbers      IdeeLineNumbers;
typedef struct _IdeeLineNumbersClass IdeeLineNumbersClass;

struct _IdeeLineNumbers      { GtkSourceGutterRendererText parent; };
struct _IdeeLineNumbersClass { GtkSourceGutterRendererTextClass parent_class; };

GType idee_line_numbers_get_type(void);
G_DEFINE_TYPE(IdeeLineNumbers, idee_line_numbers, GTK_SOURCE_TYPE_GUTTER_RENDERER_TEXT)

static void query_data(GtkSourceGutterRenderer* r, GtkSourceGutterLines* lines, guint line)
{
    double y = 0.0, h = 0.0;
    gtk_source_gutter_lines_get_line_extent(lines, line,
        GTK_SOURCE_GUTTER_RENDERER_ALIGNMENT_MODE_FIRST, &y, &h);
    auto* t = GTK_SOURCE_GUTTER_RENDERER_TEXT(r);
    if (h == 0) { gtk_source_gutter_renderer_text_set_text(t, "", 0); return; }
    const bool cur = gtk_source_gutter_lines_is_cursor(lines, line);
    const auto base = static_cast<std::uint64_t>(GPOINTER_TO_SIZE(
        g_object_get_data(G_OBJECT(r), "idee-line-base")));
    std::string m = std::string("<span foreground=\"") + (cur ? "#A4A3A3" : "#606366") + "\">" +
                    std::to_string(base + line + 1u) + "</span>";
    gtk_source_gutter_renderer_text_set_markup(t, m.c_str(), -1);
}

static void measure(GtkWidget* w, GtkOrientation o, int for_size, int* min, int* nat, int* minb, int* natb)
{
    GTK_WIDGET_CLASS(idee_line_numbers_parent_class)->measure(w, o, for_size, min, nat, minb, natb);
    if (o == GTK_ORIENTATION_HORIZONTAL) {
        int tw = 0, th = 0;
        const int digits = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "digits"));
        gtk_source_gutter_renderer_text_measure(GTK_SOURCE_GUTTER_RENDERER_TEXT(w),
                                                std::string(static_cast<size_t>(digits < 3 ? 3 : digits), '9').c_str(), &tw, &th);
        const int pad = 2 * gtk_source_gutter_renderer_get_xpad(GTK_SOURCE_GUTTER_RENDERER(w));
        if (*min < tw + pad) *min = tw + pad;
        if (*nat < tw + pad) *nat = tw + pad;
    }
}

static void idee_line_numbers_class_init(IdeeLineNumbersClass* k)
{
    GTK_SOURCE_GUTTER_RENDERER_CLASS(k)->query_data = query_data;
    GTK_WIDGET_CLASS(k)->measure = measure;
}
static void idee_line_numbers_init(IdeeLineNumbers*) {}

} // extern "C"

void installLineNumbers(GtkSourceView* view)
{
    gtk_source_view_set_show_line_numbers(view, FALSE);
    GtkSourceGutterRenderer* r = GTK_SOURCE_GUTTER_RENDERER(g_object_new(idee_line_numbers_get_type(), nullptr));
    gtk_source_gutter_renderer_set_xalign(r, 1.0f);
    gtk_source_gutter_renderer_set_xpad(r, 6);
    gtk_source_gutter_renderer_set_alignment_mode(r, GTK_SOURCE_GUTTER_RENDERER_ALIGNMENT_MODE_FIRST);
    gtk_source_gutter_insert(gtk_source_view_get_gutter(view, GTK_TEXT_WINDOW_LEFT), r, -30);
    g_object_set_data(G_OBJECT(view), "idee-line-number-renderer", r);

    GtkTextBuffer* tb = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    auto upd = +[](GtkTextBuffer* b, gpointer rr) {
        const auto base = static_cast<std::uint64_t>(GPOINTER_TO_SIZE(
            g_object_get_data(G_OBJECT(rr), "idee-line-base")));
        const auto last = base + static_cast<std::uint64_t>(gtk_text_buffer_get_line_count(b));
        g_object_set_data(G_OBJECT(rr), "digits",
                          GINT_TO_POINTER(static_cast<int>(std::to_string(last).size())));
        gtk_widget_queue_resize(GTK_WIDGET(rr));
    };
    g_signal_connect(tb, "changed", G_CALLBACK(upd), r);
    upd(tb, r);
}

void setLineNumberBase(GtkSourceView* view, std::uint64_t zeroBasedLine)
{
    if (!view) return;
    auto* renderer = static_cast<GObject*>(
        g_object_get_data(G_OBJECT(view), "idee-line-number-renderer"));
    if (!renderer) return;
    g_object_set_data(G_OBJECT(renderer), "idee-line-base",
                      GSIZE_TO_POINTER(static_cast<gsize>(zeroBasedLine)));
    GtkTextBuffer* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    const auto last = zeroBasedLine + static_cast<std::uint64_t>(
        gtk_text_buffer_get_line_count(buffer));
    g_object_set_data(G_OBJECT(renderer), "digits",
                      GINT_TO_POINTER(static_cast<int>(std::to_string(last).size())));
    gtk_widget_queue_resize(GTK_WIDGET(renderer));
}
