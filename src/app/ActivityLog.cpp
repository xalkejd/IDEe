#include "app/ActivityLog.hpp"

#include <glib.h>
#include <glib/gstdio.h>

#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <utility>

namespace {

constexpr size_t kMaxEntries = 5000;

std::string clean(std::string s)
{
    for (char& c : s)
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    return s;
}

ActivityKind parseKind(std::string_view value)
{
    if (value == "Avvio" || value == "Started") return ActivityKind::Startup;
    if (value == "Nuova scheda" || value == "New tab") return ActivityKind::NewTab;
    if (value == "Aperto" || value == "Opened") return ActivityKind::Opened;
    if (value == "Chiuso" || value == "Closed") return ActivityKind::Closed;
    if (value == "Progetto" || value == "Project") return ActivityKind::Project;
    if (value == "Salvato" || value == "Saved") return ActivityKind::Saved;
    if (value == "Eseguito" || value == "Ran") return ActivityKind::Run;
    if (value == "Compilato" || value == "Built") return ActivityKind::Built;
    if (value == "Errore" || value == "Error") return ActivityKind::Error;
    if (value == "Ricerca web" || value == "Web search") return ActivityKind::WebSearch;
    return ActivityKind::Unknown;
}

std::string toLine(const ActivityEntry& e)
{
    return std::to_string(static_cast<long long>(e.when)) + '\t' +
           clean(activityKindKey(e.kind)) + '\t' + clean(e.detail) + '\t' +
           clean(e.path) + '\t' + clean(e.info) + '\n';
}

} // namespace

const char* activityKindKey(ActivityKind kind) noexcept
{
    switch (kind) {
    case ActivityKind::Startup: return "Avvio";
    case ActivityKind::NewTab: return "Nuova scheda";
    case ActivityKind::Opened: return "Aperto";
    case ActivityKind::Closed: return "Chiuso";
    case ActivityKind::Project: return "Progetto";
    case ActivityKind::Saved: return "Salvato";
    case ActivityKind::Run: return "Eseguito";
    case ActivityKind::Built: return "Compilato";
    case ActivityKind::Error: return "Errore";
    case ActivityKind::WebSearch: return "Ricerca web";
    default: return "Attività";
    }
}

ActivityLog& ActivityLog::instance()
{
    static ActivityLog log;
    return log;
}

ActivityLog::ActivityLog() { load(); }

std::string ActivityLog::filePath()
{
    gchar* p = g_build_filename(g_get_user_config_dir(), "idee", "history.tsv", nullptr);
    std::string s = p ? p : "";
    g_free(p);
    return s;
}

void ActivityLog::load()
{
    // Legge una riga alla volta e conserva al massimo le ultime 5000 voci.
    // Evita g_file_get_contents + g_strsplit, che duplicavano in RAM l'intero
    // archivio e creavano molte stringhe temporanee. g_fopen mantiene il
    // supporto GLib ai percorsi UTF-8 anche su Windows.
    FILE* input = g_fopen(filePath().c_str(), "rb");
    if (!input) return;

    std::vector<ActivityEntry> ring;
    ring.reserve(kMaxEntries);
    std::size_t next = 0;
    bool truncated = false;
    std::string line;

    auto consumeLine = [&] {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) return;

        const std::size_t p1 = line.find('\t');
        if (p1 == std::string::npos) return;
        const std::size_t p2 = line.find('\t', p1 + 1);
        if (p2 == std::string::npos) return;
        const std::size_t p3 = line.find('\t', p2 + 1);
        const std::size_t p4 = p3 == std::string::npos ? std::string::npos
                                                       : line.find('\t', p3 + 1);

        std::int64_t timestamp = 0;
        const auto parsed = std::from_chars(line.data(), line.data() + p1, timestamp);
        if (parsed.ec != std::errc{} || parsed.ptr != line.data() + p1) return;

        ActivityEntry e;
        e.when = static_cast<std::time_t>(timestamp);
        e.kind = parseKind(std::string_view(line).substr(p1 + 1, p2 - p1 - 1));
        const std::size_t detailEnd = p3 == std::string::npos ? line.size() : p3;
        e.detail.assign(line.data() + p2 + 1, detailEnd - (p2 + 1));
        if (p3 != std::string::npos) {
            const std::size_t pathEnd = p4 == std::string::npos ? line.size() : p4;
            e.path.assign(line.data() + p3 + 1, pathEnd - (p3 + 1));
        }
        if (p4 != std::string::npos)
            e.info.assign(line.data() + p4 + 1, line.size() - (p4 + 1));

        if (ring.size() < kMaxEntries) {
            ring.push_back(std::move(e));
        } else {
            ring[next] = std::move(e);
            next = (next + 1) % kMaxEntries;
            truncated = true;
        }
    };

    int ch = 0;
    while ((ch = std::fgetc(input)) != EOF) {
        if (ch == '\n') {
            consumeLine();
            line.clear();
        } else {
            line.push_back(static_cast<char>(ch));
        }
    }
    if (!line.empty()) consumeLine();
    std::fclose(input);

    entries_.reserve(ring.size());
    if (ring.size() == kMaxEntries && next != 0) {
        for (std::size_t i = 0; i < ring.size(); ++i)
            entries_.push_back(std::move(ring[(next + i) % ring.size()]));
    } else {
        entries_ = std::move(ring);
    }
    if (truncated) rewrite();
}

void ActivityLog::rewrite() const
{
    gchar* dir = g_path_get_dirname(filePath().c_str());
    g_mkdir_with_parents(dir, 0755);
    g_free(dir);

    // Serializza una sola voce alla volta: non costruisce un secondo buffer
    // grande quanto l'intera cronologia.
    FILE* out = g_fopen(filePath().c_str(), "wb");
    if (!out) return;
    for (const auto& e : entries_) {
        const std::string line = toLine(e);
        if (std::fwrite(line.data(), 1, line.size(), out) != line.size()) break;
    }
    std::fclose(out);
}

void ActivityLog::add(ActivityKind kind, const std::string& detail, const std::string& path,
                      const std::string& info)
{
    ActivityEntry e;
    e.when = std::time(nullptr);
    e.kind = kind;
    e.detail = detail;
    e.path = path;
    e.info = info;
    const std::string line = toLine(e);
    if (entries_.size() == kMaxEntries) entries_.erase(entries_.begin());
    entries_.push_back(std::move(e));

    gchar* dir = g_path_get_dirname(filePath().c_str());
    g_mkdir_with_parents(dir, 0755);
    g_free(dir);

    if (FILE* f = g_fopen(filePath().c_str(), "ab")) {
        std::fwrite(line.data(), 1, line.size(), f);
        std::fclose(f);
    }
}

void ActivityLog::clear()
{
    entries_.clear();
    rewrite();
}
