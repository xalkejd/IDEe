#pragma once

#include <memory>
#include <string>
#include <thread>

namespace httplib { class Server; }

// Server HTTP locale (127.0.0.1) che serve una cartella: HTML, CSS, JavaScript
class LocalServer
{
public:
    LocalServer();
    ~LocalServer();

    LocalServer(const LocalServer&) = delete;
    LocalServer& operator=(const LocalServer&) = delete;

    // Avvia (o riusa) il server sulla cartella indicata.
    // Restituisce la porta, oppure -1 in caso di errore.
    int start(const std::string& rootDir);

    void stop();

    bool running() const { return server_ != nullptr; }
    int  port() const { return port_; }

private:
    std::unique_ptr<httplib::Server> server_;
    std::thread                      thread_;
    std::string                      root_;
    int                              port_ = -1;
};
