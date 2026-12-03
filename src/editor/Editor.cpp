#include "editor/Editor.hpp"
#include "app/I18n.hpp"
#include "editor/LineNumbers.hpp"

#include "ui/Theme.hpp"

#include <pango/pango.h>

#include <algorithm>
#include <limits>
#include <array>
#include <cctype>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace {

bool isWordChar(gunichar c) { return g_unichar_isalnum(c) || c == '_'; }

int utf8SequenceLength(unsigned char lead)
{
    if (lead >= 0xC2 && lead <= 0xDF) return 2;
    if (lead >= 0xE0 && lead <= 0xEF) return 3;
    if (lead >= 0xF0 && lead <= 0xF4) return 4;
    return 0;
}

bool isIncompleteUtf8Tail(const std::string& text, size_t offset)
{
    if (offset >= text.size()) return false;
    const int expected = utf8SequenceLength(static_cast<unsigned char>(text[offset]));
    const size_t remaining = text.size() - offset;
    if (expected == 0 || remaining >= static_cast<size_t>(expected)) return false;
    for (size_t i = offset + 1; i < text.size(); ++i) {
        if ((static_cast<unsigned char>(text[i]) & 0xC0u) != 0x80u) return false;
    }
    return true;
}

// Legge un file senza creare una seconda copia completa in RAM. Mantiene al
// massimo pochi byte di una sequenza UTF-8 spezzata tra due blocchi.
bool insertUtf8Stream(GInputStream* input, GtkTextBuffer* buffer, GError** error)
{
    std::array<char, 64 * 1024> readBuffer{};
    std::string pending;
    pending.reserve(readBuffer.size() + 4);

    while (true) {
        const gssize count = g_input_stream_read(
            input, readBuffer.data(), readBuffer.size(), nullptr, error);
        if (count < 0) return false;
        if (count == 0) {
            if (!pending.empty()) {
                g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                                    I18n::tr("Il file termina con una sequenza UTF-8 incompleta").c_str());
                return false;
            }
            return true;
        }

        pending.append(readBuffer.data(), static_cast<size_t>(count));
        gsize validBytes = pending.size();
        const gchar* invalidAt = nullptr;
        if (!g_utf8_validate(pending.data(), static_cast<gssize>(pending.size()), &invalidAt)) {
            const size_t invalidOffset = static_cast<size_t>(invalidAt - pending.data());
            if (isIncompleteUtf8Tail(pending, invalidOffset)) {
                validBytes = invalidOffset;
            } else {
                g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                                    I18n::tr("Il file non contiene testo UTF-8 valido").c_str());
                return false;
            }
        }

        if (validBytes > 0) {
            GtkTextIter end;
            gtk_text_buffer_get_end_iter(buffer, &end);
            gtk_text_buffer_insert(buffer, &end, pending.data(), static_cast<gint>(validBytes));
            pending.erase(0, validBytes);
        }
    }
}

using Words = std::vector<const char*>;

const Words& keywordsFor(const char* id)
{
    static const Words cpp = {
        "alignas", "auto", "bool", "break", "case", "catch", "char", "class", "const",
        "constexpr", "continue", "default", "delete", "double", "else", "enum", "explicit",
        "extern", "false", "float", "for", "friend", "if", "include", "inline", "int",
        "long", "namespace", "new", "noexcept", "nullptr", "operator", "override",
        "private", "protected", "public", "return", "short", "signed", "sizeof", "static",
        "static_cast", "struct", "switch", "template", "this", "throw", "true", "try",
        "typedef", "typename", "union", "unsigned", "using", "virtual", "void", "volatile",
        "while", "std", "string", "vector", "iostream", "cout", "cin", "endl", "unique_ptr",
        "shared_ptr", "make_unique", "make_shared", "size_t", "printf", "define", "ifdef",
        "endif", "pragma", "optional", "string_view", "filesystem"};
    static const Words c = {
        "auto", "break", "case", "char", "const", "continue", "default", "double", "else",
        "enum", "extern", "float", "for", "if", "include", "int", "long", "return", "short",
        "signed", "sizeof", "static", "struct", "switch", "typedef", "union", "unsigned",
        "void", "volatile", "while", "printf", "scanf", "malloc", "free", "stdio", "stdlib",
        "string", "define", "ifdef", "endif", "NULL", "size_t"};
    static const Words py = {
        "and", "as", "assert", "break", "class", "continue", "def", "elif", "else", "except",
        "False", "finally", "for", "from", "global", "if", "import", "in", "is", "lambda",
        "None", "nonlocal", "not", "or", "pass", "raise", "return", "True", "try", "while",
        "with", "yield", "print", "range", "len", "self", "input", "isinstance", "enumerate",
        "dict", "list", "str", "int", "float", "open", "__name__", "__init__"};
    static const Words java = {
        "abstract", "boolean", "break", "byte", "case", "catch", "char", "class", "continue",
        "default", "double", "else", "enum", "extends", "final", "finally", "float", "for",
        "if", "implements", "import", "instanceof", "int", "interface", "long", "new",
        "package", "private", "protected", "public", "return", "short", "static", "String",
        "super", "switch", "this", "throw", "throws", "try", "void", "while", "System",
        "println", "ArrayList", "HashMap", "List", "Math", "Scanner"};
    static const Words web = {
        "function", "const", "let", "var", "return", "console", "document", "window",
        "addEventListener", "querySelector", "getElementById", "innerHTML", "class", "href",
        "src", "div", "span", "button", "input", "section", "header", "footer", "script",
        "style", "title", "display", "margin", "padding", "background", "color", "border"};
    static const Words none;

    if (!id) return none;
    if (!std::strcmp(id, "cpp") || !std::strcmp(id, "cpphdr") || !std::strcmp(id, "chdr")) return cpp;
    if (!std::strcmp(id, "c")) return c;
    if (!std::strncmp(id, "python", 6)) return py;
    if (!std::strcmp(id, "java")) return java;
    if (!std::strcmp(id, "html") || !std::strcmp(id, "js") || !std::strcmp(id, "javascript") ||
        !std::strcmp(id, "css"))
        return web;
    return none;
}


// Scrive GtkTextBuffer su disco senza creare una stringa contenente l'intero
// documento. La memoria temporanea resta limitata a un singolo blocco.
bool writeBufferInChunks(GtkTextBuffer* buffer, const std::string& path,
                         GFileCreateFlags flags, GError** error)
{
    GFile* file = g_file_new_for_path(path.c_str());
    GFileOutputStream* output = g_file_replace(
        file, nullptr, FALSE, flags, nullptr, error);
    g_object_unref(file);
    if (!output) return false;

    GtkTextIter cursor, end;
    gtk_text_buffer_get_bounds(buffer, &cursor, &end);
    constexpr int kChunkCharacters = 4096;

    while (!gtk_text_iter_equal(&cursor, &end)) {
        GtkTextIter chunkEnd = cursor;
        gtk_text_iter_forward_chars(&chunkEnd, kChunkCharacters);
        if (gtk_text_iter_equal(&chunkEnd, &cursor)) {
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                                I18n::tr("Impossibile avanzare nella lettura del GtkTextBuffer").c_str());
            g_output_stream_close(G_OUTPUT_STREAM(output), nullptr, nullptr);
            g_object_unref(output);
            return false;
        }

        // TRUE include anche il testo nascosto dai tag di folding.
        gchar* chunk = gtk_text_buffer_get_text(buffer, &cursor, &chunkEnd, TRUE);
        if (!chunk) {
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                                I18n::tr("Impossibile leggere un blocco del documento").c_str());
            g_output_stream_close(G_OUTPUT_STREAM(output), nullptr, nullptr);
            g_object_unref(output);
            return false;
        }

        const gsize length = std::strlen(chunk);
        gsize written = 0;
        const gboolean ok = g_output_stream_write_all(
            G_OUTPUT_STREAM(output), chunk, length, &written, nullptr, error);
        g_free(chunk);
        if (!ok || written != length) {
            if (ok && written != length && error && !*error)
                g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                                    I18n::tr("Scrittura incompleta del documento").c_str());
            g_output_stream_close(G_OUTPUT_STREAM(output), nullptr, nullptr);
            g_object_unref(output);
            return false;
        }
        cursor = chunkEnd;
    }

    const gboolean closed = g_output_stream_close(G_OUTPUT_STREAM(output), nullptr, error);
    g_object_unref(output);
    return closed;
}

constexpr int kMaxAutomaticStructureCharacters = 512 * 1024;
constexpr int kMaxTrackedDirtyLines = 250000;
constexpr goffset kLargeFileThresholdBytes = 1 * 1024 * 1024;
constexpr goffset kVirtualFileThresholdBytes = 16 * 1024 * 1024;
// Il lexer GtkSourceView rimane attivo per i file normali anche oltre 2.000 righe.
// Il limite è volutamente alto, ma tiene fuori i file enormi non virtualizzati.
constexpr int kMaxSyntaxHighlightLines = 20000;
constexpr int kMaxSyntaxHighlightCharacters = 4 * 1024 * 1024;
constexpr int kSuggestionWindowCharacters = 4096;

bool syntaxWorkloadIsBounded(GtkSourceBuffer* buffer)
{
    if (!buffer) return false;
    GtkTextBuffer* textBuffer = GTK_TEXT_BUFFER(buffer);
    return gtk_text_buffer_get_line_count(textBuffer) <= kMaxSyntaxHighlightLines &&
           gtk_text_buffer_get_char_count(textBuffer) <= kMaxSyntaxHighlightCharacters;
}
constexpr std::uint8_t kDirtySinceOpen = 1u << 0;
constexpr std::uint8_t kDirtySinceSave = 1u << 1;
constexpr std::uint8_t kDirtyBoth = kDirtySinceOpen | kDirtySinceSave;

struct AsyncOpenRequest
{
    Editor* editor = nullptr;
    std::weak_ptr<int> lifetime;
    std::uint64_t generation = 0;
    std::string path;
    std::function<void(bool)> done;
};

struct AsyncTextInsertState
{
    AsyncOpenRequest* request = nullptr;
    std::string contents;
    std::size_t offset = 0;
};

struct AsyncVirtualResult
{
    std::unique_ptr<VirtualTextDocument> document;
    VirtualTextDocument::Page firstPage;
    std::string error;
};

} // namespace

