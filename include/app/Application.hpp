#pragma once

#include "compiler/ProcessRunner.hpp"
#include "editor/Editor.hpp"
#include "editor/OutputPanel.hpp"
#include "editor/ProjectTree.hpp"
#include "app/ActivityLog.hpp"
#include "app/MemoryManager.hpp"
#include "ui/FindBar.hpp"
#include "ui/OutlinePanel.hpp"
#include "web/LocalServer.hpp"
#include "web/WebSearch.hpp"

#include <gtk/gtk.h>

#include <cstdint>
#include <deque>
#include <mutex>
#include <functional>
#include <initializer_list>
#include <memory>
#include <string>
#include <variant>
#include <vector>

class Application
{
public:
    Application();
    ~Application();

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    int run(int argc, char** argv);

private:
    struct Tab
    {
        struct HibernatedData { std::string originalPath; };
        using Content = std::variant<std::unique_ptr<Editor>, HibernatedData>;

        std::uint64_t id = 0;
        // std::variant e' un'unione discriminata e sicura: una scheda residente
        // conserva solo unique_ptr; il percorso viene tenuto separatamente solo
        // durante l'ibernazione. L'ID determina il percorso dello snapshot.
        Content content{std::unique_ptr<Editor>{}};
        GtkWidget* label = nullptr;
        GtkWidget* closeButton = nullptr;
        GtkWidget* placeholder = nullptr;
        bool modified = false;
        int line = 1;
        int col = 1;
        gint64 lastUsedMicros = 0;

        Editor* editor() {
            auto* p = std::get_if<std::unique_ptr<Editor>>(&content);
            return p ? p->get() : nullptr;
        }
        const Editor* editor() const {
            const auto* p = std::get_if<std::unique_ptr<Editor>>(&content);
            return p ? p->get() : nullptr;
        }
        std::unique_ptr<Editor>& editorPtr() {
            return std::get<std::unique_ptr<Editor>>(content);
        }
        void setEditor(std::unique_ptr<Editor> editor) { content = std::move(editor); }
        void setHibernated(std::string path) { content = HibernatedData{std::move(path)}; }
        bool hibernated() const { return std::holds_alternative<HibernatedData>(content); }
        const std::string& path() const {
            if (const auto* p = std::get_if<std::unique_ptr<Editor>>(&content))
                return *p ? (*p)->path() : emptyPath();
            return std::get<HibernatedData>(content).originalPath;
        }
        static const std::string& emptyPath() {
            static const std::string empty;
            return empty;
        }
    };

    struct ClosedTab
    {
        std::string path;
        int         line = 1;
        int         col  = 1;
    };

    struct SessionTab
    {
        std::string path;
        int line = 1;
        int col = 1;
    };

    // Finestra
    void       buildWindow();
    GtkWidget* buildMenu();
    GtkWidget* buildStatusBar();
    void       addAction(const char* name, std::function<void()> fn);
    void       addToggle(const char* name, bool initial, std::function<void(bool)> fn);
    void       accel(const char* action, std::initializer_list<const char*> keys);

    // Schede
    Editor* currentEditor();
    Editor* editorAt(int index);
    Editor* restoreTab(int index);
    bool    hibernateTab(int index);
    void    maintainMemory();
    void    closeTabById(std::uint64_t id);
    void    updateTabLabel(int index);
    void    updateTabWidths();
    void    selectTab(int index);
    void    deferSelectTab(int index);
    void    deferRestoreTab(std::uint64_t id);
    void    closeCurrentProject();
    void    changeLanguage(const std::string& language);
    int     indexOf(const Editor* ed) const;
    int     indexOfPath(const std::string& path) const;
    std::unique_ptr<Editor> makeEditor();
    Editor* addTab(std::unique_ptr<Editor> ed);
    void    newTab();
    void    openFile(const std::string& path,
                     std::function<void(Editor*, bool)> done = {});
    void    restoreNextSessionTab();
    void    openAt(const std::string& path, int line, int col);
    void    closeTab(Editor* ed, bool ask = true);
    void    removeTab(int index);
    void    refreshTab(Editor* ed);
    void    updateStatus(int index = -1);
    void    refreshOutline();

