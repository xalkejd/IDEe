#pragma once

#include <optional>
#include <string>
#include <vector>

// Logica pura (senza GTK) dei suggerimenti in testo grigio:
// parole già presenti nel documento + parole chiave del linguaggio + piccoli snippet.
class Suggester
{
public:
    Suggester();

    void setLanguageFromPath(const std::string& path);

    // text = intero documento, offset = posizione del cursore in byte.
    // Restituisce solo la parte da aggiungere dopo il cursore.
    std::optional<std::string> suggest(const std::string& text, size_t offset) const;

private:
    struct Snippet
    {
        std::string trigger;
        std::string body;
    };

    std::vector<std::string> keywords_;
    std::vector<Snippet>     snippets_;
};