Editor::Editor()
{
    buffer_ = gtk_source_buffer_new(nullptr);          // teniamo il riferimento iniziale
    gtk_source_buffer_set_highlight_syntax(buffer_, TRUE);
    gtk_source_buffer_set_highlight_matching_brackets(buffer_, TRUE);
    // Limita la memoria trattenuta dalla cronologia di annullamento per ogni scheda.
    gtk_text_buffer_set_max_undo_levels(GTK_TEXT_BUFFER(buffer_), 100);
    if (auto* scheme = Theme::styleScheme())
        gtk_source_buffer_set_style_scheme(buffer_, scheme);

    view_ = gtk_source_view_new_with_buffer(buffer_);   // la view ne prende uno suo
    gtk_widget_add_css_class(view_, "editor");

    auto* sv = GTK_SOURCE_VIEW(view_);
    gtk_source_view_set_show_line_numbers(sv, TRUE);
    gtk_source_view_set_show_line_marks(sv, TRUE);
    gtk_source_view_set_auto_indent(sv, TRUE);
    gtk_source_view_set_indent_on_tab(sv, TRUE);
    gtk_source_view_set_tab_width(sv, 4);
    gtk_source_view_set_insert_spaces_instead_of_tabs(sv, TRUE);
    gtk_source_view_set_highlight_current_line(sv, TRUE);
    gtk_source_view_set_show_right_margin(sv, TRUE);
    gtk_source_view_set_right_margin_position(sv, 120);
    gtk_source_view_set_smart_home_end(sv, GTK_SOURCE_SMART_HOME_END_BEFORE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(view_), TRUE);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(view_), 4);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(view_), 4);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(view_), 6);

    // Marcatore degli errori di compilazione: icona + riga evidenziata
    GtkSourceMarkAttributes* attrs = gtk_source_mark_attributes_new();
    GdkRGBA bg;
    gdk_rgba_parse(&bg, "rgba(199,84,80,0.28)");
    gtk_source_mark_attributes_set_background(attrs, &bg);
    gtk_source_mark_attributes_set_icon_name(attrs, "dialog-error-symbolic");
    gtk_source_view_set_mark_attributes(sv, "error", attrs, 10);
    g_object_unref(attrs);

    // Frecce di compressione: > = blocco chiuso, v = blocco aperto
    for (const auto& [cat, icon] : {std::pair<const char*, const char*>{"fold-open", "pan-down-symbolic"},
                                    {"fold-closed", "pan-end-symbolic"}}) {
        GtkSourceMarkAttributes* fa = gtk_source_mark_attributes_new();
        gtk_source_mark_attributes_set_icon_name(fa, icon);
        gtk_source_view_set_mark_attributes(sv, cat, fa, 5);
        g_object_unref(fa);
    }
    installLineNumbers(sv);
    foldTag_ = gtk_text_buffer_create_tag(GTK_TEXT_BUFFER(buffer_), "fold-hidden", "invisible", TRUE, nullptr);

    // Testo grigio opaco: etichetta sovrapposta alla view, vicino al cursore
    ghost_ = gtk_label_new("");
    gtk_widget_add_css_class(ghost_, "ghost");
    gtk_label_set_xalign(GTK_LABEL(ghost_), 0.0f);
    gtk_widget_set_can_target(ghost_, FALSE);
    gtk_widget_set_visible(ghost_, FALSE);
    gtk_text_view_add_overlay(GTK_TEXT_VIEW(view_), ghost_, 0, 0);

    scroll_ = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll_), view_);
    gtk_widget_set_hexpand(scroll_, TRUE);
    gtk_widget_set_vexpand(scroll_, TRUE);

    // La minimappa non viene creata nel costruttore: Application la attiva
    // solo sull'editor visibile. Le schede inattive non ne mantengono una copia.
    root_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    virtualToolbar_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    virtualInfo_ = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(virtualInfo_), 0.0f);
    gtk_widget_add_css_class(virtualInfo_, "dim-label");
    gtk_widget_set_hexpand(virtualInfo_, TRUE);
    gtk_box_append(GTK_BOX(virtualToolbar_), virtualInfo_);
    virtualPreviousButton_ = gtk_button_new_with_label(I18n::tr("Pagina precedente").c_str());
    virtualNextButton_ = gtk_button_new_with_label(I18n::tr("Pagina successiva").c_str());
    virtualGotoEntry_ = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(virtualGotoEntry_), I18n::tr("Vai a riga").c_str());
    gtk_widget_set_size_request(virtualGotoEntry_, 105, -1);
    GtkWidget* gotoButton = gtk_button_new_with_label(I18n::tr("Vai").c_str());
    virtualEditButton_ = gtk_button_new_with_label(I18n::tr("Salva").c_str());
    gtk_widget_set_tooltip_text(virtualEditButton_,
        I18n::tr("Salva il documento virtualizzato senza caricarlo interamente in RAM").c_str());
    gtk_box_append(GTK_BOX(virtualToolbar_), virtualPreviousButton_);
    gtk_box_append(GTK_BOX(virtualToolbar_), virtualNextButton_);
    gtk_box_append(GTK_BOX(virtualToolbar_), virtualGotoEntry_);
    gtk_box_append(GTK_BOX(virtualToolbar_), gotoButton);
    gtk_box_append(GTK_BOX(virtualToolbar_), virtualEditButton_);
    gtk_widget_set_visible(virtualToolbar_, FALSE);
    gtk_box_append(GTK_BOX(root_), virtualToolbar_);

    body_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_append(GTK_BOX(body_), scroll_);
    virtualAdjustment_ = GTK_ADJUSTMENT(gtk_adjustment_new(0.0, 0.0, 1.0, 1.0, 512.0, 1.0));
    virtualScrollBar_ = gtk_scrollbar_new(GTK_ORIENTATION_VERTICAL, virtualAdjustment_);
    gtk_widget_set_size_request(virtualScrollBar_, 16, -1);
    gtk_widget_set_vexpand(virtualScrollBar_, TRUE);
    gtk_widget_set_visible(virtualScrollBar_, FALSE);
    gtk_box_append(GTK_BOX(body_), virtualScrollBar_);
    gtk_box_append(GTK_BOX(root_), body_);
    gtk_widget_set_vexpand(body_, TRUE);
    gtk_widget_set_hexpand(body_, TRUE);
    // Barra verticale sempre visibile: evita che il tema/overlay GTK la nasconda
    // e rende immediato capire che il documento continua oltre la pagina.
    gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(scroll_), FALSE);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll_), GTK_POLICY_AUTOMATIC, GTK_POLICY_ALWAYS);
    g_object_ref_sink(root_);

    g_signal_connect(virtualAdjustment_, "value-changed",
        G_CALLBACK(+[](GtkAdjustment* adjustment, gpointer data) {
            auto* self = static_cast<Editor*>(data);
            if (!self->virtualDocument_ || self->virtualUpdating_) return;
            const double value = gtk_adjustment_get_value(adjustment);
            self->virtualPendingLine_ = static_cast<std::uint64_t>(std::max(0.0, value));
            if (!self->virtualScrollTimer_) {
                self->virtualScrollTimer_ = g_timeout_add(75, +[](gpointer data) -> gboolean {
                    auto* editor = static_cast<Editor*>(data);
                    editor->virtualScrollTimer_ = 0;
                    if (editor->virtualDocument_)
                        editor->loadVirtualPage(editor->virtualPendingLine_);
                    return G_SOURCE_REMOVE;
                }, self);
            }
        }), this);
    g_signal_connect(virtualPreviousButton_, "clicked",
        G_CALLBACK(+[](GtkButton*, gpointer data) {
            auto* self = static_cast<Editor*>(data);
            if (!self->virtualDocument_ ||
                (self->virtualPageFirstLine_ == 0 && !self->virtualPageStartsMidLine_)) return;
            if (self->virtualPageStartsMidLine_ && self->virtualPageByteStart_ > 0) {
                const auto previous = self->virtualPageByteStart_ > VirtualTextDocument::kPageBytes
                    ? self->virtualPageByteStart_ - VirtualTextDocument::kPageBytes : 0u;
                self->loadVirtualWindow(previous);
            } else {
                const auto previous = self->virtualPageFirstLine_ > VirtualTextDocument::kPageLines
                    ? self->virtualPageFirstLine_ - VirtualTextDocument::kPageLines : 0u;
                self->loadVirtualPage(previous);
            }
        }), this);
    g_signal_connect(virtualNextButton_, "clicked",
        G_CALLBACK(+[](GtkButton*, gpointer data) {
            auto* self = static_cast<Editor*>(data);
            if (!self->virtualDocument_) return;
            if (self->virtualPageContinuesLine_)
                self->loadVirtualWindow(self->virtualPageByteStart_ + self->virtualPageByteLength_);
            else
                self->loadVirtualPage(self->virtualPageFirstLine_ + self->virtualPageLineCount_);
        }), this);
    g_signal_connect(gotoButton, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        auto* self = static_cast<Editor*>(data);
        const char* raw = gtk_editable_get_text(GTK_EDITABLE(self->virtualGotoEntry_));
        if (!raw || !*raw || !self->virtualDocument_) return;
        char* end = nullptr;
        const guint64 parsed = g_ascii_strtoull(raw, &end, 10);
        if (end != raw && *end == '\0' && parsed > 0)
            self->goTo(static_cast<int>(std::min<guint64>(parsed, G_MAXINT)), 1);
    }), this);
    g_signal_connect(virtualGotoEntry_, "activate",
        G_CALLBACK(+[](GtkEntry*, gpointer data) {
            auto* self = static_cast<Editor*>(data);
            const char* raw = gtk_editable_get_text(GTK_EDITABLE(self->virtualGotoEntry_));
            if (!raw || !*raw || !self->virtualDocument_) return;
            char* end = nullptr;
            const guint64 parsed = g_ascii_strtoull(raw, &end, 10);
            if (end != raw && *end == '\0' && parsed > 0)
                self->goTo(static_cast<int>(std::min<guint64>(parsed, G_MAXINT)), 1);
        }), this);
    g_signal_connect(virtualEditButton_, "clicked",
        G_CALLBACK(+[](GtkButton*, gpointer data) {
            auto* self = static_cast<Editor*>(data);
            if (!self->virtualDocument_) return;
            if (!self->saveFile())
                self->showVirtualError(I18n::tr("Salvataggio non riuscito"));
            else
                self->updateVirtualInfo();
        }), this);

    GtkEventController* virtualScroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    gtk_event_controller_set_propagation_phase(virtualScroll, GTK_PHASE_CAPTURE);
    g_signal_connect(virtualScroll, "scroll",
        G_CALLBACK(+[](GtkEventControllerScroll*, gdouble, gdouble dy, gpointer data) -> gboolean {
            auto* self = static_cast<Editor*>(data);
            if (!self->virtualDocument_ || dy == 0.0) return FALSE;
            GtkAdjustment* local = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(self->scroll_));
            const double value = gtk_adjustment_get_value(local);
            const double lower = gtk_adjustment_get_lower(local);
            const double upper = gtk_adjustment_get_upper(local);
            const double page = gtk_adjustment_get_page_size(local);
            if (dy > 0.0 && value >= upper - page - 2.0) {
                const auto next = self->virtualPageByteStart_ + self->virtualPageByteLength_;
                if (next < self->virtualDocument_->byteSize()) {
                    if (self->virtualPageContinuesLine_) self->loadVirtualWindow(next);
                    else self->loadVirtualPage(self->virtualPageFirstLine_ + self->virtualPageLineCount_);
                    return TRUE;
                }
            } else if (dy < 0.0 && value <= lower + 2.0 &&
                       (self->virtualPageFirstLine_ > 0 || self->virtualPageStartsMidLine_)) {
                if (self->virtualPageStartsMidLine_ && self->virtualPageByteStart_ > 0) {
                    const auto previous = self->virtualPageByteStart_ > VirtualTextDocument::kPageBytes
                        ? self->virtualPageByteStart_ - VirtualTextDocument::kPageBytes : 0u;
                    self->loadVirtualWindow(previous);
                } else {
                    const auto previous = self->virtualPageFirstLine_ > VirtualTextDocument::kPageLines
                        ? self->virtualPageFirstLine_ - VirtualTextDocument::kPageLines : 0u;
                    self->loadVirtualPage(previous);
                }
                return TRUE;
            }
            return FALSE;
        }), this);
    gtk_widget_add_controller(view_, virtualScroll);

    g_signal_connect(buffer_, "modified-changed",
        G_CALLBACK(+[](GtkTextBuffer*, gpointer d) {
            static_cast<Editor*>(d)->modifiedChanged();
        }), this);
    g_signal_connect(buffer_, "notify::cursor-position",
        G_CALLBACK(+[](GObject*, GParamSpec*, gpointer d) {
            static_cast<Editor*>(d)->cursorChanged();
        }), this);
    g_signal_connect(buffer_, "begin-user-action",
        G_CALLBACK(+[](GtkTextBuffer*, gpointer d) {
            auto* self = static_cast<Editor*>(d);
            if (self->virtualDocument_ && !self->loading_)
                self->virtualDocument_->beginUserAction();
        }), this);
    g_signal_connect(buffer_, "end-user-action",
        G_CALLBACK(+[](GtkTextBuffer*, gpointer d) {
            auto* self = static_cast<Editor*>(d);
            if (self->virtualDocument_ && !self->loading_)
                self->virtualDocument_->endUserAction();
        }), this);

    g_signal_connect(buffer_, "changed",
        G_CALLBACK(+[](GtkTextBuffer*, gpointer d) {
            auto* self = static_cast<Editor*>(d);
            if (self->loading_) return;
            if (self->virtualDocument_) {
                // The piece-table and page-line map are updated by the pre-default
                // insert/delete handlers. Do not rescan/copy the visible page per key.
                gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(self->buffer_),
                    self->virtualDocument_->modified() ? TRUE : FALSE);
                self->updateVirtualInfo();
                self->undoChanged();
                self->searchUpdated();
                // Suggerimenti e struttura lavorano sulla sola pagina residente:
                // il costo resta limitato anche quando il documento è enorme.
                self->updateGhost();
                self->scheduleStructure();
                return;
            }
            self->updateGhost();
            self->scheduleStructure();
        }), this);

    // Clic sulla freccia nella barra a sinistra
    if (GtkSourceGutter* gutter = gtk_source_view_get_gutter(sv, GTK_TEXT_WINDOW_LEFT)) {
        GtkGesture* click = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), GDK_BUTTON_PRIMARY);
        g_signal_connect(click, "pressed",
            G_CALLBACK(+[](GtkGestureClick*, gint, gdouble x, gdouble y, gpointer d) {
                static_cast<Editor*>(d)->foldClicked(x, y);
            }), this);
        gtk_widget_add_controller(GTK_WIDGET(gutter), GTK_EVENT_CONTROLLER(click));
    }

    // Keep the file-backed piece table authoritative. These handlers run
    // before GtkTextBuffer applies an edit, so a failed disk write can cancel
    // the GTK operation without losing the source document.
    g_signal_connect(buffer_, "insert-text",
        G_CALLBACK(+[](GtkTextBuffer* tb, GtkTextIter* loc, const gchar* text, gint len, gpointer d) {
            auto* self = static_cast<Editor*>(d);
            if (!self->virtualDocument_ || self->loading_ || self->virtualEditSyncing_) return;
            if (self->virtualPageTruncated_) {
                self->showVirtualError(I18n::tr("La pagina contiene una riga abbreviata: modifica disabilitata per evitare perdita di testo"));
                g_signal_stop_emission_by_name(tb, "insert-text");
                return;
            }
            std::uint64_t offset = 0;
            if (!self->virtualOffsetForIter(*loc, offset)) {
                self->showVirtualError(I18n::tr("Impossibile determinare la posizione del cursore virtuale"));
                g_signal_stop_emission_by_name(tb, "insert-text");
                return;
            }
            const std::size_t bytes = len >= 0 ? static_cast<std::size_t>(len) : std::strlen(text);
            if (bytes > VirtualTextDocument::kMaxEditableWindowBytes ||
                self->virtualPageByteLength_ > VirtualTextDocument::kMaxEditableWindowBytes - bytes) {
                self->showVirtualError(I18n::tr("Inserimento troppo grande per la finestra virtuale: dividi il testo in più operazioni"));
                g_signal_stop_emission_by_name(tb, "insert-text");
                return;
            }
            std::string error;
            if (!self->virtualDocument_->replace(offset, 0,
                    std::string_view(text, bytes), error)) {
                self->showVirtualError(error);
                g_signal_stop_emission_by_name(tb, "insert-text");
                return;
            }
            self->adjustVirtualMapForInsert(*loc, std::string_view(text, bytes));
        }), this);
    g_signal_connect(buffer_, "delete-range",
        G_CALLBACK(+[](GtkTextBuffer* tb, GtkTextIter* start, GtkTextIter* end, gpointer d) {
            auto* self = static_cast<Editor*>(d);
            if (!self->virtualDocument_ || self->loading_ || self->virtualEditSyncing_) return;
            if (self->virtualPageTruncated_) {
                self->showVirtualError(I18n::tr("La pagina contiene una riga abbreviata: modifica disabilitata per evitare perdita di testo"));
                g_signal_stop_emission_by_name(tb, "delete-range");
                return;
            }
            std::uint64_t offset = 0;
            if (!self->virtualOffsetForIter(*start, offset)) {
                self->showVirtualError(I18n::tr("Impossibile determinare la posizione della selezione virtuale"));
                g_signal_stop_emission_by_name(tb, "delete-range");
                return;
            }
            gchar* deleted = gtk_text_buffer_get_slice(tb, start, end, TRUE);
            const std::size_t bytes = deleted ? std::strlen(deleted) : 0u;
            std::string error;
            const std::size_t deletedNewlines = deleted
                ? static_cast<std::size_t>(std::count(deleted, deleted + bytes, '\n')) : 0u;
            const bool ok = self->virtualDocument_->replace(offset, bytes, {}, error);
            if (!ok) {
                g_free(deleted);
                self->showVirtualError(error);
                g_signal_stop_emission_by_name(tb, "delete-range");
                return;
            }
            self->adjustVirtualMapForDelete(*start, bytes, deletedNewlines);
            g_free(deleted);
        }), this);

    g_signal_connect(buffer_, "insert-text",
        G_CALLBACK(+[](GtkTextBuffer*, GtkTextIter* loc, gchar*, gint, gpointer d) {
            static_cast<Editor*>(d)->textInserting(loc);
        }), this);
    g_signal_connect_after(buffer_, "insert-text",
        G_CALLBACK(+[](GtkTextBuffer*, GtkTextIter* loc, gchar* text, gint len, gpointer d) {
            static_cast<Editor*>(d)->textInserted(loc, text, len);
        }), this);
    g_signal_connect(buffer_, "delete-range",
        G_CALLBACK(+[](GtkTextBuffer*, GtkTextIter* start, GtkTextIter* end, gpointer d) {
            static_cast<Editor*>(d)->textDeleting(start, end);
        }), this);

    auto undoNotify = +[](GObject*, GParamSpec*, gpointer d) { static_cast<Editor*>(d)->undoChanged(); };
    g_signal_connect(buffer_, "notify::can-undo", G_CALLBACK(undoNotify), this);
    g_signal_connect(buffer_, "notify::can-redo", G_CALLBACK(undoNotify), this);

    keyCtrl_ = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keyCtrl_, GTK_PHASE_CAPTURE);
    g_signal_connect(keyCtrl_, "key-pressed",
        G_CALLBACK(+[](GtkEventControllerKey*, guint keyval, guint, GdkModifierType state, gpointer d) -> gboolean {
            return static_cast<Editor*>(d)->onKey(keyval, state) ? TRUE : FALSE;
        }), this);
    gtk_widget_add_controller(view_, keyCtrl_);

    // Il suggerimento grigio si aggiorna anche quando l'utente torna nell'editor,
    // senza dover digitare un carattere per riattivarlo.
    GtkEventController* focusController = gtk_event_controller_focus_new();
    g_signal_connect(focusController, "enter",
        G_CALLBACK(+[](GtkEventControllerFocus*, gpointer data) {
            static_cast<Editor*>(data)->updateGhost();
        }), this);
    g_signal_connect(focusController, "leave",
        G_CALLBACK(+[](GtkEventControllerFocus*, gpointer data) {
            static_cast<Editor*>(data)->hideGhost();
        }), this);
    gtk_widget_add_controller(view_, focusController);

    setLanguageFromPath("untitled.cpp"); // default: C++
}

