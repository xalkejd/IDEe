#include "app/MemoryManager.hpp"
#include "app/I18n.hpp"

#include <glib/gstdio.h>

#include <algorithm>
#include <cstdint>
#include <fstream>

#ifdef G_OS_WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <psapi.h>
#elif defined(__APPLE__)
#  include <mach/mach.h>
#  include <mach/mach_host.h>
#  include <mach/vm_statistics.h>
#  include <sys/types.h>
#  include <sys/sysctl.h>
#elif defined(__linux__)
#  include <sys/sysinfo.h>
#  include <unistd.h>
#endif

namespace {
constexpr std::size_t kMiB = 1024u * 1024u;
// Budget SOFT per le risorse gestibili da IDEe, non un limite al processo:
// GTK/GObject, font e backend grafici hanno un costo minimo non eliminabile.
constexpr std::size_t kMinimumBudget = 96u * kMiB;
constexpr std::size_t kMaximumBudget = 192u * kMiB;
constexpr std::size_t kLowAvailableMemory = 384u * kMiB;
constexpr gint64 kIdleHibernateDelay = 30 * G_USEC_PER_SEC;

// GLib does not provide g_get_physmem() on all supported GLib versions.
// Query the operating system directly so this also builds with MSYS2/UCRT64.
std::size_t totalPhysicalMemoryBytes() noexcept
{
#ifdef G_OS_WIN32
    MEMORYSTATUSEX state{};
    state.dwLength = sizeof(state);
    if (GlobalMemoryStatusEx(&state))
        return static_cast<std::size_t>(state.ullTotalPhys);
#elif defined(__APPLE__)
    std::uint64_t bytes = 0;
    std::size_t length = sizeof(bytes);
    if (sysctlbyname("hw.memsize", &bytes, &length, nullptr, 0) == 0)
        return static_cast<std::size_t>(bytes);
#elif defined(__linux__)
    struct sysinfo info{};
    if (sysinfo(&info) == 0) {
        const std::uint64_t bytes = static_cast<std::uint64_t>(info.totalram) *
                                    static_cast<std::uint64_t>(info.mem_unit);
        return static_cast<std::size_t>(bytes);
    }
#endif
    return 0;
}
}

MemoryManager::MemoryManager()
{
    // La cache utente evita, per quanto possibile, directory temporanee montate
    // su RAM disk (ad esempio /tmp su alcuni sistemi Linux).
    gchar* base = g_build_filename(g_get_user_cache_dir(), "idee", "memory", nullptr);
    if (!base || g_mkdir_with_parents(base, 0700) != 0) {
        error_ = I18n::tr("Impossibile creare la cartella cache privata di IDEe");
        g_free(base);
        return;
    }
    g_chmod(base, 0700);

    gchar* pattern = g_build_filename(base, "session-XXXXXX", nullptr);
    g_free(base);
    if (!pattern || !g_mkdtemp(pattern)) {
        error_ = I18n::tr("Impossibile creare la sessione privata di ibernazione");
        g_free(pattern);
        return;
    }
    sessionDir_ = pattern;
    g_free(pattern);
}

MemoryManager::~MemoryManager()
{
    for (const std::uint64_t id : snapshots_) {
        const std::string path = snapshotPath(id);
        g_remove(path.c_str());
    }
    if (!sessionDir_.empty())
        g_rmdir(sessionDir_.c_str());
}

std::string MemoryManager::snapshotPath(std::uint64_t tabId) const
{
    if (sessionDir_.empty()) return {};
    gchar* filename = g_strdup_printf("tab-%llu.snapshot",
                                      static_cast<unsigned long long>(tabId));
    gchar* fullPath = g_build_filename(sessionDir_.c_str(), filename, nullptr);
    g_free(filename);
    if (!fullPath) return {};
    std::string result(fullPath);
    g_free(fullPath);
    return result;
}

bool MemoryManager::writeSnapshot(std::uint64_t tabId, const SnapshotWriter& writer)
{
    if (sessionDir_.empty()) {
        if (error_.empty()) error_ = I18n::tr("Cartella temporanea non disponibile");
        return false;
    }

    const std::string fullPath = snapshotPath(tabId);
    if (fullPath.empty()) {
        error_ = I18n::tr("Impossibile creare il percorso dello snapshot");
        return false;
    }

    GError* error = nullptr;
    const gboolean ok = writer && writer(fullPath, &error);
    if (!ok) {
        error_ = error ? error->message : I18n::tr("Scrittura dello snapshot non riuscita");
        g_clear_error(&error);
        g_remove(fullPath.c_str());
        return false;
    }

    if (std::find(snapshots_.begin(), snapshots_.end(), tabId) == snapshots_.end())
        snapshots_.push_back(tabId);
    error_.clear();
    return true;
}