    // File
    void confirmSave(Editor* ed, std::function<void()> proceed);
    void saveEditor(Editor* ed, std::function<void()> then = {});
    void saveAs(Editor* ed, std::function<void()> then = {});
    void saveAll();
    void logSaved(Editor* ed, bool isNew);
    void openFileDialog();
    void openFolderDialog();
    void setProject(const std::string& dir);
    ProjectTree* createProjectTree(const std::string& dir);
    void updateProjectSelection(int page);

    // Esecuzione
    void execute(bool runAfter);
    void rememberOutput(const std::string& text);
    void queueProcessOutput(const std::string& text, bool isError);
    void queueProcessAction(std::function<void()> action);
    bool flushProcessOutput();
    void startWeb(const std::string& path);
    void stopAll();
    void markErrors();

    // Varie
    bool handleCloseRequest();
    bool vimCommand(Editor* ed, const std::string& cmd);
    void zoom(int delta);
    void reopenClosedTab();
    void updateUndoButtons();
    void loadSettings();
    void saveSettings();

    GtkApplication* app_       = nullptr;
    GtkWidget*      window_    = nullptr;
    GtkWidget*      notebook_  = nullptr;
    int             lastTabAllocationWidth_ = -1;
    GtkWidget*      titleLabel_ = nullptr;
    GtkWidget*      statusMsg_ = nullptr;
    GtkWidget*      statusVim_ = nullptr;
    GtkWidget*      statusPos_ = nullptr;
    GtkWidget*      statusLang_ = nullptr;
    GtkWidget*      statusPerf_ = nullptr;
    GtkWidget*      projectNotebook_ = nullptr;
    GtkWidget*      projectPanel_ = nullptr;
    guint           tabSelectIdle_ = 0;
    guint           tabSwitchIdle_ = 0;
    std::uint64_t   pendingTabSwitchId_ = 0;
    guint           tabRestoreIdle_ = 0;
    std::uint64_t   pendingRestoreTabId_ = 0;
    std::uint64_t   pendingCloseTabId_ = 0;
    std::uint64_t   pendingNavigationTabId_ = 0;
    int             pendingNavigationLine_ = 1;
    int             pendingNavigationColumn_ = 1;
    bool            projectSelectionTransition_ = false;

    MemoryManager                memoryManager_;
    std::vector<Tab>             tabs_;
    std::uint64_t                nextTabId_ = 1;
    guint                        memoryTimer_ = 0;
    bool                         memoryTransition_ = false;
    std::vector<std::unique_ptr<ProjectTree>> projectTrees_;
    ProjectTree* project_ = nullptr; // albero attivo nella scheda progetto selezionata
    std::unique_ptr<OutputPanel> output_;
    std::unique_ptr<OutlinePanel> outline_;
    GtkWidget*                   leftPane_ = nullptr;
    std::unique_ptr<WebSearch>   search_;
    std::unique_ptr<FindBar>     findBar_;
    GtkWidget*                   undoBtn_ = nullptr;
    GtkWidget*                   redoBtn_ = nullptr;
    std::vector<ClosedTab>       closedTabs_;
    std::vector<SessionTab>      sessionRestoreTabs_;
    std::string                 sessionRestoreActivePath_;
    std::size_t                 sessionRestoreIndex_ = 0;
    bool                        restoringSession_ = false;
    ProcessRunner                runner_;
    LocalServer                  server_;

    struct PendingOutput
    {
        std::string text;
        bool isError = false;
        std::function<void()> action;
    };
    std::mutex outputQueueMutex_;
    std::deque<PendingOutput> outputQueue_;
    std::size_t outputQueueBytes_ = 0;
    bool outputFlushScheduled_ = false;
    guint outputFlushSource_ = 0;
    guint runTimer_ = 0;
    gint64 runStartedMicros_ = 0;

    std::string lastOutput_;
    std::string lastRunDir_;

    // Impostazioni (salvate in ~/.config/idee/settings.ini)
    bool        vim_       = false;
    bool        ghost_     = true;
    int         fontSize_  = 11;
    std::string lastProject_;
    std::string searchEngine_ = "Google";
    std::string searchCustom_;
    std::string language_ = "system";
};