Editor::~Editor()
{
    lifetimeToken_.reset();
    if (asyncLoadIdle_) { g_source_remove(asyncLoadIdle_); asyncLoadIdle_ = 0; }
    if (asyncLoading_) {
        gtk_text_buffer_end_irreversible_action(GTK_TEXT_BUFFER(buffer_));
        asyncLoading_ = false;
        loading_ = false;
        suppressGhost_ = false;
        trackDirty_ = true;
    }
    if (syntaxIdle_) { g_source_remove(syntaxIdle_); syntaxIdle_ = 0; }
    if (structTimer_) g_source_remove(structTimer_);
    if (virtualScrollTimer_) g_source_remove(virtualScrollTimer_);
    g_signal_handlers_disconnect_by_data(buffer_, this);
    if (keyCtrl_) g_signal_handlers_disconnect_by_data(keyCtrl_, this);
    setVimEnabled(false);
    if (searchCtx_) {
        g_signal_handlers_disconnect_by_data(searchCtx_, this);
        g_object_unref(searchCtx_);
    }
    if (searchSettings_) g_object_unref(searchSettings_);
    g_object_unref(buffer_);
    g_object_unref(root_);
}

void Editor::focus()
{
    setVirtualActive(true);
    gtk_widget_grab_focus(view_);
}

void Editor::setMinimapActive(bool active)
{
    // La minimappa mantiene un limite per non rallentare file enormi, ma deve
    // restare disponibile anche nei sorgenti normali di qualche migliaio di righe.
    // Nei documenti virtuali rappresenta solo la pagina attualmente residente.
    const int lineCount = gtk_text_buffer_get_line_count(GTK_TEXT_BUFFER(buffer_));
    const int charCount = gtk_text_buffer_get_char_count(GTK_TEXT_BUFFER(buffer_));
    constexpr int kMinimapMaxLines = 5000;
    constexpr int kMinimapMaxCharacters = 512 * 1024;
    const bool documentSmallEnough = lineCount <= kMinimapMaxLines && charCount <= kMinimapMaxCharacters;
    active = active && documentSmallEnough &&
             (!largeDocument_ || (virtualDocument_ && virtualPageLoaded_)) && !lowMemoryMode_;
    if (active && !minimap_) {
        minimap_ = gtk_source_map_new();
        gtk_source_map_set_view(GTK_SOURCE_MAP(minimap_), GTK_SOURCE_VIEW(view_));

        // Forza veri caratteri monospace in miniatura invece del font a blocchi.
        PangoFontDescription* mapFont = pango_font_description_from_string("Monospace 1");
        g_object_set(minimap_, "font-desc", mapFont, nullptr);
        pango_font_description_free(mapFont);

        gtk_widget_set_size_request(minimap_, 110, -1);
        gtk_widget_set_vexpand(minimap_, TRUE);
        gtk_box_append(GTK_BOX(body_), minimap_);
    } else if (!active && minimap_) {
        gtk_box_remove(GTK_BOX(body_), minimap_);
        minimap_ = nullptr;
    }
}

void Editor::setMemoryConstrained(bool constrained)
{
    if (lowMemoryMode_ == constrained) return;
    lowMemoryMode_ = constrained;
    if (constrained) ++structureGeneration_; // invalida eventuali analisi ancora in corso

    // Non togliere la colorazione a un file medio solo perché il budget RAM è
    // sotto pressione: il limite è sul testo realmente residente nel buffer.
    // Nei file virtuali il buffer contiene soltanto la pagina corrente.
    const bool syntaxAllowed = syntaxWorkloadIsBounded(buffer_);
    gtk_source_buffer_set_highlight_syntax(buffer_, syntaxAllowed);
    // Il confronto delle parentesi è molto più leggero del lexer e resta attivo.
    gtk_source_buffer_set_highlight_matching_brackets(buffer_, TRUE);
    gtk_text_buffer_set_max_undo_levels(GTK_TEXT_BUFFER(buffer_),
                                        (constrained || largeDocument_) ? 20 : 100);

    if (constrained) {
        setMinimapActive(false);
        if (structTimer_) { g_source_remove(structTimer_); structTimer_ = 0; }
        // Non cancellare simboli e folding gia' calcolati: restano utili e
        // non richiedono nuove allocazioni finche' il testo non cambia.
    } else {
        scheduleStructure();
        if (virtualDocument_ && virtualPageLoaded_) setMinimapActive(true);
    }
    // Il suggerimento usa una finestra di testo fissa e resta economico anche
    // in modalità RAM ridotta.
    updateGhost();
}

void Editor::setVirtualActive(bool active)
{
    if (!virtualDocument_) return;
    if (active) {
        if (!virtualPageLoaded_) {
            if (virtualPageStartsMidLine_) loadVirtualWindow(virtualPageByteStart_);
            else loadVirtualPage(virtualPageFirstLine_);
        }
        if (virtualPageLoaded_) {
            setMinimapActive(!lowMemoryMode_);
            scheduleStructure();
            updateGhost();
        }
        return;
    }

    setMinimapActive(false);
    ++structureGeneration_; // impedisce a un risultato tardivo di ripristinare simboli della pagina nascosta
    if (structTimer_) { g_source_remove(structTimer_); structTimer_ = 0; }
    structure_ = {};
    structDirty_ = true;
    if (structureCb_) structureCb_();

    if (virtualScrollTimer_) {
        g_source_remove(virtualScrollTimer_);
        virtualScrollTimer_ = 0;
    }
    if (!virtualPageLoaded_) return;

    loading_ = true;
    trackDirty_ = false;
    suppressGhost_ = true;
    gtk_text_buffer_set_text(GTK_TEXT_BUFFER(buffer_), "", 0);
    gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(buffer_), FALSE);
    trackDirty_ = true;
    suppressGhost_ = false;
    loading_ = false;
    virtualPageLoaded_ = false;
    virtualPageLineByteStarts_.clear();
    hideGhost();
}

void Editor::ensureSearchContext()
{
    if (searchCtx_) return;
    searchSettings_ = gtk_source_search_settings_new();
    gtk_source_search_settings_set_wrap_around(searchSettings_, virtualDocument_ ? FALSE : TRUE);
    searchCtx_ = gtk_source_search_context_new(buffer_, searchSettings_);
    gtk_source_search_context_set_highlight(searchCtx_, FALSE);
    g_signal_connect(searchCtx_, "notify::occurrences-count",
        G_CALLBACK(+[](GObject*, GParamSpec*, gpointer d) {
            static_cast<Editor*>(d)->searchUpdated();
        }), this);
}

void Editor::setLanguageFromPath(const std::string& path)
{
    auto* mgr = gtk_source_language_manager_get_default();
    GtkSourceLanguage* lang =
        gtk_source_language_manager_guess_language(mgr, path.c_str(), nullptr);
    gtk_source_buffer_set_language(buffer_, lang); // nullptr = nessuna sintassi
    scheduleStructure();
}

std::string Editor::languageName() const
{
    GtkSourceLanguage* lang = gtk_source_buffer_get_language(buffer_);
    return lang ? gtk_source_language_get_name(lang) : I18n::tr("Testo semplice");
}

bool Editor::loadFile(const std::string& path)
{
    // I file oltre la soglia entrano in modalita' virtualizzata: viene indicizzato
    // il file su disco e nel GtkSourceBuffer viene caricata soltanto una pagina.
    GFile* file = g_file_new_for_path(path.c_str());
    GError* infoError = nullptr;
    GFileInfo* info = g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_SIZE,
                                        G_FILE_QUERY_INFO_NONE, nullptr, &infoError);
    if (!info) {
        g_clear_error(&infoError);
        g_object_unref(file);
        return false; // non caricare un file di dimensione sconosciuta in un buffer completo
    }
    const goffset fileSize = g_file_info_get_size(info);
    g_object_unref(info);
    g_object_unref(file);

    if (fileSize >= kVirtualFileThresholdBytes) {
        GError* error = nullptr;
        if (enterVirtualMode(path, &error)) {
            g_clear_error(&error);
            return true;
        }
        if (error) {
            g_warning("Virtual file open failed for '%s': %s", path.c_str(), error->message);
            g_clear_error(&error);
        }
        return false;
    }
    return loadFullFile(path);
}

bool Editor::loadFullFile(const std::string& path)
{
    GFile* file = g_file_new_for_path(path.c_str());
    GError* error = nullptr;
    GFileInfo* info = g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_SIZE,
                                        G_FILE_QUERY_INFO_NONE, nullptr, &error);
    if (!info) {
        g_clear_error(&error);
        g_object_unref(file);
        return false;
    }
    const goffset fileSize = g_file_info_get_size(info);
    g_object_unref(info);
    largeDocument_ = fileSize >= kLargeFileThresholdBytes;
    const bool richEditorFeatures = !largeDocument_ && !lowMemoryMode_;
    if (syntaxIdle_) { g_source_remove(syntaxIdle_); syntaxIdle_ = 0; }
    // Durante l'inserimento massivo sospende il lexer: GTK non deve ricalcolare
    // gli attributi sintattici a ogni blocco letto dal file.
    gtk_source_buffer_set_highlight_syntax(buffer_, FALSE);
    gtk_source_buffer_set_highlight_matching_brackets(buffer_, FALSE);
    gtk_text_buffer_set_max_undo_levels(GTK_TEXT_BUFFER(buffer_), richEditorFeatures ? 100 : 20);

    GFileInputStream* input = g_file_read(file, nullptr, &error);
    g_object_unref(file);
    if (!input) {
        g_clear_error(&error);
        gtk_source_buffer_set_highlight_syntax(buffer_, TRUE);
        gtk_source_buffer_set_highlight_matching_brackets(buffer_, TRUE);
        if (virtualDocument_) {
            largeDocument_ = true;
            gtk_source_buffer_set_highlight_syntax(buffer_, TRUE);
            gtk_source_buffer_set_highlight_matching_brackets(buffer_, TRUE);
            gtk_text_buffer_set_max_undo_levels(GTK_TEXT_BUFFER(buffer_), 0);
        }
        return false;
    }

    suppressGhost_ = true;
    trackDirty_ = false;
    loading_ = true;
    GtkTextBuffer* tb = GTK_TEXT_BUFFER(buffer_);
    gtk_text_buffer_begin_irreversible_action(tb);
    gtk_text_buffer_set_text(tb, "", 0);
    const bool loaded = insertUtf8Stream(G_INPUT_STREAM(input), tb, &error);
    GError* closeError = nullptr;
    const bool closed = g_input_stream_close(G_INPUT_STREAM(input), nullptr, &closeError);
    g_clear_object(&input);
    gtk_text_buffer_end_irreversible_action(tb);
    loading_ = false;
    suppressGhost_ = false;
    trackDirty_ = true;

    if (!loaded || !closed) {
        g_clear_error(&error);
        g_clear_error(&closeError);
        gtk_source_buffer_set_highlight_syntax(buffer_, TRUE);
        gtk_source_buffer_set_highlight_matching_brackets(buffer_, TRUE);
        if (virtualDocument_) {
            largeDocument_ = true;
            gtk_source_buffer_set_highlight_syntax(buffer_, TRUE);
            gtk_source_buffer_set_highlight_matching_brackets(buffer_, TRUE);
            gtk_text_buffer_set_max_undo_levels(GTK_TEXT_BUFFER(buffer_), 0);
            loadVirtualPage(virtualPageFirstLine_);
        }
        return false;
    }
    g_clear_error(&error);
    g_clear_error(&closeError);

    leaveVirtualMode();
    path_ = path;
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view_), TRUE);
    gtk_widget_set_visible(virtualToolbar_, FALSE);
    gtk_widget_set_visible(virtualScrollBar_, FALSE);
    setLineNumberBase(GTK_SOURCE_VIEW(view_), 0);
    virtualPageFirstLine_ = 0;
    virtualPageLineCount_ = 0;
    resetModifiedLines();
    GtkTextIter start;
    gtk_text_buffer_get_start_iter(tb, &start);
    gtk_text_buffer_place_cursor(tb, &start);
    gtk_text_buffer_set_modified(tb, FALSE);

    const bool syntaxAllowed = syntaxWorkloadIsBounded(buffer_);
    if (!syntaxAllowed) {
        largeDocument_ = true;
        gtk_text_buffer_set_max_undo_levels(tb, 20);
    }
    setLanguageFromPath(path);
    gtk_source_buffer_set_highlight_matching_brackets(buffer_, TRUE);
    gtk_source_buffer_set_highlight_syntax(buffer_, FALSE);
    setMinimapActive(true);
    hideGhost();
    if (syntaxAllowed) {
        syntaxIdle_ = g_timeout_add(250, +[](gpointer data) -> gboolean {
            auto* self = static_cast<Editor*>(data);
            self->syntaxIdle_ = 0;
            if (syntaxWorkloadIsBounded(self->buffer_))
                gtk_source_buffer_set_highlight_syntax(self->buffer_, TRUE);
            gtk_source_buffer_set_highlight_matching_brackets(self->buffer_, TRUE);
            return G_SOURCE_REMOVE;
        }, this);
    }
    return true;
}