void MemoryManager::removeSnapshot(std::uint64_t tabId)
{
    const std::string path = snapshotPath(tabId);
    if (!path.empty()) g_remove(path.c_str());
    snapshots_.erase(std::remove(snapshots_.begin(), snapshots_.end(), tabId), snapshots_.end());
}

std::size_t MemoryManager::processMemoryBytes() const
{
#ifdef G_OS_WIN32
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof(counters);
    if (GetProcessMemoryInfo(GetCurrentProcess(),
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters)))
        return static_cast<std::size_t>(counters.WorkingSetSize);
#elif defined(__APPLE__)
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                  reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS)
        return static_cast<std::size_t>(info.resident_size);
#elif defined(__linux__)
    std::ifstream statm("/proc/self/statm");
    std::size_t totalPages = 0, residentPages = 0;
    if (statm >> totalPages >> residentPages) {
        const long pageSize = sysconf(_SC_PAGESIZE);
        if (pageSize > 0) return residentPages * static_cast<std::size_t>(pageSize);
    }
#endif
    return 0;
}

std::size_t MemoryManager::availablePhysicalMemoryBytes() const
{
#ifdef G_OS_WIN32
    MEMORYSTATUSEX state{};
    state.dwLength = sizeof(state);
    if (GlobalMemoryStatusEx(&state))
        return static_cast<std::size_t>(state.ullAvailPhys);
#elif defined(__APPLE__)
    vm_statistics64_data_t vm{};
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    if (host_statistics64(mach_host_self(), HOST_VM_INFO64,
                          reinterpret_cast<host_info64_t>(&vm), &count) == KERN_SUCCESS) {
        const vm_size_t pageSize = vm_page_size;
        const std::uint64_t pages = static_cast<std::uint64_t>(vm.free_count) +
                                    static_cast<std::uint64_t>(vm.inactive_count);
        return static_cast<std::size_t>(pages * pageSize);
    }
#elif defined(__linux__)
    // MemAvailable e' una stima migliore di MemFree: include cache recuperabile.
    std::ifstream meminfo("/proc/meminfo");
    std::string key;
    std::uint64_t value = 0;
    std::string unit;
    while (meminfo >> key >> value >> unit) {
        if (key == "MemAvailable:") return static_cast<std::size_t>(value * 1024u);
    }
    struct sysinfo info{};
    if (sysinfo(&info) == 0)
        return static_cast<std::size_t>(info.freeram + info.bufferram) * info.mem_unit;
#endif
    // Fallback conservativo: evita di dichiarare pressione costante quando
    // l'API di memoria disponibile del sistema non risponde.
    const std::size_t physical = totalPhysicalMemoryBytes();
    return physical > 0 ? physical / 4u : (kLowAvailableMemory * 2u);
}

std::size_t MemoryManager::budgetBytes() const
{
    const std::size_t physical = totalPhysicalMemoryBytes();
    // Budget morbido per le risorse gestibili da IDEe. GTK e il backend
    // grafico hanno un costo base: il budget viene adattato alla RAM fisica e
    // limitato all'intervallo configurato per evitare oscillazioni eccessive.
    const std::size_t adaptive = physical > 0 ? physical / 32u : kMinimumBudget;
    return std::clamp(adaptive, kMinimumBudget, kMaximumBudget);
}

bool MemoryManager::underMemoryPressure() const
{
    const std::size_t rss = processMemoryBytes();
    const std::size_t available = availablePhysicalMemoryBytes();
    const std::size_t budget = budgetBytes();
    const bool enterPressure = (rss > 0 && rss > budget) ||
                               available < kLowAvailableMemory;
    const bool leavePressure = (rss == 0 || rss < (budget * 4u) / 5u) &&
                               available > (kLowAvailableMemory * 3u) / 2u;

    if (!underPressure_ && enterPressure) underPressure_ = true;
    else if (underPressure_ && leavePressure) underPressure_ = false;
    return underPressure_;
}

std::size_t MemoryManager::residentEditorLimit() const
{
    // Mantiene caldo un editor precedente quando la macchina ha margine;
    // sotto pressione passa al singolo editor residente.
    return underMemoryPressure() ? 1u : 2u;
}

bool MemoryManager::idleTimeExpired(gint64 lastUsedMicros, gint64 nowMicros) const
{
    return lastUsedMicros > 0 && nowMicros - lastUsedMicros >= kIdleHibernateDelay;
}
