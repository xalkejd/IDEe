#pragma once

#include "editor/Editor.hpp"

#include <gtk/gtk.h>

#include <functional>
#include <string>

// Barra "Trova e sostituisci" (Ctrl+F) sopra l'editor, come in IntelliJ / VS Code
class FindBar
{
public:
    struct Hooks
    {
        std::function<Editor*()> current;   // editor della scheda attiva
        std::function<void()>    closed;    // la barra è stata chiusa
    };

    explicit FindBar(Hooks hooks);
    ~FindBar();

    FindBar(const FindBar&) = delete;
    FindBar& operator=(const FindBar&) = delete;

    GtkWidget* widget() const { return root_; }
    bool       visible() const;

    void show(const std::string& prefill = {});
    void hide();
    void reapply();          // riapplica la ricerca all'editor corrente (cambio scheda)
    void updateStatus();     // "3 di 12"

    // Uso interno
    void searchChanged();
    void next(bool backward);
    void replaceOne();
    void replaceEverything();

private:
    std::string text() const;
    std::string replacement() const;
    void        applyTo(Editor* ed) const;

    Hooks      hooks_;
    GtkWidget* root_    = nullptr;
    GtkWidget* find_    = nullptr;
    GtkWidget* replace_ = nullptr;
    GtkWidget* replaceButton_ = nullptr;
    GtkWidget* replaceAllButton_ = nullptr;
    GtkWidget* count_   = nullptr;
    GtkWidget* caseBtn_ = nullptr;
    GtkWidget* wordBtn_ = nullptr;
    GtkWidget* regexBtn_ = nullptr;
};