bool Editor::enterVirtualMode(const std::string& path, GError** error)
{
    auto document = std::make_unique<VirtualTextDocument>();
    std::string message;
    if (!document->open(path, message)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, message.c_str());
        return false;
    }
    VirtualTextDocument::Page firstPage;
    if (!document->readPage(0, firstPage, message)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, message.c_str());
        return false;
    }
    return installVirtualDocument(std::move(document), std::move(firstPage), path);
}

bool Editor::installVirtualDocument(std::unique_ptr<VirtualTextDocument> document,
                                    VirtualTextDocument::Page&& firstPage,
                                    const std::string& path)
{
    if (!document) return false;
    leaveVirtualMode();
    virtualDocument_ = std::move(document);
    if (searchCtx_) {
        g_signal_handlers_disconnect_by_data(searchCtx_, this);
        g_object_unref(searchCtx_);
        searchCtx_ = nullptr;
    }
    g_clear_object(&searchSettings_);
    path_ = path;
    largeDocument_ = true;
    trackLineDiffs_ = false;
    dirtyFlags_.clear();
    gtk_source_buffer_set_highlight_syntax(buffer_, TRUE);
    gtk_source_buffer_set_highlight_matching_brackets(buffer_, TRUE);
    gtk_text_buffer_set_max_undo_levels(GTK_TEXT_BUFFER(buffer_), 0);
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view_), TRUE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view_), TRUE);
    gtk_widget_set_visible(virtualToolbar_, TRUE);
    gtk_widget_set_visible(virtualScrollBar_, TRUE);
    gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(scroll_), FALSE);
    // La barra nativa resta disponibile anche nella modalità virtualizzata;
    // la barra esterna permette inoltre di saltare nell'intero file.
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll_), GTK_POLICY_AUTOMATIC, GTK_POLICY_ALWAYS);
    setMinimapActive(false);
    setLanguageFromPath(path);
    hideGhost();

    if (!installVirtualPage(std::move(firstPage), false)) {
        leaveVirtualMode();
        return false;
    }
    return true;
}

void Editor::loadFileAsync(const std::string& path, std::function<void(bool)> done)
{
    // Un caricamento precedente sullo stesso editor viene invalidato. I callback
    // GIO arrivati in ritardo controllano generazione e token di vita.
    ++asyncLoadGeneration_;
    if (syntaxIdle_) { g_source_remove(syntaxIdle_); syntaxIdle_ = 0; }
    if (asyncLoadIdle_) {
        g_source_remove(asyncLoadIdle_);
        asyncLoadIdle_ = 0;
    }
    if (asyncLoading_) {
        gtk_text_buffer_end_irreversible_action(GTK_TEXT_BUFFER(buffer_));
        asyncLoading_ = false;
        loading_ = false;
        suppressGhost_ = false;
        trackDirty_ = true;
    }

    auto* request = new AsyncOpenRequest;
    request->editor = this;
    request->lifetime = lifetimeToken_;
    request->generation = asyncLoadGeneration_;
    request->path = path;
    request->done = std::move(done);
    // La minimappa della scheda vuota non deve osservare ogni blocco inserito
    // durante il caricamento: la riattiviamo solo dopo aver conosciuto dimensioni
    // e numero di righe reali del documento.
    setMinimapActive(false);
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view_), FALSE);

    GFile* file = g_file_new_for_path(path.c_str());
    g_file_query_info_async(file, G_FILE_ATTRIBUTE_STANDARD_SIZE,
        G_FILE_QUERY_INFO_NONE, G_PRIORITY_DEFAULT, nullptr,
        +[](GObject* source, GAsyncResult* result, gpointer data) {
            auto* request = static_cast<AsyncOpenRequest*>(data);
            GError* error = nullptr;
            GFileInfo* info = g_file_query_info_finish(G_FILE(source), result, &error);
            if (request->lifetime.expired()) {
                g_clear_error(&error);
                g_clear_object(&info);
                delete request;
                return;
            }
            Editor* editor = request->editor;
            if (request->generation != editor->asyncLoadGeneration_ || !info) {
                g_clear_error(&error);
                g_clear_object(&info);
                if (request->generation == editor->asyncLoadGeneration_) {
                    gtk_text_view_set_editable(GTK_TEXT_VIEW(editor->view_), TRUE);
                    if (request->done) request->done(false);
                }
                delete request;
                return;
            }
            const goffset size = g_file_info_get_size(info);
            g_object_unref(info);

            if (size >= kVirtualFileThresholdBytes) {
                GTask* task = g_task_new(nullptr, nullptr,
                    +[](GObject*, GAsyncResult* asyncResult, gpointer userData) {
                        auto* request = static_cast<AsyncOpenRequest*>(userData);
                        auto* loaded = static_cast<AsyncVirtualResult*>(
                            g_task_propagate_pointer(G_TASK(asyncResult), nullptr));
                        if (request->lifetime.expired()) {
                            delete loaded;
                            delete request;
                            return;
                        }
                        Editor* editor = request->editor;
                        bool ok = false;
                        if (request->generation == editor->asyncLoadGeneration_ && loaded && loaded->document) {
                            ok = editor->installVirtualDocument(std::move(loaded->document),
                                                                std::move(loaded->firstPage), request->path);
                        }
                        if (request->generation == editor->asyncLoadGeneration_) {
                            if (!ok) {
                                editor->path_.clear();
                                gtk_text_view_set_editable(GTK_TEXT_VIEW(editor->view_), TRUE);
                            }
                            if (request->done) request->done(ok);
                        }
                        delete loaded;
                        delete request;
                    }, request);
                g_task_set_task_data(task, new std::string(request->path),
                    +[](gpointer pointer) { delete static_cast<std::string*>(pointer); });
                g_task_run_in_thread(task,
                    +[](GTask* task, gpointer, gpointer taskData, GCancellable*) {
                        const auto& path = *static_cast<std::string*>(taskData);
                        auto* loaded = new AsyncVirtualResult;
                        loaded->document = std::make_unique<VirtualTextDocument>();
                        if (!loaded->document->open(path, loaded->error) ||
                            !loaded->document->readPage(0, loaded->firstPage, loaded->error)) {
                            loaded->document.reset();
                        }
                        g_task_return_pointer(task, loaded,
                            +[](gpointer pointer) { delete static_cast<AsyncVirtualResult*>(pointer); });
                    });
                g_object_unref(task);
                return;
            }

            g_file_load_contents_async(G_FILE(source), nullptr,
                +[](GObject* fileObject, GAsyncResult* loadResult, gpointer userData) {
                    auto* request = static_cast<AsyncOpenRequest*>(userData);
                    gchar* contents = nullptr;
                    gsize length = 0;
                    gchar* etag = nullptr;
                    GError* error = nullptr;
                    const gboolean ok = g_file_load_contents_finish(
                        G_FILE(fileObject), loadResult, &contents, &length, &etag, &error);
                    g_free(etag);
                    if (request->lifetime.expired()) {
                        g_free(contents);
                        g_clear_error(&error);
                        delete request;
                        return;
                    }
                    Editor* editor = request->editor;
                    if (!ok || request->generation != editor->asyncLoadGeneration_ ||
                        length > static_cast<gsize>(G_MAXINT) ||
                        !g_utf8_validate(contents ? contents : "", static_cast<gssize>(length), nullptr)) {
                        g_free(contents);
                        g_clear_error(&error);
                        if (request->generation == editor->asyncLoadGeneration_) {
                            editor->path_.clear();
                            gtk_text_view_set_editable(GTK_TEXT_VIEW(editor->view_), TRUE);
                            if (request->done) request->done(false);
                        }
                        delete request;
                        return;
                    }
                    g_clear_error(&error);

                    auto* state = new AsyncTextInsertState;
                    state->request = request;
                    state->contents.assign(contents, length);
                    g_free(contents);

                    editor->leaveVirtualMode();
                    editor->largeDocument_ = length >= kLargeFileThresholdBytes;
                    const bool richFeatures = !editor->largeDocument_ && !editor->lowMemoryMode_;
                    gtk_source_buffer_set_highlight_syntax(editor->buffer_, FALSE);
                    gtk_source_buffer_set_highlight_matching_brackets(editor->buffer_, FALSE);
                    gtk_text_buffer_set_max_undo_levels(GTK_TEXT_BUFFER(editor->buffer_), richFeatures ? 100 : 20);
                    editor->suppressGhost_ = true;
                    editor->trackDirty_ = false;
                    editor->loading_ = true;
                    editor->asyncLoading_ = true;
                    GtkTextBuffer* buffer = GTK_TEXT_BUFFER(editor->buffer_);
                    gtk_text_buffer_begin_irreversible_action(buffer);
                    gtk_text_buffer_set_text(buffer, "", 0);

                    editor->asyncLoadIdle_ = g_idle_add_full(G_PRIORITY_LOW,
                        +[](gpointer data) -> gboolean {
                            auto* state = static_cast<AsyncTextInsertState*>(data);
                            AsyncOpenRequest* request = state->request;
                            if (request->lifetime.expired()) return G_SOURCE_REMOVE;
                            Editor* editor = request->editor;
                            if (request->generation != editor->asyncLoadGeneration_) return G_SOURCE_REMOVE;

                            constexpr std::size_t chunkLimit = 8u * 1024u;
                            if (state->offset < state->contents.size()) {
                                std::size_t end = std::min(state->offset + chunkLimit, state->contents.size());
                                while (end < state->contents.size() &&
                                       (static_cast<unsigned char>(state->contents[end]) & 0xC0u) == 0x80u)
                                    --end;
                                if (end == state->offset)
                                    end = std::min(state->offset + 4u, state->contents.size());
                                GtkTextIter insertAt;
                                gtk_text_buffer_get_end_iter(GTK_TEXT_BUFFER(editor->buffer_), &insertAt);
                                gtk_text_buffer_insert(GTK_TEXT_BUFFER(editor->buffer_), &insertAt,
                                    state->contents.data() + state->offset,
                                    static_cast<gint>(end - state->offset));
                                state->offset = end;
                                return G_SOURCE_CONTINUE;
                            }

                            GtkTextBuffer* buffer = GTK_TEXT_BUFFER(editor->buffer_);
                            gtk_text_buffer_end_irreversible_action(buffer);
                            editor->asyncLoading_ = false;
                            editor->asyncLoadIdle_ = 0;
                            editor->loading_ = false;
                            editor->suppressGhost_ = false;
                            editor->trackDirty_ = true;
                            editor->path_ = request->path;
                            setLineNumberBase(GTK_SOURCE_VIEW(editor->view_), 0);
                            editor->virtualPageFirstLine_ = 0;
                            editor->virtualPageLineCount_ = 0;
                            editor->resetModifiedLines();
                            GtkTextIter start;
                            gtk_text_buffer_get_start_iter(buffer, &start);
                            gtk_text_buffer_place_cursor(buffer, &start);
                            gtk_text_buffer_set_modified(buffer, FALSE);
                            gtk_text_view_set_editable(GTK_TEXT_VIEW(editor->view_), TRUE);
                            gtk_widget_set_visible(editor->virtualToolbar_, FALSE);
                            gtk_widget_set_visible(editor->virtualScrollBar_, FALSE);
                            const bool syntaxAllowed = syntaxWorkloadIsBounded(editor->buffer_);
                            if (!syntaxAllowed) {
                                editor->largeDocument_ = true;
                                gtk_text_buffer_set_max_undo_levels(buffer, 20);
                            }
                            editor->setLanguageFromPath(request->path);
                            // La minimappa resta disattivata sui documenti lunghi;
                            // la sintassi si attiva invece fino al limite del buffer.
                            editor->setMinimapActive(true);
                            editor->hideGhost();
                            gtk_source_buffer_set_highlight_matching_brackets(editor->buffer_, TRUE);
                            gtk_source_buffer_set_highlight_syntax(editor->buffer_, FALSE);
                            if (syntaxAllowed) {
                                editor->syntaxIdle_ = g_timeout_add(250, +[](gpointer editorData) -> gboolean {
                                    auto* self = static_cast<Editor*>(editorData);
                                    self->syntaxIdle_ = 0;
                                    if (syntaxWorkloadIsBounded(self->buffer_))
                                        gtk_source_buffer_set_highlight_syntax(self->buffer_, TRUE);
                                    gtk_source_buffer_set_highlight_matching_brackets(self->buffer_, TRUE);
                                    return G_SOURCE_REMOVE;
                                }, editor);
                            }
                            if (request->done) request->done(true);
                            return G_SOURCE_REMOVE;
                        }, state,
                        +[](gpointer data) {
                            auto* state = static_cast<AsyncTextInsertState*>(data);
                            delete state->request;
                            delete state;
                        });
                }, request);
        }, request);
    g_object_unref(file);
}

