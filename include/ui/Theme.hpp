#pragma once

#include <gtksourceview/gtksource.h>

// Tema scuro in stile IntelliJ "Darcula"
namespace Theme {

// Da chiamare una volta, dopo l'avvio di GTK
void apply();

// Schema colori dell'editor (nullptr se non disponibile)
GtkSourceStyleScheme* styleScheme();

// Dimensione del font di editor e console, in punti (8..32)
void setFontSize(int pt);
int  fontSize();

} // namespace Theme
