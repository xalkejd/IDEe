#include "web/LocalServer.hpp"

#include <httplib.h>

LocalServer::LocalServer() = default;

LocalServer::~LocalServer()
{
    stop();
}

int LocalServer::start(const std::string& rootDir)
{
    if (server_ && root_ == rootDir)
        return port_; // già attivo sulla stessa cartella: basta ricaricare la pagina

    stop();

    auto server = std::make_unique<httplib::Server>();
    if (!server->set_mount_point("/", rootDir))
        return -1;

    // Durante lo sviluppo non vogliamo vedere versioni vecchie dalla cache
    server->set_default_headers({{"Cache-Control", "no-store"}});

    const int port = server->bind_to_any_port("127.0.0.1");
    if (port < 0)
        return -1;

    server_ = std::move(server);
    root_   = rootDir;
    port_   = port;

    thread_ = std::thread([srv = server_.get()] { srv->listen_after_bind(); });
    server_->wait_until_ready();
    return port_;
}

void LocalServer::stop()
{
    if (server_)
        server_->stop();
    if (thread_.joinable())
        thread_.join();
    server_.reset();
    root_.clear();
    port_ = -1;
}