void Editor::leaveVirtualMode()
{
    if (virtualDocument_) virtualDocument_.reset();
    // Search contexts are created lazily again for ordinary GtkSourceBuffer documents.
    virtualPageFirstLine_ = 0;
    virtualPageLineCount_ = 0;
    virtualPageByteStart_ = 0;
    virtualPageByteLength_ = 0;
    virtualPageStartsMidLine_ = false;
    virtualPageContinuesLine_ = false;
    virtualPageLineByteStarts_.clear();
    virtualUpdating_ = false;
    virtualPageLoaded_ = false;
    virtualPageTruncated_ = false;
    trackLineDiffs_ = true;
    if (virtualScrollTimer_) {
        g_source_remove(virtualScrollTimer_);
        virtualScrollTimer_ = 0;
    }
    gtk_widget_set_visible(virtualToolbar_, FALSE);
    gtk_widget_set_visible(virtualScrollBar_, FALSE);
    gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(scroll_), FALSE);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll_), GTK_POLICY_AUTOMATIC, GTK_POLICY_ALWAYS);
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view_), TRUE);
    setLineNumberBase(GTK_SOURCE_VIEW(view_), 0);
}

bool Editor::loadVirtualPage(std::uint64_t firstLine, bool keepScrollPosition)
{
    if (!virtualDocument_ || virtualDocument_->lineCount() == 0) return false;
    if (virtualScrollTimer_) {
        g_source_remove(virtualScrollTimer_);
        virtualScrollTimer_ = 0;
    }
    VirtualTextDocument::Page page;
    std::string error;
    if (!virtualDocument_->readPage(firstLine, page, error)) {
        showVirtualError(error);
        return false;
    }
    return installVirtualPage(std::move(page), keepScrollPosition);
}

bool Editor::loadVirtualWindow(std::uint64_t byteOffset, bool keepScrollPosition)
{
    if (!virtualDocument_) return false;
    if (virtualScrollTimer_) {
        g_source_remove(virtualScrollTimer_);
        virtualScrollTimer_ = 0;
    }
    VirtualTextDocument::Page page;
    std::string error;
    if (!virtualDocument_->readWindow(byteOffset, page, error)) {
        showVirtualError(error);
        return false;
    }
    return installVirtualPage(std::move(page), keepScrollPosition);
}

bool Editor::reloadVirtualAt(std::uint64_t byteOffset, bool keepScrollPosition)
{
    if (!virtualDocument_) return false;
    byteOffset = std::min(byteOffset, virtualDocument_->byteSize());
    if (virtualPageStartsMidLine_ || virtualPageContinuesLine_)
        return loadVirtualWindow(byteOffset, keepScrollPosition);
    return loadVirtualPage(virtualDocument_->lineForByteOffset(byteOffset), keepScrollPosition);
}

bool Editor::installVirtualPage(VirtualTextDocument::Page&& page, bool keepScrollPosition)
{
    if (!virtualDocument_) return false;
    loading_ = true;
    trackDirty_ = false;
    suppressGhost_ = true;
    gtk_text_buffer_set_text(GTK_TEXT_BUFFER(buffer_), page.text.data(),
                             static_cast<gint>(page.text.size()));
    gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(buffer_), virtualDocument_->modified() ? TRUE : FALSE);
    trackDirty_ = true;
    suppressGhost_ = false;
    loading_ = false;

    virtualPageFirstLine_ = page.firstLine;
    virtualPageLineCount_ = page.lineCount;
    virtualPageByteStart_ = page.byteStart;
    virtualPageByteLength_ = page.text.size();
    virtualPageStartsMidLine_ = page.startsMidLine;
    virtualPageContinuesLine_ = page.continuesLine;
    virtualPageLineByteStarts_ = std::move(page.lineByteStarts);
    virtualPageLoaded_ = true;
    virtualPageTruncated_ = page.truncated;
    structure_ = {};
    structDirty_ = true;
    updateFoldMarks();
    if (structureCb_) structureCb_();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view_), page.truncated ? FALSE : TRUE);
    setLineNumberBase(GTK_SOURCE_VIEW(view_), virtualPageFirstLine_);
    virtualUpdating_ = true;
    const double total = static_cast<double>(virtualDocument_->lineCount());
    const double pageSize = std::min<double>(
        static_cast<double>(VirtualTextDocument::kPageLines), total);
    gtk_adjustment_configure(virtualAdjustment_, static_cast<double>(virtualPageFirstLine_),
                             0.0, total + pageSize - 1.0, 1.0,
                             static_cast<double>(VirtualTextDocument::kPageLines), pageSize);
    virtualUpdating_ = false;
    if (!keepScrollPosition) {
        GtkAdjustment* local = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll_));
        gtk_adjustment_set_value(local, 0.0);
    }
    updateVirtualInfo();
    hideGhost();
    cursorChanged();
    scheduleStructure();
    return true;
}

void Editor::adjustVirtualMapForInsert(const GtkTextIter& where, std::string_view text)
{
    if (!virtualPageLoaded_ || text.empty() || virtualPageLineByteStarts_.empty()) return;
    const std::size_t line = static_cast<std::size_t>(std::max(0, gtk_text_iter_get_line(&where)));
    if (line >= virtualPageLineByteStarts_.size()) return;
    const std::uint64_t at = static_cast<std::uint64_t>(virtualPageLineByteStarts_[line]) +
        static_cast<std::uint64_t>(std::max(0, gtk_text_iter_get_line_index(&where)));
    std::vector<std::uint32_t> insertedStarts;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n' && at + i + 1u <= std::numeric_limits<std::uint32_t>::max())
            insertedStarts.push_back(static_cast<std::uint32_t>(at + i + 1u));
    }
    const std::size_t insertAt = std::min(line + 1u, virtualPageLineByteStarts_.size());
    virtualPageLineByteStarts_.insert(
        virtualPageLineByteStarts_.begin() + static_cast<std::ptrdiff_t>(insertAt),
        insertedStarts.begin(), insertedStarts.end());
    const std::size_t shiftFrom = insertAt + insertedStarts.size();
    for (std::size_t i = shiftFrom; i < virtualPageLineByteStarts_.size(); ++i)
        virtualPageLineByteStarts_[i] += static_cast<std::uint32_t>(text.size());
    virtualPageLineCount_ = std::max<std::uint64_t>(1u, virtualPageLineByteStarts_.size());
    virtualPageByteLength_ += text.size();
}

void Editor::adjustVirtualMapForDelete(const GtkTextIter& where, std::size_t deletedBytes,
                                       std::size_t deletedNewlines)
{
    if (!virtualPageLoaded_ || virtualPageLineByteStarts_.empty()) return;
    const std::size_t line = static_cast<std::size_t>(std::max(0, gtk_text_iter_get_line(&where)));
    const std::size_t eraseFrom = std::min(line + 1u, virtualPageLineByteStarts_.size());
    const std::size_t eraseTo = std::min(eraseFrom + deletedNewlines, virtualPageLineByteStarts_.size());
    virtualPageLineByteStarts_.erase(
        virtualPageLineByteStarts_.begin() + static_cast<std::ptrdiff_t>(eraseFrom),
        virtualPageLineByteStarts_.begin() + static_cast<std::ptrdiff_t>(eraseTo));
    const std::uint32_t shift = static_cast<std::uint32_t>(std::min<std::size_t>(
        deletedBytes, std::numeric_limits<std::uint32_t>::max()));
    for (std::size_t i = eraseFrom; i < virtualPageLineByteStarts_.size(); ++i)
        virtualPageLineByteStarts_[i] -= shift;
    virtualPageLineCount_ = std::max<std::uint64_t>(1u, virtualPageLineByteStarts_.size());
    virtualPageByteLength_ = deletedBytes > virtualPageByteLength_
        ? 0u : virtualPageByteLength_ - deletedBytes;
}

void Editor::rebuildVirtualPageMap()
{
    if (!virtualDocument_ || loading_) return;
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(GTK_TEXT_BUFFER(buffer_), &start, &end);
    gchar* text = gtk_text_buffer_get_slice(GTK_TEXT_BUFFER(buffer_), &start, &end, TRUE);
    if (!text) return;
    virtualPageLineByteStarts_.clear();
    virtualPageLineByteStarts_.push_back(0);
    const std::size_t length = std::strlen(text);
    for (std::size_t i = 0; i < length; ++i) {
        if (text[i] == '\n' && i + 1u <= std::numeric_limits<std::uint32_t>::max())
            virtualPageLineByteStarts_.push_back(static_cast<std::uint32_t>(i + 1u));
    }
    virtualPageLineCount_ = std::max<std::uint64_t>(1u, virtualPageLineByteStarts_.size());
    g_free(text);
}

bool Editor::virtualOffsetForIter(const GtkTextIter& iter, std::uint64_t& byteOffset) const
{
    if (!virtualDocument_ || !virtualPageLoaded_) return false;
    const int line = gtk_text_iter_get_line(&iter);
    if (line < 0 || static_cast<std::size_t>(line) >= virtualPageLineByteStarts_.size())
        return false;
    const int lineByte = gtk_text_iter_get_line_index(&iter);
    if (lineByte < 0) return false;
    byteOffset = virtualPageByteStart_ + virtualPageLineByteStarts_[static_cast<std::size_t>(line)] +
                 static_cast<std::uint64_t>(lineByte);
    return byteOffset <= virtualDocument_->byteSize();
}

void Editor::showVirtualError(const std::string& message)
{
    if (virtualInfo_) gtk_label_set_text(GTK_LABEL(virtualInfo_), message.c_str());
}

void Editor::updateVirtualInfo()
{
    if (!virtualDocument_) return;
    const std::uint64_t first = virtualPageFirstLine_ + 1u;
    const std::uint64_t last = virtualPageFirstLine_ + virtualPageLineCount_;
    std::string message = I18n::tr("Editor virtualizzato · modificabile") + " · " +
        I18n::tr("righe") + " " + std::to_string(first) + "–" + std::to_string(last) +
        " / " + std::to_string(virtualDocument_->lineCount());
    if (virtualDocument_->modified()) message += " · ●";
    if (virtualPageStartsMidLine_ || virtualPageContinuesLine_)
        message += " · " + I18n::tr("porzione di riga");
    if (virtualPageTruncated_)
        message += " · " + I18n::tr("pagina abbreviata: sola lettura");
    gtk_label_set_text(GTK_LABEL(virtualInfo_), message.c_str());
    gtk_widget_set_sensitive(virtualEditButton_, virtualDocument_->modified() ? TRUE : FALSE);
    gtk_widget_set_sensitive(virtualPreviousButton_,
        virtualPageFirstLine_ > 0 || virtualPageStartsMidLine_);
    gtk_widget_set_sensitive(virtualNextButton_,
        virtualPageContinuesLine_ ||
        virtualPageFirstLine_ + virtualPageLineCount_ < virtualDocument_->lineCount());
}

bool Editor::writeSnapshot(const std::string& path, GError** error) const
{
    if (virtualDocument_) {
        std::string message;
        if (virtualDocument_->writeSnapshot(path, message)) return true;
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, message.c_str());
        return false;
    }
    return writeBufferInChunks(GTK_TEXT_BUFFER(buffer_), path, G_FILE_CREATE_PRIVATE, error);
}

bool Editor::loadSnapshot(const std::string& snapshotPath, const std::string& originalPath, bool modified)
{
    if (!loadFile(snapshotPath)) return false;

    // Il file temporaneo contiene il testo piu' recente, ma il documento deve
    // conservare il percorso e il linguaggio del file originale.
    path_ = originalPath;
    setLanguageFromPath(path_.empty() ? "untitled.cpp" : path_);
    if (virtualDocument_) {
        if (modified) virtualDocument_->markDirty();
        gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(buffer_), virtualDocument_->modified() ? TRUE : FALSE);
    } else {
        gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(buffer_), modified ? TRUE : FALSE);
    }
    return true;
}

std::string Editor::text() const
{
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(GTK_TEXT_BUFFER(buffer_), &start, &end);
    // Include TRUE: i blocchi compressi sono nascosti solo visivamente, non vanno persi.
    gchar* t = gtk_text_buffer_get_text(GTK_TEXT_BUFFER(buffer_), &start, &end, TRUE);
    std::string out = t ? t : "";
    g_free(t);
    return out;
}

void Editor::setText(const std::string& text)
{
    leaveVirtualMode();
    trackDirty_ = false;     // testo di partenza: non conta come modifica
    gtk_text_buffer_set_text(GTK_TEXT_BUFFER(buffer_), text.c_str(),
                             static_cast<gint>(text.size()));
    trackDirty_ = true;
    resetModifiedLines();
}

bool Editor::saveFileAs(const std::string& path)
{
    if (virtualDocument_) {
        std::string error;
        if (!virtualDocument_->saveTo(path, error)) {
            showVirtualError(error);
            return false;
        }
        path_ = path;
        gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(buffer_), FALSE);
        setLanguageFromPath(path_);
        reloadVirtualAt(virtualPageByteStart_, true);
        updateVirtualInfo();
        return true;
    }
    GError* err = nullptr;
    if (!writeBufferInChunks(GTK_TEXT_BUFFER(buffer_), path, G_FILE_CREATE_NONE, &err)) {
        g_clear_error(&err);
        return false;
    }

    gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(buffer_), FALSE);
    path_ = path;
    setLanguageFromPath(path);
    return true;
}

bool Editor::saveFile()
{
    if (virtualDocument_) {
        if (path_.empty()) return false;
        return saveFileAs(path_);
    }
    return !path_.empty() && saveFileAs(path_);
}

bool Editor::isModified() const
{
    if (virtualDocument_) return virtualDocument_->modified();
    return gtk_text_buffer_get_modified(GTK_TEXT_BUFFER(buffer_));
}

