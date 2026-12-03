#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>

// Finestra "Cronologia" (Ctrl+H): tutto quello che hai fatto, raggruppato per giorno,
// con ricerca. Doppio clic su una voce con un file lo riapre.
namespace HistoryDialog {

void show(GtkWindow* parent, std::function<void(const std::string& path)> openFile);

} // namespace HistoryDialog
