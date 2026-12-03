#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>

// Albero dei file del progetto (pannello "Project" di IntelliJ)
class ProjectTree
{
public:
    ProjectTree();
    ~ProjectTree();

    ProjectTree(const ProjectTree&) = delete;
    ProjectTree& operator=(const ProjectTree&) = delete;

    GtkWidget* widget() const { return root_; }

    void setRoot(const std::string& dir);
    const std::string& root() const { return rootDir_; }

    // Doppio clic su un file
    void onOpenFile(std::function<void(const std::string&)> cb) { openCb_ = std::move(cb); }

    // Uso interno
    void activated(guint position);

private:
    void promptCreate(bool directory);
    void deleteSelected();
    void showError(const std::string& message);

    GtkWidget*   root_  = nullptr;
    GtkWidget*   title_ = nullptr;
    GtkWidget*   list_  = nullptr;
    GtkWidget*   scroll_ = nullptr;
    GtkWidget*   toolbar_ = nullptr;
    GtkWidget*   addFileButton_ = nullptr;
    GtkWidget*   addFolderButton_ = nullptr;
    GtkWidget*   deleteButton_ = nullptr;
    std::string  rootDir_;
    std::function<void(const std::string&)> openCb_;
};