void Editor::markClean()
{
    if (virtualDocument_) {
        virtualDocument_->markClean();
        gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(buffer_), FALSE);
    } else {
        gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(buffer_), FALSE);
    }
}

void Editor::goTo(int line, int column)
{
    if (virtualDocument_) {
        const std::uint64_t target = static_cast<std::uint64_t>(std::max(line - 1, 0));
        if (!loadVirtualPage(target)) return;
        const int localLine = static_cast<int>(std::min<std::uint64_t>(
            target - virtualPageFirstLine_, std::numeric_limits<int>::max()));
        GtkTextIter virtualIter;
        gtk_text_buffer_get_iter_at_line_offset(GTK_TEXT_BUFFER(buffer_), &virtualIter,
                                                 localLine, std::max(column - 1, 0));
        gtk_text_buffer_place_cursor(GTK_TEXT_BUFFER(buffer_), &virtualIter);
        gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(view_),
            gtk_text_buffer_get_insert(GTK_TEXT_BUFFER(buffer_)), 0.1, TRUE, 0.0, 0.5);
        return;
    }
    auto* tb = GTK_TEXT_BUFFER(buffer_);
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_line_offset(tb, &it, std::max(line - 1, 0), std::max(column - 1, 0));
    gtk_text_buffer_place_cursor(tb, &it);
    gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(view_), gtk_text_buffer_get_insert(tb),
                                 0.1, TRUE, 0.0, 0.5);
}

// --- Errori -----------------------------------------------------------------
void Editor::clearErrorMarks()
{
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(GTK_TEXT_BUFFER(buffer_), &s, &e);
    gtk_source_buffer_remove_source_marks(buffer_, &s, &e, "error");
}

void Editor::addErrorMark(int line)
{
    int localLine = std::max(line - 1, 0);
    if (virtualDocument_) {
        const std::uint64_t global = static_cast<std::uint64_t>(localLine);
        if (global < virtualPageFirstLine_ ||
            global >= virtualPageFirstLine_ + virtualPageLineCount_) return;
        localLine = static_cast<int>(global - virtualPageFirstLine_);
    }
    GtkTextIter it;
    if (!gtk_text_buffer_get_iter_at_line(GTK_TEXT_BUFFER(buffer_), &it, localLine)) return;
    gtk_source_buffer_create_source_mark(buffer_, nullptr, "error", &it);
}

// --- Cursore ----------------------------------------------------------------
void Editor::cursorChanged()
{
    revealCursor();
    if (cursorCb_) {
        GtkTextIter it;
        auto* tb = GTK_TEXT_BUFFER(buffer_);
        gtk_text_buffer_get_iter_at_mark(tb, &it, gtk_text_buffer_get_insert(tb));
        const int globalLine = static_cast<int>(std::min<std::uint64_t>(
            virtualDocument_ ? virtualPageFirstLine_ + static_cast<std::uint64_t>(gtk_text_iter_get_line(&it)) + 1u
                             : static_cast<std::uint64_t>(gtk_text_iter_get_line(&it)) + 1u,
            static_cast<std::uint64_t>(std::numeric_limits<int>::max())));
        cursorCb_(globalLine, gtk_text_iter_get_line_offset(&it) + 1);
    }
    updateGhost();
}

// --- Testo grigio -----------------------------------------------------------
void Editor::setGhostEnabled(bool on)
{
    ghostEnabled_ = on;
    if (!on) hideGhost(); else updateGhost();
}

void Editor::hideGhost()
{
    if (ghostVisible_) {
        gtk_widget_set_visible(ghost_, FALSE);
        ghostVisible_ = false;
    }
    ghostText_.clear();
}

std::string Editor::findSuggestion(const std::string& prefix) const
{
    // La finestra è limitata a 8192 caratteri. Una tabella hash a capacità
    // fissa evita unordered_map, nodi, allocazioni per parola e copie di stringhe
    // durante la digitazione. Gli offset a 16 bit bastano (UTF-8: max 4 byte
    // per carattere, quindi meno di 32768 byte nella finestra).
    struct Entry {
        std::uint32_t hash = 0;
        std::uint16_t begin = 0;
        std::uint16_t length = 0; // zero = slot libero
        std::uint16_t count = 0;
    };
    constexpr std::size_t kSlots = 2048; // potenza di due per il probing
    static_assert((kSlots & (kSlots - 1)) == 0);
    std::array<Entry, kSlots> table{};

    auto* tb = GTK_TEXT_BUFFER(buffer_);
    GtkTextIter cursor;
    gtk_text_buffer_get_iter_at_mark(tb, &cursor, gtk_text_buffer_get_insert(tb));
    GtkTextIter begin = cursor;
    GtkTextIter end = cursor;
    gtk_text_iter_backward_chars(&begin, kSuggestionWindowCharacters);
    gtk_text_iter_forward_chars(&end, kSuggestionWindowCharacters);

    gchar* localText = gtk_text_buffer_get_text(tb, &begin, &end, FALSE);
    const std::string_view src = localText ? std::string_view(localText) : std::string_view{};
    const std::string_view wanted(prefix);

    auto hashWord = [](std::string_view word) {
        std::uint32_t h = 2166136261u;
        for (unsigned char c : word) { h ^= c; h *= 16777619u; }
        return h ? h : 1u;
    };

    // Conta soltanto parole che possono completare il prefisso richiesto.
    std::size_t i = 0;
    while (i < src.size()) {
        const unsigned char ch = static_cast<unsigned char>(src[i]);
        if (std::isalpha(ch) || ch == '_') {
            const std::size_t b = i++;
            while (i < src.size()) {
                const unsigned char c = static_cast<unsigned char>(src[i]);
                if (!std::isalnum(c) && c != '_') break;
                ++i;
            }
            const std::size_t length = i - b;
            if (length > wanted.size() && src.substr(b, wanted.size()) == wanted &&
                b <= std::numeric_limits<std::uint16_t>::max() &&
                length <= std::numeric_limits<std::uint16_t>::max()) {
                const std::string_view word = src.substr(b, length);
                const std::uint32_t hash = hashWord(word);
                std::size_t slot = hash & (kSlots - 1);
                for (std::size_t probe = 0; probe < kSlots; ++probe) {
                    Entry& entry = table[slot];
                    if (entry.length == 0) {
                        entry.hash = hash;
                        entry.begin = static_cast<std::uint16_t>(b);
                        entry.length = static_cast<std::uint16_t>(length);
                        entry.count = 1;
                        break;
                    }
                    if (entry.hash == hash && entry.length == length &&
                        src.compare(entry.begin, entry.length, word) == 0) {
                        if (entry.count != std::numeric_limits<std::uint16_t>::max())
                            ++entry.count;
                        break;
                    }
                    slot = (slot + 1) & (kSlots - 1);
                }
            }
        } else {
            ++i;
        }
    }

    std::string_view best;
    std::uint16_t bestScore = 0;
    bool hasBest = false;
    auto consider = [&](std::string_view word, std::uint16_t score) {
        if (word.size() <= wanted.size() || word.substr(0, wanted.size()) != wanted)
            return;
        if (!hasBest || score > bestScore ||
            (score == bestScore && (word.size() < best.size() ||
             (word.size() == best.size() && word < best)))) {
            best = word;
            bestScore = score;
            hasBest = true;
        }
    };

    for (const Entry& entry : table) {
        if (entry.length)
            consider(src.substr(entry.begin, entry.length), entry.count);
    }

    GtkSourceLanguage* lang = gtk_source_buffer_get_language(buffer_);
    for (const char* keyword : keywordsFor(lang ? gtk_source_language_get_id(lang) : nullptr))
        consider(keyword, 0);

    std::string result = hasBest ? std::string(best.substr(wanted.size())) : std::string{};
    g_free(localText);
    return result;
}

void Editor::updateGhost()
{
    if (suppressGhost_ || !ghostEnabled_ || vimIm_ || !gtk_widget_has_focus(view_)) {
        hideGhost();
        return;
    }

    auto* tb = GTK_TEXT_BUFFER(buffer_);
    if (gtk_text_buffer_get_has_selection(tb)) { hideGhost(); return; }

    GtkTextIter cur;
    gtk_text_buffer_get_iter_at_mark(tb, &cur, gtk_text_buffer_get_insert(tb));

    // Il cursore deve stare a fine parola
    if (!gtk_text_iter_is_end(&cur) && isWordChar(gtk_text_iter_get_char(&cur))) {
        hideGhost();
        return;
    }

    GtkTextIter start = cur;
    while (gtk_text_iter_backward_char(&start)) {
        if (!isWordChar(gtk_text_iter_get_char(&start))) {
            gtk_text_iter_forward_char(&start);
            break;
        }
    }

    gchar* p = gtk_text_buffer_get_text(tb, &start, &cur, FALSE);
    const std::string prefix = p ? p : "";
    g_free(p);

    const bool ascii = std::all_of(prefix.begin(), prefix.end(),
                                   [](unsigned char c) { return c < 0x80; });
    if (prefix.size() < 2 || !ascii || std::isdigit(static_cast<unsigned char>(prefix[0]))) {
        hideGhost();
        return;
    }

    const std::string suffix = findSuggestion(prefix);
    if (suffix.empty()) { hideGhost(); return; }

    ghostText_ = suffix;
    gtk_label_set_text(GTK_LABEL(ghost_), suffix.c_str());

    GdkRectangle rect;
    gtk_text_view_get_iter_location(GTK_TEXT_VIEW(view_), &cur, &rect);
    gtk_text_view_move_overlay(GTK_TEXT_VIEW(view_), ghost_, rect.x, rect.y);
    gtk_widget_set_visible(ghost_, TRUE);
    ghostVisible_ = true;
}

bool Editor::acceptGhost()
{
    if (!ghostVisible_ || ghostText_.empty()) return false;

    const std::string add = ghostText_;
    suppressGhost_ = true;
    gtk_text_buffer_insert_at_cursor(GTK_TEXT_BUFFER(buffer_), add.c_str(),
                                     static_cast<gint>(add.size()));
    suppressGhost_ = false;
    hideGhost();
    return true;
}

bool Editor::onKey(guint keyval, GdkModifierType state)
{
    const guint mods = static_cast<guint>(state) &
        (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SHIFT_MASK | GDK_META_MASK | GDK_SUPER_MASK);
    if (virtualDocument_) {
        if ((mods & (GDK_CONTROL_MASK | GDK_META_MASK)) && !(mods & GDK_ALT_MASK)) {
            if ((keyval == GDK_KEY_z || keyval == GDK_KEY_Z) && !(mods & GDK_SHIFT_MASK)) {
                undo();
                return TRUE;
            }
            if ((keyval == GDK_KEY_y || keyval == GDK_KEY_Y) ||
                ((keyval == GDK_KEY_z || keyval == GDK_KEY_Z) && (mods & GDK_SHIFT_MASK))) {
                redo();
                return TRUE;
            }
        }
        if (keyval == GDK_KEY_Page_Down || keyval == GDK_KEY_space) {
            const auto nextByte = virtualPageByteStart_ + virtualPageByteLength_;
            if (virtualPageContinuesLine_ && nextByte < virtualDocument_->byteSize())
                loadVirtualWindow(nextByte);
            else {
                const auto nextLine = virtualPageFirstLine_ + virtualPageLineCount_;
                if (nextLine < virtualDocument_->lineCount()) loadVirtualPage(nextLine);
            }
            return TRUE;
        }
        if (keyval == GDK_KEY_Page_Up || keyval == GDK_KEY_BackSpace) {
            if (virtualPageStartsMidLine_ && virtualPageByteStart_ > 0) {
                const auto previous = virtualPageByteStart_ > VirtualTextDocument::kPageBytes
                    ? virtualPageByteStart_ - VirtualTextDocument::kPageBytes : 0u;
                loadVirtualWindow(previous);
            } else if (virtualPageFirstLine_ > 0) {
                const auto previous = virtualPageFirstLine_ > VirtualTextDocument::kPageLines
                    ? virtualPageFirstLine_ - VirtualTextDocument::kPageLines : 0u;
                loadVirtualPage(previous);
            }
            return TRUE;
        }
        return false;
    }
    // Ctrl+Y = ripeti (in modalità Vim i tasti li gestisce Vim)
    if (!vimIm_ && (keyval == GDK_KEY_y || keyval == GDK_KEY_Y) &&
        (static_cast<guint>(state) & (GDK_CONTROL_MASK | GDK_META_MASK)) && !(static_cast<guint>(state) & GDK_SHIFT_MASK)) {
        redo();
        return true;
    }
    if (!ghostVisible_) return false;

    if (keyval == GDK_KEY_Tab && mods == 0) return acceptGhost();
    if (keyval == GDK_KEY_Escape) { hideGhost(); return true; }
    return false;
}

// --- Vim --------------------------------------------------------------------
void Editor::setVimEnabled(bool on)
{
    if (on == (vimIm_ != nullptr)) return;

    if (on) {
        hideGhost();
        vimIm_  = gtk_source_vim_im_context_new();
        vimKey_ = gtk_event_controller_key_new();
        gtk_event_controller_key_set_im_context(GTK_EVENT_CONTROLLER_KEY(vimKey_), vimIm_);
        gtk_event_controller_set_propagation_phase(vimKey_, GTK_PHASE_CAPTURE);
        gtk_im_context_set_client_widget(vimIm_, view_);
        gtk_widget_add_controller(view_, vimKey_);   // il widget ne diventa proprietario

        auto status = +[](GObject*, GParamSpec*, gpointer d) {
            static_cast<Editor*>(d)->vimStatusChanged();
        };
        g_signal_connect(vimIm_, "notify::command-bar-text", G_CALLBACK(status), this);
        g_signal_connect(vimIm_, "notify::command-text",     G_CALLBACK(status), this);
        g_signal_connect(vimIm_, "execute-command",
            G_CALLBACK(+[](GtkSourceVimIMContext*, const char* cmd, gpointer d) -> gboolean {
                return static_cast<Editor*>(d)->vimCommand(cmd) ? TRUE : FALSE;
            }), this);
        g_signal_connect(vimIm_, "write",
            G_CALLBACK(+[](GtkSourceVimIMContext*, GtkSourceView*, const char*, gpointer d) {
                static_cast<Editor*>(d)->vimWrite();
            }), this);
        g_signal_connect(vimIm_, "edit",
            G_CALLBACK(+[](GtkSourceVimIMContext*, GtkSourceView*, const char* path, gpointer d) {
                static_cast<Editor*>(d)->vimEdit(path);
            }), this);
    } else {
        g_signal_handlers_disconnect_by_data(vimIm_, this);
        gtk_widget_remove_controller(view_, vimKey_);
        vimKey_ = nullptr;
        gtk_im_context_set_client_widget(vimIm_, nullptr);
        g_object_unref(vimIm_);
        vimIm_ = nullptr;
        if (vimStatusCb_) vimStatusCb_("");
    }
}

