// IPC coverage: framing/base64/responses and the Unix-socket JSON-RPC server.
//
// Both halves speak the same wire helpers, so they live in one executable; the
// server section additionally proves request dispatch, error responses and
// concurrent connections.

#include <assert.h>
#include <stdint.h>

#include <filesystem>
#include <iostream>
#include <string>

#include <sys/socket.h>
#include <unistd.h>

#include <boost/asio/io_context.hpp>
#include <boost/asio/local/stream_protocol.hpp>
#include <boost/json.hpp>

#include "SKL/WCAS/Private/IPC/POSIX/Protocol.h"
#include "SKL/WCAS/Private/IPC/POSIX/Server.h"

namespace ipc = skl::wcas::impl::ipc::posix;

namespace protocol_contract {

void test_base64() {
    std::string data;
    for (int i = 0; i < 256; ++i)
        data.push_back(static_cast<char>(i));
    data += "你好，WCAS";

    const std::string encoded = ipc::base64_encode(data);
    assert(!encoded.empty());
    const auto decoded = ipc::base64_decode(encoded);
    assert(decoded.size() == data.size());
    assert(std::string(decoded.begin(), decoded.end()) == data);
}

void test_responses() {
    boost::json::object result;
    result["value"] = 42;
    const auto ok = ipc::success(std::move(result));
    assert(ok.contains("result"));
    assert(ok.at("result").as_object().at("value").as_int64() == 42);

    const auto failure = ipc::error(-32'601, "not found");
    assert(failure.at("error").as_object().at("code").as_int64() == -32'601);
    assert(failure.at("error").as_object().at("message").as_string() == "not found");
}

void test_framing() {
    int fds[2] = {-1, -1};
    assert(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);

    boost::asio::io_context io;
    ipc::local_socket writer(io);
    ipc::local_socket reader(io);
    writer.assign(boost::asio::local::stream_protocol(), fds[0]);
    reader.assign(boost::asio::local::stream_protocol(), fds[1]);

    boost::json::object message;
    message["jsonrpc"] = "2.0";
    message["id"] = 7;
    message["method"] = "ping";

    boost::system::error_code error;
    assert(ipc::write_message(writer, message, error));
    assert(!error);

    boost::json::value received;
    assert(ipc::read_message(reader, received, error));
    assert(!error);
    assert(received.as_object().at("method").as_string() == "ping");
    assert(received.as_object().at("id").as_int64() == 7);

    writer.close();
    reader.close();
}

void run() {
    test_base64();
    test_responses();
    test_framing();
}

}   // namespace protocol_contract

namespace server_contract {

boost::json::object handle(const boost::json::object &request) {
    const auto method = request.at("method").as_string();
    if (method == "echo") {
        boost::json::object result;
        result["echo"] = request.at("params").as_object().at("value");
        return ipc::success(std::move(result));
    }
    if (method == "stop-test") {
        return ipc::success(boost::json::object{});
    }
    return ipc::error(-32'601, "method not found");
}

void run() {
    const std::filesystem::path socket_path =
        std::filesystem::temp_directory_path() / ("wcas-ipc-test-" + std::to_string(::getpid()) + ".sock");
    std::filesystem::remove(socket_path);

    ipc::Server server(socket_path.string(), &handle);
    std::string error;
    assert(server.start(error));
    assert(error.empty());

    boost::asio::io_context io;
    ipc::local_socket client(io);
    boost::system::error_code asio_error;
    client.connect(boost::asio::local::stream_protocol::endpoint(socket_path.string()), asio_error);
    assert(!asio_error);

    boost::json::object request;
    request["jsonrpc"] = "2.0";
    request["id"] = 1;
    request["method"] = "echo";
    request["params"] = boost::json::object{
        {"value", 42}
    };
    assert(ipc::write_message(client, request, asio_error));
    assert(!asio_error);

    boost::json::value response;
    assert(ipc::read_message(client, response, asio_error));
    assert(!asio_error);
    assert(response.as_object().at("id").as_int64() == 1);
    assert(response.as_object().at("result").as_object().at("echo").as_int64() == 42);

    request = boost::json::object{
        {"jsonrpc",     "2.0"},
        {     "id",         2},
        { "method", "missing"}
    };
    assert(ipc::write_message(client, request, asio_error));
    assert(!asio_error);
    assert(ipc::read_message(client, response, asio_error));
    assert(!asio_error);
    assert(response.as_object().at("error").as_object().at("code").as_int64() == -32'601);

    // A second connection must be served while the first remains open.
    ipc::local_socket second(io);
    second.connect(boost::asio::local::stream_protocol::endpoint(socket_path.string()), asio_error);
    assert(!asio_error);

    request = boost::json::object{
        {"jsonrpc",                              "2.0"},
        {     "id",                                  3},
        { "method",                             "echo"},
        { "params", boost::json::object{{"value", 99}}}
    };
    assert(ipc::write_message(second, request, asio_error));
    assert(!asio_error);
    assert(ipc::read_message(second, response, asio_error));
    assert(!asio_error);
    assert(response.as_object().at("id").as_int64() == 3);
    assert(response.as_object().at("result").as_object().at("echo").as_int64() == 99);

    client.close();
    second.close();
    server.stop();
    assert(!std::filesystem::exists(socket_path));
}

}   // namespace server_contract

int main() {
    protocol_contract::run();
    server_contract::run();
    std::cout << "ipc: ok\n";
    return 0;
}
