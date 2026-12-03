#pragma once

#include <glib.h>
#include <gtk/gtk.h>

#include <functional>
#include <utility>

// Piccoli aiuti per collegare lambda C++ ai segnali GTK
namespace app_util {

inline gboolean idleThunk(gpointer d)
{
    auto* f = static_cast<std::function<void()>*>(d);
    (*f)();
    delete f;
    return G_SOURCE_REMOVE;
}

// Esegue fn nel thread GTK (anche se chiamata da un altro thread o dentro un segnale)
inline void postToUi(std::function<void()> fn)
{
    g_idle_add(idleThunk, new std::function<void()>(std::move(fn)));
}

inline void destroyFn(gpointer d, GClosure*)
{
    delete static_cast<std::function<void()>*>(d);
}

inline void connectClicked(GtkWidget* w, std::function<void()> fn)
{
    g_signal_connect_data(
        w, "clicked",
        G_CALLBACK(+[](GtkButton*, gpointer d) {
            (*static_cast<std::function<void()>*>(d))();
        }),
        new std::function<void()>(std::move(fn)), destroyFn, static_cast<GConnectFlags>(0));
}

} // namespace app_util