void Editor::vimStatusChanged()
{
    if (!vimIm_ || !vimStatusCb_) return;
    auto* im = GTK_SOURCE_VIM_IM_CONTEXT(vimIm_);
    const char* bar = gtk_source_vim_im_context_get_command_bar_text(im);
    const char* cmd = gtk_source_vim_im_context_get_command_text(im);
    vimStatusCb_((bar && *bar) ? bar : (cmd ? cmd : ""));
}

bool Editor::vimCommand(const char* cmd)
{
    return cmd && vimCmdCb_ && vimCmdCb_(cmd);
}

void Editor::vimWrite() { if (vimWriteCb_) vimWriteCb_(); }

void Editor::vimEdit(const char* path)
{
    if (path && *path && vimEditCb_) vimEditCb_(path);
}

std::string Editor::selectedText() const
{
    GtkTextIter start, end;
    if (!gtk_text_buffer_get_selection_bounds(GTK_TEXT_BUFFER(buffer_), &start, &end))
        return {};

    // La selezione puo' essere enorme: recupera al massimo 200 caratteri,
    // invece di copiare tutta la selezione e troncarla solo dopo.
    GtkTextIter boundedEnd = start;
    gtk_text_iter_forward_chars(&boundedEnd, 200);
    if (gtk_text_iter_compare(&boundedEnd, &end) > 0) boundedEnd = end;

    gchar* t = gtk_text_buffer_get_text(GTK_TEXT_BUFFER(buffer_), &start, &boundedEnd, FALSE);
    std::string out = t ? t : "";
    g_free(t);
    return out;
}

// --- Annulla / ripeti -------------------------------------------------------
void Editor::undo()
{
    if (virtualDocument_) {
        const std::uint64_t anchor = virtualPageByteStart_;
        std::string error;
        if (!virtualDocument_->undo(error)) { if (!error.empty()) showVirtualError(error); return; }
        reloadVirtualAt(anchor, true);
        gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(buffer_), virtualDocument_->modified() ? TRUE : FALSE);
        undoChanged();
        return;
    }
    if (canUndo()) gtk_text_buffer_undo(GTK_TEXT_BUFFER(buffer_));
}

void Editor::redo()
{
    if (virtualDocument_) {
        const std::uint64_t anchor = virtualPageByteStart_;
        std::string error;
        if (!virtualDocument_->redo(error)) { if (!error.empty()) showVirtualError(error); return; }
        reloadVirtualAt(anchor, true);
        gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(buffer_), virtualDocument_->modified() ? TRUE : FALSE);
        undoChanged();
        return;
    }
    if (canRedo()) gtk_text_buffer_redo(GTK_TEXT_BUFFER(buffer_));
}

bool Editor::canUndo() const
{
    return virtualDocument_ ? virtualDocument_->canUndo()
                            : gtk_text_buffer_get_can_undo(GTK_TEXT_BUFFER(buffer_));
}

bool Editor::canRedo() const
{
    return virtualDocument_ ? virtualDocument_->canRedo()
                            : gtk_text_buffer_get_can_redo(GTK_TEXT_BUFFER(buffer_));
}

// --- Cerca / sostituisci ----------------------------------------------------
void Editor::searchSet(const std::string& text, bool caseSensitive, bool regex, bool wholeWord)
{
    if (virtualDocument_) {
        virtualSearchText_ = text;
        virtualSearchCaseSensitive_ = caseSensitive;
        virtualSearchWholeWord_ = wholeWord;
        virtualSearchRegex_ = regex;
        virtualSearchError_ = regex; // the streaming engine currently supports literal UTF-8 search
        if (searchCb_) searchCb_();
        return;
    }

    if (text.empty()) {
        if (!searchCtx_) return;
        gtk_source_search_context_set_highlight(searchCtx_, FALSE);
        g_signal_handlers_disconnect_by_data(searchCtx_, this);
        g_object_unref(searchCtx_);
        searchCtx_ = nullptr;
        g_clear_object(&searchSettings_);
        if (searchCb_) searchCb_();
        return;
    }

    ensureSearchContext();
    gtk_source_search_settings_set_search_text(searchSettings_, text.c_str());
    gtk_source_search_settings_set_case_sensitive(searchSettings_, caseSensitive);
    gtk_source_search_settings_set_regex_enabled(searchSettings_, regex);
    gtk_source_search_settings_set_at_word_boundaries(searchSettings_, wholeWord);
    gtk_source_search_context_set_highlight(searchCtx_, TRUE);
}

bool Editor::virtualSearchAndSelect(bool backward, bool includeCurrent)
{
    if (!virtualDocument_ || virtualSearchText_.empty() || virtualSearchError_) return false;
    GtkTextIter cursorIter, startIter, endIter;
    auto* tb = GTK_TEXT_BUFFER(buffer_);
    std::uint64_t cursorByte = 0;
    if (gtk_text_buffer_get_selection_bounds(tb, &startIter, &endIter)) {
        if (!virtualOffsetForIter(backward ? startIter : endIter, cursorByte)) return false;
    } else {
        gtk_text_buffer_get_iter_at_mark(tb, &cursorIter, gtk_text_buffer_get_insert(tb));
        if (!virtualOffsetForIter(cursorIter, cursorByte)) cursorByte = virtualPageByteStart_;
        if (!includeCurrent && !backward && cursorByte < virtualDocument_->byteSize()) ++cursorByte;
    }

    std::uint64_t found = 0;
    std::string error;
    if (!virtualDocument_->findNext(virtualSearchText_, cursorByte,
            virtualSearchCaseSensitive_, virtualSearchWholeWord_, backward, found, error)) {
        if (!error.empty()) showVirtualError(error);
        return false;
    }

    if (!virtualPageLoaded_ || found < virtualPageByteStart_ ||
        found >= virtualPageByteStart_ + virtualPageByteLength_)
        if (!loadVirtualWindow(found)) return false;
    const std::uint64_t localByte = found - virtualPageByteStart_;
    GtkTextIter pageStartIter, pageEndIter;
    gtk_text_buffer_get_bounds(tb, &pageStartIter, &pageEndIter);
    gchar* visible = gtk_text_buffer_get_slice(tb, &pageStartIter, &pageEndIter, TRUE);
    if (!visible) return false;
    const std::size_t visibleBytes = std::strlen(visible);
    if (localByte + virtualSearchText_.size() > visibleBytes) {
        g_free(visible);
        showVirtualError(I18n::tr("Il risultato attraversa il limite della pagina virtuale"));
        return false;
    }
    const int firstChar = static_cast<int>(g_utf8_strlen(visible, static_cast<gssize>(localByte)));
    const int matchChars = static_cast<int>(g_utf8_strlen(
        virtualSearchText_.data(), static_cast<gssize>(virtualSearchText_.size())));
    g_free(visible);
    GtkTextIter matchStart, matchEnd;
    gtk_text_buffer_get_iter_at_offset(tb, &matchStart, firstChar);
    gtk_text_buffer_get_iter_at_offset(tb, &matchEnd, firstChar + matchChars);
    gtk_text_buffer_select_range(tb, &matchStart, &matchEnd);
    gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(view_), gtk_text_buffer_get_insert(tb),
                                 0.1, TRUE, 0.0, 0.5);
    return true;
}

bool Editor::searchNext(bool backward, bool includeCurrent)
{
    if (virtualDocument_) return virtualSearchAndSelect(backward, includeCurrent);
    if (!searchCtx_) return false;

    auto* tb = GTK_TEXT_BUFFER(buffer_);
    GtkTextIter s, e, ms, me;
    gboolean wrapped = FALSE;
    if (!gtk_text_buffer_get_selection_bounds(tb, &s, &e)) {
        gtk_text_buffer_get_iter_at_mark(tb, &s, gtk_text_buffer_get_insert(tb));
        e = s;
    }

    const gboolean found = backward
        ? gtk_source_search_context_backward(searchCtx_, &s, &ms, &me, &wrapped)
        : gtk_source_search_context_forward(searchCtx_, includeCurrent ? &s : &e, &ms, &me, &wrapped);
    if (found) {
        gtk_text_buffer_select_range(tb, &me, &ms);
        gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(view_), gtk_text_buffer_get_insert(tb),
                                     0.1, TRUE, 0.0, 0.5);
        return true;
    }
    return false;
}

bool Editor::replaceCurrent(const std::string& replacement)
{
    if (virtualDocument_) {
        if (virtualSearchRegex_ || virtualSearchText_.empty()) return false;
        GtkTextIter start, end;
        if (!gtk_text_buffer_get_selection_bounds(GTK_TEXT_BUFFER(buffer_), &start, &end))
            return searchNext(false, true);
        std::uint64_t first = 0, last = 0;
        if (!virtualOffsetForIter(start, first) || !virtualOffsetForIter(end, last) || last < first)
            return false;
        if (last - first != virtualSearchText_.size()) return searchNext(false, true);
        std::string current;
        std::string error;
        if (!virtualDocument_->readRange(first, last - first, current, error))
            return searchNext(false, true);
        if (virtualSearchCaseSensitive_) {
            if (current != virtualSearchText_) return searchNext(false, true);
        } else {
            auto lowerAscii = [](unsigned char c) { return static_cast<unsigned char>(std::tolower(c)); };
            if (current.size() != virtualSearchText_.size() ||
                !std::equal(current.begin(), current.end(), virtualSearchText_.begin(),
                    [&](char a, char b) { return lowerAscii(static_cast<unsigned char>(a)) ==
                                                 lowerAscii(static_cast<unsigned char>(b)); }))
                return searchNext(false, true);
        }
        if (!virtualDocument_->replace(first, last - first, replacement, error)) {
            showVirtualError(error);
            return false;
        }
        reloadVirtualAt(first);
        undoChanged();
        searchUpdated();
        return true;
    }
    if (!searchCtx_) return false;
    auto* tb = GTK_TEXT_BUFFER(buffer_);
    GtkTextIter s, e;
    if (gtk_text_buffer_get_selection_bounds(tb, &s, &e) &&
        gtk_source_search_context_get_occurrence_position(searchCtx_, &s, &e) > 0) {
        GError* err = nullptr;
        gtk_source_search_context_replace(searchCtx_, &s, &e, replacement.c_str(),
                                          static_cast<gint>(replacement.size()), &err);
        g_clear_error(&err);
        return searchNext(false);
    }
    return searchNext(false, true);
}

int Editor::replaceAll(const std::string& replacement)
{
    if (virtualDocument_) {
        if (virtualSearchRegex_ || virtualSearchText_.empty()) return 0;
        std::string error;
        const std::uint64_t anchor = virtualPageByteStart_;
        const int count = virtualDocument_->replaceAll(virtualSearchText_, replacement,
            virtualSearchCaseSensitive_, virtualSearchWholeWord_, error);
        if (!error.empty()) showVirtualError(error);
        reloadVirtualAt(anchor);
        undoChanged();
        searchUpdated();
        return count;
    }
    if (!searchCtx_) return 0;
    GError* err = nullptr;
    const guint n = gtk_source_search_context_replace_all(searchCtx_, replacement.c_str(),
                                                          static_cast<gint>(replacement.size()), &err);
    g_clear_error(&err);
    return static_cast<int>(n);
}

void Editor::searchStatus(int& position, int& total) const
{
    if (virtualDocument_) { position = 0; total = virtualSearchText_.empty() ? 0 : -1; return; }
    if (!searchCtx_) { position = 0; total = 0; return; }
    total = gtk_source_search_context_get_occurrences_count(searchCtx_);
    position = 0;

    GtkTextIter s, e;
    if (gtk_text_buffer_get_selection_bounds(GTK_TEXT_BUFFER(buffer_), &s, &e))
        position = std::max(gtk_source_search_context_get_occurrence_position(searchCtx_, &s, &e), 0);
}

bool Editor::searchHasError() const
{
    if (virtualDocument_) return virtualSearchError_;
    if (!searchCtx_) return false;
    GError* err = gtk_source_search_context_get_regex_error(searchCtx_);
    if (!err) return false;
    g_error_free(err);
    return true;
}

int Editor::lineCount() const
{
    if (virtualDocument_)
        return static_cast<int>(std::min<std::uint64_t>(virtualDocument_->lineCount(),
                                                        static_cast<std::uint64_t>(std::numeric_limits<int>::max())));
    return gtk_text_buffer_get_line_count(GTK_TEXT_BUFFER(buffer_));
}

void Editor::resetModifiedLines()
{
    if (virtualDocument_) {
        trackLineDiffs_ = false;
        dirtyFlags_.clear();
        return;
    }
    const int lines = lineCount();
    trackLineDiffs_ = lines <= kMaxTrackedDirtyLines;
    if (!trackLineDiffs_) {
        dirtyFlags_.clear();
        return;
    }
    dirtyFlags_.assign(static_cast<size_t>(lines), 0);
}

void Editor::resetUnsaved()
{
    if (!trackLineDiffs_) {
        dirtyFlags_.clear();
        return;
    }
    for (std::size_t i = 0; i < dirtyFlags_.size(); ++i)
        dirtyFlags_.set(i, static_cast<std::uint8_t>(dirtyFlags_.get(i) & ~kDirtySinceSave));
}

