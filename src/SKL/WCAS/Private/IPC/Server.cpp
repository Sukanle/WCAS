#include "SKL/WCAS/Private/IPC/Server.h"

#include <boost/asio/socket_base.hpp>
#include <boost/asio/error.hpp>

#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace WCAS_IMPL ipc {

Server::Server(std::string socket_path, Handler handler)
    : _path(std::move(socket_path))
    , _handler(std::move(handler)) {}

Server::~Server() { stop(); }

bool Server::start(std::string &error) {
    if (_path.empty()) {
        error = "empty IPC socket path";
        return false;
    }
    if (!_handler) {
        error = "empty IPC handler";
        return false;
    }

    std::error_code fs_error;
    const std::filesystem::path socket_path(_path);
    const std::filesystem::path directory = socket_path.parent_path();
    if (!directory.empty()) {
        std::filesystem::create_directories(directory, fs_error);
        if (fs_error) {
            error = "create " + directory.string() + ": " + fs_error.message();
            return false;
        }
        ::chmod(directory.c_str(), 0700);

        // Remove sockets left behind by crashed sessions. The file name is the
        // host PID, so a missing process is enough to identify a stale entry.
        std::error_code scan_error;
        for (const auto &entry : std::filesystem::directory_iterator(directory, scan_error)) {
            if (scan_error) break;
            if (entry.path().extension() != ".sock") continue;
            const std::string stem = entry.path().stem().string();
            char *end = nullptr;
            const long pid = std::strtol(stem.c_str(), &end, 10);
            if (end == nullptr || *end != '\0' || pid <= 0) continue;
            if (::kill(static_cast<pid_t>(pid), 0) != 0 && errno == ESRCH) {
                std::error_code ignored;
                std::filesystem::remove(entry.path(), ignored);
            }
        }
    }

    ::unlink(_path.c_str());

    _io = std::make_unique<boost::asio::io_context>();
    _acceptor = std::make_unique<boost::asio::local::stream_protocol::acceptor>(*_io);

    boost::system::error_code asio_error;
    const boost::asio::local::stream_protocol::endpoint endpoint(_path);
    _acceptor->open(endpoint.protocol(), asio_error);
    if (asio_error) {
        error = "open " + _path + ": " + asio_error.message();
        return false;
    }
    _acceptor->bind(endpoint, asio_error);
    if (asio_error) {
        error = "bind " + _path + ": " + asio_error.message();
        return false;
    }
    ::chmod(_path.c_str(), 0600);
    _acceptor->listen(boost::asio::socket_base::max_listen_connections, asio_error);
    if (asio_error) {
        error = "listen " + _path + ": " + asio_error.message();
        return false;
    }
    _acceptor->non_blocking(true, asio_error);
    if (asio_error) {
        error = "non-blocking " + _path + ": " + asio_error.message();
        return false;
    }

    if (!directory.empty()) {
        const std::filesystem::path latest = directory / "latest";
        std::filesystem::remove(latest, fs_error);
        std::filesystem::create_symlink(socket_path.filename(), latest, fs_error);
        _owns_latest = !fs_error;
    }

    _running.store(true, std::memory_order_release);
    _thread = std::thread([this] { run(); });
    std::fprintf(stderr, "[wcas-ipc] listening on %s\n", _path.c_str());
    return true;
}

void Server::reap_finished_clients_locked() {
    for (auto it = _clients.begin(); it != _clients.end();) {
        if (it->done && it->done->load(std::memory_order_acquire)) {
            if (it->thread.joinable()) it->thread.join();
            it = _clients.erase(it);
        } else {
            ++it;
        }
    }
}

void Server::run() {
    while (_running.load(std::memory_order_acquire)) {
        auto socket = std::make_shared<local_socket>(*_io);
        boost::system::error_code error;
        _acceptor->accept(*socket, error);
        if (error) {
            if (!_running.load(std::memory_order_acquire)) break;
            if (error != boost::asio::error::would_block && error != boost::asio::error::try_again) {
                continue;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            continue;
        }
        if (!_running.load(std::memory_order_acquire)) {
            boost::system::error_code ignored;
            socket->close(ignored);
            break;
        }

        auto done = std::make_shared<std::atomic<bool>>(false);
        ClientWorker worker;
        worker.socket = socket;
        worker.done = done;
        worker.thread = std::thread([this, socket, done] {
            serve_client(*socket);
            done->store(true, std::memory_order_release);
        });

        {
            std::lock_guard lock(_clients_mutex);
            reap_finished_clients_locked();
            _clients.push_back(std::move(worker));
        }
    }
}

void Server::serve_client(local_socket &socket) {
    struct ucred credentials{};
    socklen_t length = sizeof(credentials);
    if (::getsockopt(socket.native_handle(), SOL_SOCKET, SO_PEERCRED, &credentials, &length) != 0
        || credentials.uid != ::getuid()) {
        std::fprintf(stderr, "[wcas-ipc] rejected client (peer credentials)\n");
        return;
    }

    while (_running.load(std::memory_order_acquire)) {
        boost::json::value request;
        boost::system::error_code io_error;
        if (!read_message(socket, request, io_error)) break;
        if (!request.is_object()) {
            const auto response = ipc::error(-32'600, "request must be a JSON object");
            write_message(socket, response, io_error);
            continue;
        }

        const auto &request_object = request.as_object();
        boost::json::object response;
        try {
            std::lock_guard lock(_handler_mutex);
            response = _handler(request_object);
        } catch (const std::exception &exception) {
            response = ipc::error(-32'603, exception.what());
        } catch (...) {
            response = ipc::error(-32'603, "internal handler error");
        }

        response["jsonrpc"] = "2.0";
        if (request_object.contains("id")) {
            response["id"] = request_object.at("id");
            if (!write_message(socket, response, io_error)) break;
        }
    }
}

void Server::stop() {
    _running.store(false, std::memory_order_release);

    if (_acceptor) {
        boost::system::error_code ignored;
        _acceptor->close(ignored);
    }
    {
        std::lock_guard lock(_clients_mutex);
        for (auto &client : _clients) {
            if (!client.socket) continue;
            boost::system::error_code ignored;
            client.socket->close(ignored);
        }
    }
    if (_thread.joinable()) _thread.join();

    std::vector<ClientWorker> workers;
    {
        std::lock_guard lock(_clients_mutex);
        // A connection may have been accepted just before the acceptor closed.
        for (auto &client : _clients) {
            if (!client.socket) continue;
            boost::system::error_code ignored;
            client.socket->close(ignored);
        }
        workers.swap(_clients);
    }
    for (auto &worker : workers) {
        if (worker.thread.joinable()) worker.thread.join();
    }

    ::unlink(_path.c_str());
    if (_owns_latest) {
        std::error_code fs_error;
        const std::filesystem::path latest = std::filesystem::path(_path).parent_path() / "latest";
        const auto target = std::filesystem::read_symlink(latest, fs_error);
        if (!fs_error && target == std::filesystem::path(_path).filename()) std::filesystem::remove(latest, fs_error);
    }
}

}   // namespace WCAS_IMPL ipc
