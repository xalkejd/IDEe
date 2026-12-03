#pragma once
#include <gtksourceview/gtksource.h>
#include <cstdint>

// Numeri di riga che saltano le righe nascoste dalla compressione dei blocchi.
void installLineNumbers(GtkSourceView* view);
// Imposta l'offset globale usato dalla vista virtualizzata a pagine.
void setLineNumberBase(GtkSourceView* view, std::uint64_t zeroBasedLine);
