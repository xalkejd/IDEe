#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>

// Pulsante "lente + www": apre un riquadro per cercare sul web
// con il motore di ricerca preferito.
class WebSearch
{
public:
    WebSearch();
    ~WebSearch();

    WebSearch(const WebSearch&) = delete;
    WebSearch& operator=(const WebSearch&) = delete;

    GtkWidget* button() const { return button_; }

    // Motore preferito (nome mostrato nell'elenco) e modello per quello personalizzato
    void        setEngine(const std::string& name);
    std::string engine() const;
    void        setCustomTemplate(const std::string& url);
    std::string customTemplate() const;

    // Apre il riquadro, con del testo già inserito (es. la selezione dell'editor)
    void open(const std::string& text = {});

    void onSearch(std::function<void(const std::string& query, const std::string& engine)> cb)
    { searchCb_ = std::move(cb); }
    void onSettingsChanged(std::function<void()> cb) { changedCb_ = std::move(cb); }

    // Uso interno
    void submit();
    void engineChanged();

private:
    GtkWidget* button_   = nullptr;
    GtkWidget* popover_  = nullptr;
    GtkWidget* dropdown_ = nullptr;
    GtkWidget* entry_    = nullptr;
    GtkWidget* custom_   = nullptr;
    GtkWidget* status_   = nullptr;
    std::function<void()> changedCb_;
    std::function<void(const std::string&, const std::string&)> searchCb_;
};
