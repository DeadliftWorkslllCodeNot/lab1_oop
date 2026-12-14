#include "demo_site.hpp"
#include <utility>
#include <boost/asio.hpp>
#include <chrono>
#include <map>
#include <thread>

namespace asio = boost::asio;
using asio::ip::tcp;

namespace {
struct Reply {
    std::string html;
    int delay;
};

// Обрабатывает одно локальное HTTP-соединение и имитирует задержку ответа.
asio::awaitable<void> reply(tcp::socket socket) {
    static const std::map<std::string, Reply> pages{
        {"/", {R"HTML(<a href="/a">A</a><a href="/b">B</a><a href="/dir/../b#top">B again</a>
<a href="/c">C</a><a href="/d">D</a><a href="/missing">404</a>
<a href="//example.org/outside">external</a>)HTML", 0}},
        {"/a", {R"(<a href="/common">common</a><a href="/">home</a>)", 240}},
        {"/b", {R"(<a href="/common#x">common</a>)", 50}},
        {"/c", {R"(<a href="?q=1">query</a>)", 160}},
        {"/c?q=1", {"", 0}},
        {"/d", {R"(<base href="/folder/"><a href="../common">common</a>)", 100}},
        {"/common", {R"(<a href="/a">cycle</a>)", 0}}
    };
    asio::streambuf input(8192);
    co_await asio::async_read_until(socket, input, "\r\n\r\n", asio::use_awaitable);
    std::istream request(&input);
    std::string method, path;
    request >> method >> path;

    const auto found = pages.find(path);
    const bool ok = found != pages.end();
    const Reply missing{"missing", 100};
    const auto& page = ok ? found->second : missing;
    asio::steady_timer timer(socket.get_executor(), std::chrono::milliseconds(page.delay));
    co_await timer.async_wait(asio::use_awaitable);
    const std::string status = ok ? "200 OK" : "404 Not Found";
    const std::string output = "HTTP/1.1 " + status + "\r\nContent-Type: text/html\r\n"
        "Connection: close\r\nContent-Length: " + std::to_string(page.html.size()) + "\r\n\r\n" + page.html;
    co_await asio::async_write(socket, asio::buffer(output), asio::use_awaitable);
}

// Принимает соединения на свободном порту, доступном только локально.
class DemoSite {
    asio::io_context io;
    tcp::acceptor listener{io, {asio::ip::address_v4::loopback(), 0}};
    const unsigned short port = listener.local_endpoint().port();
    std::jthread thread;

    asio::awaitable<void> accept() {
        for (;;) {
            auto socket = co_await listener.async_accept(asio::use_awaitable);
            asio::co_spawn(io, reply(std::move(socket)), asio::detached);
        }
    }

public:
    DemoSite() {
        asio::co_spawn(io, accept(), asio::detached);
        thread = std::jthread([this] { io.run(); });
    }

    ~DemoSite() {
        io.stop();
        // jthread дожидается завершения io.run() до уничтожения listener и io.
    }

    std::string url() const {
        return "http://127.0.0.1:" + std::to_string(port) + "/";
    }
};
}

// Запускает стенд на время выполнения переданной демонстрации.
void withDemoSite(const std::function<void(const std::string&)>& demo) {
    DemoSite site;
    demo(site.url());
}
