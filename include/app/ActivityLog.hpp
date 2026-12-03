#pragma once

#include <cstdint>
#include <ctime>
#include <string>
#include <vector>

enum class ActivityKind : std::uint8_t {
    Unknown, Startup, NewTab, Opened, Closed, Project, Saved, Run, Built, Error, WebSearch
};

const char* activityKindKey(ActivityKind kind) noexcept;

struct ActivityEntry
{
    std::time_t when = 0;
    ActivityKind kind = ActivityKind::Unknown;
    std::string detail;
    std::string path;
    std::string info;
};

// Cronologia persistente: il tipo evento è un enum da un byte, non una stringa
// duplicata per ogni riga. Il file TSV continua a usare le etichette italiane
// storiche per mantenere la compatibilità con le cronologie già esistenti.
class ActivityLog
{
public:
    static ActivityLog& instance();

    void add(ActivityKind kind, const std::string& detail, const std::string& path = {},
             const std::string& info = {});
    void clear();

    const std::vector<ActivityEntry>& entries() const { return entries_; }

private:
    ActivityLog();
    void load();
    void rewrite() const;
    static std::string filePath();

    std::vector<ActivityEntry> entries_;
};
