#include "ui/Theme.hpp"

#include <algorithm>
#include <string>

namespace {

constexpr const char* kStyleScheme = R"XML(<?xml version="1.0" encoding="UTF-8"?>
<style-scheme id="idee-darcula" name="IDEe Darcula" version="1.0">
  <style name="text"             foreground="#A9B7C6" background="#2B2B2B"/>
  <style name="selection"        background="#214283"/>
  <style name="cursor"           foreground="#BBBBBB"/>
  <style name="current-line"     background="#323232"/>
  <style name="line-numbers"     foreground="#606366" background="#313335"/>
  <style name="current-line-number" foreground="#A4A3A3" background="#313335"/>
  <style name="right-margin"     foreground="#323232" background="#2B2B2B"/>
  <style name="bracket-match"    foreground="#FFEF28" background="#3B514D" bold="true"/>
  <style name="bracket-mismatch" foreground="#FF6B68" underline="true"/>
  <style name="search-match"     background="#32593D"/>
  <style name="def:comment"      foreground="#808080" italic="true"/>
  <style name="def:shebang"      foreground="#808080" italic="true"/>
  <style name="def:doc-comment-element" foreground="#8A9B6E" italic="true"/>
  <style name="def:string"       foreground="#6A8759"/>
  <style name="def:character"    foreground="#6A8759"/>
  <style name="def:special-char" foreground="#CC7832"/>
  <style name="def:keyword"      foreground="#CC7832"/>
  <style name="def:statement"    foreground="#CC7832"/>
  <style name="def:type"         foreground="#CC7832"/>
  <style name="def:builtin"      foreground="#8888C6"/>
  <style name="def:preprocessor" foreground="#BBB529"/>
  <style name="def:function"     foreground="#FFC66D"/>
  <style name="def:constant"     foreground="#9876AA"/>
  <style name="def:special-constant" foreground="#CC7832"/>
  <style name="def:boolean"      foreground="#CC7832"/>
  <style name="def:decimal"      foreground="#6897BB"/>
  <style name="def:base-n-integer" foreground="#6897BB"/>
  <style name="def:floating-point" foreground="#6897BB"/>
  <style name="def:number"       foreground="#6897BB"/>
  <style name="def:operator"     foreground="#A9B7C6"/>
  <style name="def:identifier"   foreground="#A9B7C6"/>
  <style name="def:error"        foreground="#FF6B68" underline="true"/>
  <style name="def:warning"      foreground="#D5B778"/>
  <style name="def:note"         foreground="#A8C023" bold="true"/>
  <style name="def:underlined"   underline="single"/>
</style-scheme>
)XML";

