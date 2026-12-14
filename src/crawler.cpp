#include "common.hpp"
#include "demo_site.hpp"
#include "web.hpp"
#include <utility>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/asio/use_future.hpp>
#include <algorithm>
#include <fstream>
#include <future>
#include <map>
#include <iterator>
#include <vector>

namespace asio = boost::asio;
using namespace std::chrono_literals;

// Делает неблокирующие шаги HTTP-передачи. На ожидании отдаёт управление Asio.
asio::awaitable<CURLcode> transfer(Request& request) {
    std::unique_ptr<CURLM, decltype(&curl_multi_cleanup)> multi(curl_multi_init(), curl_multi_cleanup);
    if (!multi) throw std::bad_alloc();
    auto easy = request.handle.get();
    if (curl_multi_add_handle(multi.get(), easy) != CURLM_OK)
        throw std::runtime_error("Cannot schedule request");
    asio::steady_timer timer(co_await asio::this_coro::executor);
    int running = 0;
    do {
        if (curl_multi_perform(multi.get(), &running) != CURLM_OK)
            throw std::runtime_error("HTTP transfer failed");
        if (running) {
            timer.expires_after(2ms);
            co_await timer.async_wait(asio::use_awaitable);
        }
    } while (running);
    int left = 0;
    auto message = curl_multi_info_read(multi.get(), &left);
    auto code = message && message->msg == CURLMSG_DONE ? message->data.result : CURLE_RECV_ERROR;
    curl_multi_remove_handle(multi.get(), easy);
    co_return code;
}

// Хранит глубину, результат запроса и исходящие ссылки одной вершины.
struct Page {
    int depth;
    std::string status;
    std::set<std::string> outgoing;
};

// Разделяет сетевую обработку текущего уровня и пополнение следующего.
class Crawler {
    Address root;
    int maxDepth, maxPages, limit, timeout;
    std::map<std::string, Page> pages;
    std::vector<std::string> journal;

    // Фиксирует завершение и извлекает ссылки только из полученного HTML.
    void finish(const std::string& url, const Request& req, CURLcode code) {
        Page& page = pages.at(url);
        page.status = req.status(code);
        journal.push_back(url + " | " + page.status);
        if (page.status == "OK") page.outgoing = links(url, root.origin, req.body);
    }

    // Корутина берёт очередной URL сразу после завершения предыдущего.
    asio::awaitable<void> worker(const std::vector<std::string>& level, size_t& next) {
        while (next < level.size()) {
            const auto& url = level[next++];
            Request request(url, timeout);
            auto result = co_await transfer(request);
            finish(url, request, result);
        }
    }

    // В sync блокируемся на одном запросе, в async запускаем не более limit корутин.
    void fetchLevel(const std::vector<std::string>& level, bool async) {
        if (!async) {
            for (const auto& url : level) {
                Request request(url, timeout);
                finish(url, request, curl_easy_perform(request.handle.get()));
            }
            return;
        }
        asio::io_context loop;
        size_t next = 0;
        std::vector<std::future<void>> tasks;
        for (size_t i = 0; i < std::min<size_t>(limit, level.size()); ++i)
            tasks.push_back(asio::co_spawn(loop, worker(level, next), asio::use_future));
        loop.run();
        for (auto& task : tasks) task.get();
    }
public:
    // Проверяет стартовый URL и сохраняет ограничения обхода.
    Crawler(const std::string& url, int depth, int count, int concurrency, int ms)
        : root(normalize("", url)), maxDepth(depth), maxPages(count), limit(concurrency), timeout(ms) {
        if (root.url.empty()) throw std::runtime_error("Expected absolute HTTP(S) URL");
    }

    // BFS присваивает минимальную глубину; упорядоченные ссылки делают выбор повторяемым.
    void run(bool async) {
        pages[root.url] = {0, {}, {}};
        std::vector<std::string> level{root.url};
        while (!level.empty()) {
            fetchLevel(level, async);
            std::vector<std::string> next;
            for (const auto& url : level) {
                auto& page = pages.at(url);
                if (page.depth >= maxDepth) continue;
                for (const auto& link : page.outgoing) {
                    if (pages.size() >= static_cast<size_t>(maxPages)) break;
                    if (pages.emplace(link, Page{page.depth + 1, {}, {}}).second) next.push_back(link);
                }
            }
            level = std::move(next);
        }
    }

    // Граф содержит посещённые вершины и все обнаруженные рёбра между ними.
    void save(const std::string& path) const {
        std::ofstream out(path);
        for (const auto& [url, page] : pages)
            out << "V\t" << page.depth << '\t' << url << '\t' << page.status << '\n';
        for (const auto& [url, page] : pages)
            for (const auto& target : page.outgoing)
                if (pages.contains(target)) out << "E\t" << url << '\t' << target << '\n';
        out.close();
        for (size_t i = 0; i < journal.size(); ++i)
            std::cout << i + 1 << ". " << journal[i] << '\n';
        if (!out) throw std::runtime_error("Cannot write graph (locked, denied or disk full): " + path);
        std::cout << "Pages: " << pages.size() << " | Graph: " << path << '\n';
    }
};

// Выполняет оба обхода на встроенном стенде и сверяет выходные файлы.
void runDemo() {
    withDemoSite([](const std::string& url) {
        for (bool async : {false, true}) {
            std::cout << "\n== " << (async ? "async" : "sync") << " ==\n";
            const auto start = std::chrono::steady_clock::now();
            Crawler crawler(url, 2, 50, 4, 2000);
            crawler.run(async);
            crawler.save(async ? "async.tsv" : "sync.tsv");
            const auto time = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - start).count();
            std::cout << "Mode elapsed ms: " << time << '\n';
        }

        std::ifstream sync("sync.tsv");
        std::ifstream async("async.tsv");
        if (!sync || !async) throw std::runtime_error("Cannot read demo graphs");
        const std::string syncGraph{std::istreambuf_iterator<char>(sync), {}};
        const std::string asyncGraph{std::istreambuf_iterator<char>(async), {}};
        if (syncGraph != asyncGraph) throw std::runtime_error("Demo graphs differ");
        std::cout << "\nGraphs are identical.\n";
    });
}

// Инициализирует библиотеку HTTP и запускает выбранный режим.
int main(int argc, char** argv) {
    RunLog log;
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) return 1;
    int result = 0;
    try {
        if (argc == 1 || (argc == 2 && std::string(argv[1]) == "--demo")) {
            runDemo();
        } else {
            if (argc != 8)
                throw std::runtime_error("crawler [--demo] or crawler sync|async URL DEPTH PAGES CONCURRENCY TIMEOUT_MS GRAPH.tsv");
            std::string mode = argv[1];
            if (mode != "sync" && mode != "async") throw std::runtime_error("Unknown mode");
            Crawler crawler(argv[2], number(argv[3]), number(argv[4], 1), number(argv[5], 1), number(argv[6], 1));
            crawler.run(mode == "async");
            crawler.save(argv[7]);
        }
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; result = 1; }
    curl_global_cleanup();
    return result;
}
