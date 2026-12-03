#pragma once

#include "editor/Structure.hpp"

#include <gtk/gtk.h>

#include <functional>
#include <vector>

// Pannello "Struttura": albero di classi e funzioni del file corrente
class OutlinePanel
{
public:
    OutlinePanel();
    ~OutlinePanel();

    OutlinePanel(const OutlinePanel&) = delete;
    OutlinePanel& operator=(const OutlinePanel&) = delete;

    GtkWidget* widget() const { return root_; }

    void setSymbols(const std::vector<Structure::Symbol>& symbols);
    void onJump(std::function<void(int line)> cb) { jumpCb_ = std::move(cb); }

    // Uso interno
    void activated(guint position);
    const Structure::Symbol* symbolOf(gpointer item) const;
    GListModel* childrenOf(gpointer item) const;

private:
    GtkWidget* root_   = nullptr;
    GtkWidget* scroll_ = nullptr;
    GtkWidget* list_   = nullptr;
    GtkWidget* hint_   = nullptr;
    std::vector<Structure::Symbol> symbols_;
    std::function<void(int)> jumpCb_;
};
