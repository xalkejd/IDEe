#pragma once

#include <glib.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// Gestisce gli snapshot temporanei delle schede ibernate. Gli snapshot sono
// identificati dall'ID numerico della scheda: non si conserva una seconda
// std::string con il percorso in ogni Tab.
class MemoryManager
{
public:
    MemoryManager();
    ~MemoryManager();

    MemoryManager(const MemoryManager&) = delete;
    MemoryManager& operator=(const MemoryManager&) = delete;

    bool available() const { return !sessionDir_.empty(); }
    const std::string& error() const { return error_; }

    using SnapshotWriter = std::function<bool(const std::string&, GError**)>;
    bool writeSnapshot(std::uint64_t tabId, const SnapshotWriter& writer);
    std::string snapshotPath(std::uint64_t tabId) const;
    void removeSnapshot(std::uint64_t tabId);

    std::size_t processMemoryBytes() const;
    std::size_t availablePhysicalMemoryBytes() const;
    std::size_t budgetBytes() const;
    std::size_t residentEditorLimit() const;
    bool underMemoryPressure() const;
    bool idleTimeExpired(gint64 lastUsedMicros, gint64 nowMicros) const;

private:
    std::string sessionDir_;
    std::string error_;
    std::vector<std::uint64_t> snapshots_;
    mutable bool underPressure_ = false;
};