bool Editor::hasUnsavedLines() const
{
    if (virtualDocument_ || !trackLineDiffs_) return false;
    for (std::size_t i = 0; i < dirtyFlags_.size(); ++i)
        if ((dirtyFlags_.get(i) & kDirtySinceSave) != 0) return true;
    return false;
}

void Editor::textInserted(const GtkTextIter* loc, const char* text, int len)
{
    if (!trackDirty_ || !trackLineDiffs_) return;
    if (lineCount() > kMaxTrackedDirtyLines) {
        trackLineDiffs_ = false;
        dirtyFlags_.clear();
        return;
    }

    int newlines = 0;
    for (int i = 0; i < len; ++i)
        if (text[i] == '\n') ++newlines;

    const int endLine   = gtk_text_iter_get_line(loc);
    const int startLine = std::max(endLine - newlines, 0);
    if (dirtyFlags_.size() <= static_cast<size_t>(startLine))
        dirtyFlags_.resize(static_cast<size_t>(startLine) + 1, 0);

    const std::uint8_t old = dirtyFlags_.get(static_cast<size_t>(startLine));
    dirtyFlags_.insert(static_cast<size_t>(startLine) + 1u,
                       static_cast<size_t>(newlines), kDirtyBoth);
    dirtyFlags_.set(static_cast<size_t>(startLine), static_cast<std::uint8_t>(old | kDirtyBoth));
    if (newlines > 0 && insertCol_ == 0 && len > 0 && text[len - 1] == '\n')
        dirtyFlags_.set(static_cast<size_t>(endLine), old);
}

void Editor::textDeleting(const GtkTextIter* start, const GtkTextIter* end)
{
    if (!trackDirty_ || !trackLineDiffs_) return;

    const int first = gtk_text_iter_get_line(start);
    const int last  = gtk_text_iter_get_line(end);
    if (dirtyFlags_.size() <= static_cast<size_t>(first))
        dirtyFlags_.resize(static_cast<size_t>(first) + 1, 0);
    const size_t from = static_cast<size_t>(first) + 1u;
    const size_t to   = std::min(static_cast<size_t>(last) + 1u, dirtyFlags_.size());
    if (from < to) dirtyFlags_.erase(from, to - from);
    dirtyFlags_.set(static_cast<size_t>(first),
                    static_cast<std::uint8_t>(dirtyFlags_.get(static_cast<size_t>(first)) | kDirtyBoth));
}

// "righe 5-12 (8 righe); riga 20 (1 riga) · totale 9 righe"
std::string Editor::modifiedSummary(bool sinceLastSave) const
{
    if (virtualDocument_ || !trackLineDiffs_) return {};
    const std::uint8_t mask = sinceLastSave ? kDirtySinceSave : kDirtySinceOpen;
    const int lines = lineCount();

    struct Range { int a, b; };
    std::vector<Range> ranges;
    int total = 0;
    for (int i = 0; i < static_cast<int>(dirtyFlags_.size()) && i < lines; ++i) {
        if ((dirtyFlags_.get(static_cast<size_t>(i)) & mask) == 0) continue;
        ++total;
        if (!ranges.empty() && ranges.back().b == i) ranges.back().b = i + 1;   // riga consecutiva
        else ranges.push_back({i + 1, i + 1});
    }
    if (ranges.empty()) return {};

    std::string out;
    for (size_t k = 0; k < ranges.size(); ++k) {
        if (k == 6) {
            out += "; \u2026 +" + std::to_string(ranges.size() - 6) + " " + I18n::tr("gruppi");
            break;
        }
        if (k) out += "; ";
        const int n = ranges[k].b - ranges[k].a + 1;
        const std::string rowWord = I18n::tr(n == 1 ? "riga" : "righe");
        out += rowWord + " " + std::to_string(ranges[k].a);
        if (n > 1) out += "\u2013" + std::to_string(ranges[k].b);
        out += " (" + std::to_string(n) + " " + rowWord + ")";
    }
    if (ranges.size() > 1) {
        out += " \u00b7 " + I18n::tr("totale") + " " + std::to_string(total) + " " +
               I18n::tr(total == 1 ? "riga" : "righe");
    }
    return out;
}

// --- Struttura e compressione blocchi -----------------------------------------
void Editor::scheduleStructure()
{
    ++structureGeneration_;
    if (virtualDocument_ && !virtualPageLoaded_) return;
    structDirty_ = true;
    if (lowMemoryMode_ && !virtualDocument_) return;
    if (structTimer_) g_source_remove(structTimer_);
    structTimer_ = g_timeout_add(700, +[](gpointer d) -> gboolean {
        auto* self = static_cast<Editor*>(d);
        self->structTimer_ = 0;
        self->refreshStructure();
        return G_SOURCE_REMOVE;
    }, this);
}

void Editor::refreshStructure()
{
    if (structTimer_) { g_source_remove(structTimer_); structTimer_ = 0; }
    if ((lowMemoryMode_ && !virtualDocument_) || (virtualDocument_ &&
        (!virtualPageLoaded_ || virtualPageTruncated_ || virtualPageStartsMidLine_))) return;

    const int charCount = gtk_text_buffer_get_char_count(GTK_TEXT_BUFFER(buffer_));
    if (charCount > kMaxAutomaticStructureCharacters ||
        (largeDocument_ && !virtualDocument_)) {
        structDirty_ = false;
        applyStructureResult({});
        return;
    }

    GtkSourceLanguage* lang = gtk_source_buffer_get_language(buffer_);
    const Structure::Family family = Structure::familyForLanguage(
        lang ? gtk_source_language_get_id(lang) : nullptr);
    const std::uint64_t generation = structureGeneration_;
    const std::uint64_t baseLine = virtualDocument_ ? virtualPageFirstLine_ : 0;
    std::string snapshot = text(); // copia limitata alla soglia configurata sopra

    struct TaskInput {
        std::string text;
        Structure::Family family;
        std::uint64_t generation;
        std::uint64_t baseLine;
    };
    struct TaskOutput {
        Structure::Result result;
        std::uint64_t generation;
        std::uint64_t baseLine;
    };
    struct Completion {
        Editor* editor;
        std::weak_ptr<int> lifetime;
    };

    auto* input = new TaskInput{std::move(snapshot), family, generation, baseLine};
    auto* completion = new Completion{this, lifetimeToken_};
    GTask* task = g_task_new(nullptr, nullptr,
        +[](GObject*, GAsyncResult* result, gpointer userData) {
            std::unique_ptr<Completion> done(static_cast<Completion*>(userData));
            if (done->lifetime.expired()) return;
            GError* error = nullptr;
            auto* output = static_cast<TaskOutput*>(g_task_propagate_pointer(G_TASK(result), &error));
            g_clear_error(&error);
            if (!output) return;
            std::unique_ptr<TaskOutput> owned(output);
            Editor* editor = done->editor;
            if (editor->structureGeneration_ != owned->generation) return;
            if (owned->baseLine > 0) {
                for (auto& symbol : owned->result.symbols) {
                    const std::uint64_t globalLine = owned->baseLine +
                        static_cast<std::uint64_t>(std::max(symbol.line - 1, 0)) + 1u;
                    symbol.line = static_cast<std::int32_t>(std::min<std::uint64_t>(
                        globalLine, static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())));
                }
            }
            editor->structDirty_ = false;
            editor->applyStructureResult(std::move(owned->result));
        }, completion);
    g_task_set_task_data(task, input, +[](gpointer data) { delete static_cast<TaskInput*>(data); });
    g_task_run_in_thread(task,
        +[](GTask* task, gpointer, gpointer taskData, GCancellable*) {
            auto* in = static_cast<TaskInput*>(taskData);
            auto* out = new TaskOutput{
                Structure::analyze(in->text, in->family), in->generation, in->baseLine};
            g_task_return_pointer(task, out, +[](gpointer data) { delete static_cast<TaskOutput*>(data); });
        });
    g_object_unref(task);
}

void Editor::applyStructureResult(Structure::Result&& result)
{
    structure_ = std::move(result);

    // Toglie la compressione a blocchi che non esistono più (es. graffa cancellata).
    auto* tb = GTK_TEXT_BUFFER(buffer_);
    GtkTextIter it;
    gtk_text_buffer_get_start_iter(tb, &it);
    while (true) {
        if (!gtk_text_iter_starts_tag(&it, foldTag_) && !gtk_text_iter_forward_to_tag_toggle(&it, foldTag_)) break;
        if (!gtk_text_iter_starts_tag(&it, foldTag_)) continue;
        GtkTextIter end = it;
        if (!gtk_text_iter_forward_to_tag_toggle(&end, foldTag_)) gtk_text_buffer_get_end_iter(tb, &end);
        const int a = gtk_text_iter_get_offset(&it), b = gtk_text_iter_get_offset(&end);
        bool known = false;
        for (const auto& f : structure_.folds)
            if (f.hideFrom >= a && f.hideFrom < b) { known = true; break; }
        if (!known) gtk_text_buffer_remove_tag(tb, foldTag_, &it, &end);
        it = end;
    }

    updateFoldMarks();
    if (structureCb_) structureCb_();
}

bool Editor::isFolded(const Structure::Fold& f) const
{
    if (f.hideTo <= f.hideFrom) return false;
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_offset(GTK_TEXT_BUFFER(buffer_), &it, f.hideFrom);
    return gtk_text_iter_has_tag(&it, foldTag_);
}

void Editor::updateFoldMarks()
{
    auto* tb = GTK_TEXT_BUFFER(buffer_);
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(tb, &s, &e);
    gtk_source_buffer_remove_source_marks(buffer_, &s, &e, "fold-open");
    gtk_source_buffer_remove_source_marks(buffer_, &s, &e, "fold-closed");
    int hiddenUntil = -1;                     // righe fino a qui nascoste da un blocco chiuso
    for (const auto& f : structure_.folds) {
        if (f.startLine <= hiddenUntil) continue;
        if (isFolded(f)) hiddenUntil = f.endLine;
        GtkTextIter it;
        gtk_text_buffer_get_iter_at_line(tb, &it, f.startLine);
        gtk_source_buffer_create_source_mark(buffer_, nullptr, isFolded(f) ? "fold-closed" : "fold-open", &it);
    }
}

void Editor::setFolded(const Structure::Fold& f, bool fold)
{
    if (f.hideTo <= f.hideFrom) return;
    auto* tb = GTK_TEXT_BUFFER(buffer_);
    GtkTextIter a, b;
    gtk_text_buffer_get_iter_at_offset(tb, &a, f.hideFrom);
    gtk_text_buffer_get_iter_at_offset(tb, &b, f.hideTo);
    if (fold) {
        GtkTextIter cur;
        gtk_text_buffer_get_iter_at_mark(tb, &cur, gtk_text_buffer_get_insert(tb));
        if (gtk_text_iter_compare(&cur, &a) > 0 && gtk_text_iter_compare(&cur, &b) <= 0)
        {                                                // il cursore non resta nel testo nascosto
            GtkTextIter head;
            gtk_text_buffer_get_iter_at_line(tb, &head, f.startLine);
            if (!gtk_text_iter_ends_line(&head)) gtk_text_iter_forward_to_line_end(&head);
            gtk_text_buffer_place_cursor(tb, &head);
        }
        gtk_text_buffer_apply_tag(tb, foldTag_, &a, &b);
    } else {
        gtk_text_buffer_remove_tag(tb, foldTag_, &a, &b);
    }
}

void Editor::toggleFoldAtLine(int line)
{
    if (virtualDocument_ && !virtualPageLoaded_) return;
    if (structDirty_) refreshStructure();
    for (const auto& f : structure_.folds) {
        if (f.startLine != line) continue;
        setFolded(f, !isFolded(f));
        updateFoldMarks();
        return;
    }
}

void Editor::foldAll(bool fold)
{
    if (virtualDocument_ && !virtualPageLoaded_) return;
    if (structDirty_) refreshStructure();
    if (!fold) {
        auto* tb = GTK_TEXT_BUFFER(buffer_);
        GtkTextIter s, e;
        gtk_text_buffer_get_bounds(tb, &s, &e);
        gtk_text_buffer_remove_tag(tb, foldTag_, &s, &e);
    } else {
        for (const auto& f : structure_.folds) setFolded(f, true);
    }
    updateFoldMarks();
}

void Editor::foldClicked(double x, double y)
{
    if (virtualDocument_ && !virtualPageLoaded_) return;
    // Solo la colonna delle icone (a destra dei numeri) reagisce al clic
    auto* tv = GTK_TEXT_VIEW(view_);
    if (GtkWidget* g = GTK_WIDGET(gtk_source_view_get_gutter(GTK_SOURCE_VIEW(view_), GTK_TEXT_WINDOW_LEFT)))
        if (x < gtk_widget_get_width(g) - 26) return;
    int bx = 0, by = 0;
    gtk_text_view_window_to_buffer_coords(tv, GTK_TEXT_WINDOW_LEFT, static_cast<int>(x), static_cast<int>(y), &bx, &by);
    GtkTextIter it;
    gtk_text_view_get_line_at_y(tv, &it, by, nullptr);
    toggleFoldAtLine(gtk_text_iter_get_line(&it));
}

// Se il cursore finisce dentro un blocco nascosto (ricerca, "vai a riga", annulla) lo riapre
void Editor::revealCursor()
{
    if (inFoldUpdate_ || !foldTag_) return;
    auto* tb = GTK_TEXT_BUFFER(buffer_);
    GtkTextIter cur;
    gtk_text_buffer_get_iter_at_mark(tb, &cur, gtk_text_buffer_get_insert(tb));
    if (!gtk_text_iter_has_tag(&cur, foldTag_) || gtk_text_iter_starts_tag(&cur, foldTag_)) return;
    inFoldUpdate_ = true;
    GtkTextIter a = cur, b = cur;
    gtk_text_iter_backward_to_tag_toggle(&a, foldTag_);
    gtk_text_iter_forward_to_tag_toggle(&b, foldTag_);
    gtk_text_buffer_remove_tag(tb, foldTag_, &a, &b);
    inFoldUpdate_ = false;
    updateFoldMarks();
}