constexpr const char* kCss = R"CSS(
window, .background { background-color: #3C3F41; color: #BBBBBB; }

headerbar {
  background: #3C3F41; color: #BBBBBB;
  border-bottom: 1px solid #323232; box-shadow: none; min-height: 38px;
}
headerbar button, button.flat {
  background: transparent; color: #BBBBBB; border: 1px solid transparent;
  box-shadow: none; text-shadow: none; padding: 2px 10px; min-height: 22px;
}
headerbar button:hover { background: #4C5052; }
headerbar button:active { background: #5A5E60; }
headerbar button.arrow-btn { font-size: 14pt; padding: 0 8px; }
headerbar button.run-btn  { color: #59A869; font-weight: bold; }
headerbar button.stop-btn { color: #DB5C5C; font-weight: bold; }
headerbar button.build-btn { color: #6F9FD8; }
headerbar button:disabled { opacity: 0.4; }

popover > contents, menu, .menu {
  background: #3C3F41; color: #BBBBBB; border: 1px solid #555555;
}
popovermenubar, popovermenubar > item, menubar { background: #3C3F41; color: #BBBBBB; }
popovermenubar > item:hover, popovermenubar > item:checked { background: #4C5052; }
modelbutton:hover { background: #4B6EAF; color: #FFFFFF; }

paned > separator { background: #323232; min-width: 1px; min-height: 1px; }

.sidebar { background: #3C3F41; }
.project-panel { background: #3C3F41; }
.project-panel button { min-width: 26px; min-height: 24px; padding: 0 5px; }
.panel-title {
  background: #3C3F41; color: #BBBBBB; font-weight: bold;
  padding: 4px 10px; border-bottom: 1px solid #323232;
}
.sym-badge { font-weight: bold; font-size: 8pt; min-width: 14px; padding: 0 3px; border-radius: 3px; color: #2B2B2B; }
.sym-class { background: #E5B567; } .sym-struct { background: #B58BD9; } .sym-enum { background: #6FB3D8; }
.sym-namespace { background: #9A9DA0; } .sym-function { background: #59A869; } .sym-method { background: #8AC77A; }
.sidebar listview, .sidebar listview > row { background: #3C3F41; color: #BBBBBB; }
.sidebar listview > row { padding: 1px 4px; }
.sidebar listview > row:hover { background: #4C5052; }
.sidebar listview > row:selected { background: #0D293E; color: #FFFFFF; }

notebook > header { background: #3C3F41; border-color: #323232; padding: 0; }
notebook > header > tabs > tab {
  background: #3C3F41; color: #BBBBBB; border: none;
  border-bottom: 3px solid transparent; padding: 4px 8px; min-height: 26px;
}
/* Le schede dell'editor si restringono in modo progressivo, come nel browser.
   La larghezza effettiva viene calcolata in base allo spazio disponibile. */
notebook.editor-notebook > header > tabs > tab {
  min-width: 64px; max-width: 240px; padding: 3px 4px;
}
notebook.editor-notebook > header > tabs > tab label {
  min-width: 0; padding: 0; font-size: 9pt;
}
notebook.project-notebook > header > tabs > tab { min-width: 72px; max-width: 220px; }
notebook.project-notebook > header > tabs > tab label { min-width: 0; }
notebook > header > tabs > tab:hover { background: #4C5052; }
notebook > header > tabs > tab:checked {
  background: #4E5254; color: #FFFFFF; border-bottom: 3px solid #4A88C7;
}
notebook > stack { background: #2B2B2B; }
button.tab-close {
  padding: 0 3px; min-height: 16px; min-width: 16px; border-radius: 3px;
  background: transparent; color: #8A8A8A; border: none; box-shadow: none;
}
button.tab-close:hover { background: #5E6264; color: #FFFFFF; }
label.tab-modified { color: #E5B567; }

textview.editor, textview.editor text { font-family: "JetBrains Mono", "SF Mono", "Menlo", "Cascadia Mono", "Consolas", "DejaVu Sans Mono", monospace; }
textview.output, textview.output text {
  background: #2B2B2B; color: #BBBBBB;
  font-family: "JetBrains Mono", "SF Mono", "Menlo", "Cascadia Mono", "Consolas", "DejaVu Sans Mono", monospace;
}
label.ghost {
  color: rgba(169, 183, 198, 0.38); padding: 0; margin: 0;
  font-family: "JetBrains Mono", "SF Mono", "Menlo", "Cascadia Mono", "Consolas", "DejaVu Sans Mono", monospace;
}

.statusbar {
  background: #3C3F41; color: #9A9DA0; border-top: 1px solid #323232; padding: 2px 10px;
}
.statusbar label { font-size: 9pt; }
.statusbar label.vim-tag { color: #6F9FD8; font-weight: bold; }
.statusbar label.vim-cmd { color: #E5B567; font-family: monospace; }

scrollbar { background: #303234; }
scrollbar.vertical { min-width: 13px; }
scrollbar.horizontal { min-height: 13px; }
scrollbar slider {
  background: #747A80; border: 1px solid #555B60; border-radius: 6px;
  min-width: 11px; min-height: 28px;
}
scrollbar slider:hover { background: #969DA3; }
scrollbar trough { background: #292B2D; }

.input-label { color: #9A9DA0; font-weight: bold; padding: 0 4px; }
entry { background: #45494A; color: #BBBBBB; border: 1px solid #646464; box-shadow: none; min-height: 26px; }
entry:focus-within { border-color: #4A88C7; }
dropdown > button { background: #4C5052; color: #BBBBBB; border: 1px solid #646464; box-shadow: none; }
popover.search-pop button.suggested-action { background: #365880; color: #FFFFFF; border: 1px solid #4A88C7; box-shadow: none; }
label.search-status { color: #DB5C5C; font-size: 9pt; }

search.input-label { color: #9A9DA0; font-weight: bold; padding: 0 4px; }
entry { background: #45494A; color: #BBBBBB; border: 1px solid #646464; box-shadow: none; min-height: 26px; }
searchentry:focus-within { border-color: #4A88C7; }
entry.error, searchentry.error { border-color: #DB5C5C; }
.findbar { background: #3C3F41; border-bottom: 1px solid #323232; padding: 6px 8px; }
.findbar button, .findbar togglebutton {
  background: #4C5052; color: #BBBBBB; border: 1px solid #646464; box-shadow: none;
  min-height: 22px; padding: 0 9px; }
.findbar button:hover, .findbar togglebutton:hover { background: #5A5E60; }
.findbar togglebutton:checked { background: #365880; border-color: #4A88C7; color: #FFFFFF; }
.findbar label.count { color: #9A9DA0; font-size: 9pt; min-width: 110px; padding: 0 6px; }
.history, window.history { background: #3C3F41; color: #BBBBBB; }
.history listbox, .history listbox > row { background: #2B2B2B; color: #BBBBBB; }
.history listbox > row:hover { background: #343638; }
.history listbox > row:selected { background: #0D293E; }
.hist-head { background: #3C3F41; color: #E5B567; font-weight: bold; padding: 8px 12px 4px 12px; }
.hist-time { color: #808080; font-family: monospace; }
.hist-info { color: #A8C023; }
.hist-ro { color: #808080; font-style: italic; }
.hist-kind { color: #6F9FD8; font-weight: bold; }

dialog, messagedialog, window.dialog { background: #3C3F41; color: #BBBBBB; }
)CSS";

GtkCssProvider* gFontProvider = nullptr;
int             gFontSize     = 11;
GtkSourceStyleScheme* gScheme = nullptr;

void loadCss(GtkCssProvider* p, const std::string& css)
{
#if GTK_CHECK_VERSION(4, 12, 0)
    gtk_css_provider_load_from_string(p, css.c_str());
#else
    gtk_css_provider_load_from_data(p, css.c_str(), static_cast<gssize>(css.size()));
#endif
}

void installStyleScheme()
{
    gchar* dir = g_build_filename(g_get_user_config_dir(), "idee", "styles", nullptr);
    g_mkdir_with_parents(dir, 0755);

    gchar* file = g_build_filename(dir, "idee-darcula.xml", nullptr);
    g_file_set_contents(file, kStyleScheme, -1, nullptr);
    g_free(file);

    auto* mgr = gtk_source_style_scheme_manager_get_default();
    gtk_source_style_scheme_manager_append_search_path(mgr, dir);
    gtk_source_style_scheme_manager_force_rescan(mgr);
    g_free(dir);

    gScheme = gtk_source_style_scheme_manager_get_scheme(mgr, "idee-darcula");
}

void refreshFont()
{
    const std::string pt = std::to_string(gFontSize);
    loadCss(gFontProvider,
            "textview.editor, textview.editor text, textview.output, textview.output text,"
            " label.ghost { font-size: " + pt + "pt; }");
}

} // namespace

namespace Theme {

void apply()
{
    if (auto* settings = gtk_settings_get_default())
        g_object_set(settings, "gtk-application-prefer-dark-theme", TRUE, nullptr);

    GdkDisplay* display = gdk_display_get_default();

    auto* css = gtk_css_provider_new();
    loadCss(css, kCss);
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    gFontProvider = gtk_css_provider_new();
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(gFontProvider),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    refreshFont();

    installStyleScheme();
}

GtkSourceStyleScheme* styleScheme() { return gScheme; }

void setFontSize(int pt)
{
    gFontSize = std::clamp(pt, 8, 32);
    if (gFontProvider) refreshFont();
}

int fontSize() { return gFontSize; }

} // namespace Theme
