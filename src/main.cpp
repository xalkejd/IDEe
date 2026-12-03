#include "app/Application.hpp"

#include <glib.h>
#include <glib/gstdio.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <filesystem>
#include <string>
#include <vector>

namespace {

std::string wideToUtf8(const std::wstring& value)
{
    if (value.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, value.data(),
                                            static_cast<int>(value.size()),
                                            nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string result(static_cast<std::size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                        result.data(), needed, nullptr, nullptr);
    return result;
}

// Allows launching bin/IDEe.exe directly from Explorer, file associations or
// the command line. The packaged GTK/GtkSourceView data lives one directory
// above bin/, so do not depend on the caller's current working directory.
void configureBundledWindowsData()
{
    std::vector<wchar_t> buffer(32768);
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(),
                                            static_cast<DWORD>(buffer.size()));
    if (length == 0 || static_cast<std::size_t>(length) >= buffer.size()) return;

    const std::filesystem::path executable(std::wstring(buffer.data(), length));
    const std::filesystem::path packageRoot = executable.parent_path().parent_path();
    const std::filesystem::path share = packageRoot / L"share";
    std::error_code ec;
    if (!std::filesystem::is_directory(share, ec) || ec) return;

    const std::string shareUtf8 = wideToUtf8(share.wstring());
    if (shareUtf8.empty()) return;

    // Keep any caller-provided XDG paths after the private bundled data.
    const char* existingDataDirs = g_getenv("XDG_DATA_DIRS");
    std::string dataDirs = shareUtf8;
    if (existingDataDirs && *existingDataDirs) {
        dataDirs += G_SEARCHPATH_SEPARATOR_S;
        dataDirs += existingDataDirs;
    }
    g_setenv("XDG_DATA_DIRS", dataDirs.c_str(), TRUE);

    const auto schemas = share / L"glib-2.0" / L"schemas";
    if (std::filesystem::is_directory(schemas, ec) && !ec) {
        const std::string value = wideToUtf8(schemas.wstring());
        if (!value.empty()) g_setenv("GSETTINGS_SCHEMA_DIR", value.c_str(), TRUE);
    }

    ec.clear();
    const auto pixbufCache = packageRoot / L"lib" / L"gdk-pixbuf-2.0" /
                             L"2.10.0" / L"loaders.cache";
    if (std::filesystem::is_regular_file(pixbufCache, ec) && !ec) {
        const std::string value = wideToUtf8(pixbufCache.wstring());
        if (!value.empty()) g_setenv("GDK_PIXBUF_MODULE_FILE", value.c_str(), TRUE);
    }
}

} // namespace
#endif

// Migra la configurazione dal vecchio nome "myide" a "idee" (una sola volta).
static void migrateOldConfig()
{
    const gchar* base = g_get_user_config_dir();
    gchar* oldDir = g_build_filename(base, "myide", nullptr);
    gchar* newDir = g_build_filename(base, "idee", nullptr);
    if (g_file_test(oldDir, G_FILE_TEST_IS_DIR) && !g_file_test(newDir, G_FILE_TEST_EXISTS)) {
        g_mkdir_with_parents(newDir, 0755);
        for (const char* name : {"settings.ini", "history.tsv"}) {
            gchar* src = g_build_filename(oldDir, name, nullptr);
            gchar* dst = g_build_filename(newDir, name, nullptr);
            gchar* data = nullptr;
            gsize len = 0;
            if (g_file_get_contents(src, &data, &len, nullptr)) {
                g_file_set_contents(dst, data, static_cast<gssize>(len), nullptr);
                g_free(data);
            }
            g_free(src);
            g_free(dst);
        }
    }
    g_free(oldDir);
    g_free(newDir);
}

int main(int argc, char** argv)
{
#ifdef _WIN32
    configureBundledWindowsData();
#endif
    migrateOldConfig();
    Application app;
    return app.run(argc, argv);
}
