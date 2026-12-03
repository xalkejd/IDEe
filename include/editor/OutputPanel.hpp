#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>

// Console in sola lettura per output di compilazione ed esecuzione.
// Le righe "file:riga:colonna:" (gcc, javac) e File "...", line N (Python) sono cliccabili.
class OutputPanel
{
public:
    struct Location
    {
        std::string path;
        int         line = 0;
        int         col  = 1;
        size_t      begin = 0;   // intervallo del link nella riga (byte)
        size_t      end   = 0;
    };

    // true se la riga contiene una posizione nel codice
    static bool parseLocation(const std::string& line, Location& out);

    OutputPanel();
    ~OutputPanel();

    OutputPanel(const OutputPanel&) = delete;
    OutputPanel& operator=(const OutputPanel&) = delete;

    GtkWidget* widget() const { return root_; }

    void append(const std::string& text, bool isError = false);
    void clear();
    void setTitle(const std::string& title);
    void setInputEnabled(bool enabled);
    void onInput(std::function<void(const std::string&)> cb) { inputCb_ = std::move(cb); }
    void onCloseInput(std::function<void()> cb) { closeInputCb_ = std::move(cb); }

    void onLocationClicked(std::function<void(const Location&)> cb) { clickCb_ = std::move(cb); }

    // Uso interno
    bool linkAt(double x, double y, GtkTextIter* iter) const;
    void clicked(double x, double y);
    void hover(double x, double y);

private:
    void sendInputLine();

    GtkWidget*     root_    = nullptr;
    GtkWidget*     title_   = nullptr;
    GtkWidget*     scroll_  = nullptr;
    GtkWidget*     view_    = nullptr;
    GtkWidget*     inputEntry_ = nullptr;
    GtkWidget*     sendButton_ = nullptr;
    GtkWidget*     eofButton_ = nullptr;
    GtkTextBuffer* buffer_  = nullptr;
    GtkTextTag*    errorTag_ = nullptr;
    GtkTextTag*    linkTag_  = nullptr;
    GtkTextMark*   endMark_  = nullptr;
    std::function<void(const Location&)> clickCb_;
    std::function<void(const std::string&)> inputCb_;
    std::function<void()> closeInputCb_;
};
