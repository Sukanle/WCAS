#pragma once

#include "SKL/WCAS/Private/Config.h"

#include "SKL/WCAS/Private/IPC/POSIX/Protocol.h"

#include <boost/asio/io_context.hpp>
#include <boost/asio/local/stream_protocol.hpp>

#include <atomic>
#include <boost/compat/move_only_function.hpp>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace WCAS_IMPL ipc::posix {

/// A small Unix-domain-socket JSON-RPC server. Each accepted connection is
/// served on its own thread; handler calls are serialized so they can safely
/// share the session state owned by the caller.
///
/// The handler receives a request object (with `method` and optional `params`)
/// and returns an object containing either `result` or `error`. The server adds
/// `jsonrpc` and echoes `id`. Requests without an `id` are treated as
/// notifications and receive no response.
class Server {
public:
    using Handler = boost::compat::move_only_function<boost::json::object(const boost::json::object &)>;

    Server(std::string socket_path, Handler handler);
    ~Server();

    Server(const Server &) = delete;
    Server &operator=(const Server &) = delete;

    bool start(std::string &error);
    void stop();

    [[nodiscard]] const std::string &path() const noexcept { return _path; }

private:
    struct ClientWorker {
        std::shared_ptr<local_socket> socket;
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };

    void run();
    void serve_client(local_socket &socket);
    void reap_finished_clients_locked();

    std::string _path;
    Handler _handler;
    std::unique_ptr<boost::asio::io_context> _io;
    std::unique_ptr<boost::asio::local::stream_protocol::acceptor> _acceptor;
    std::thread _thread;
    std::mutex _handler_mutex;
    std::mutex _clients_mutex;
    std::vector<ClientWorker> _clients;
    std::atomic<bool> _running{false};
    bool _owns_latest = false;
};

}   // namespace ipc::posix
