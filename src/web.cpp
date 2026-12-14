#include "web.hpp"
#include <libxml/HTMLparser.h>
#include <libxml/xpath.h>
#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace {
// Получает часть URL и освобождает строку, выделенную libcurl.
std::string part(CURLU* url, CURLUPart field, unsigned flags = 0) {
    char* value = nullptr;
    if (curl_url_get(url, field, &value, flags) != CURLUE_OK) return {};
    std::string result(value);
    curl_free(value);
    return result;
}

// Приводит латинские буквы к нижнему регистру.
std::string lower(std::string value) {
    for (char& c : value) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return value;
}

// Добавляет полученный фрагмент к телу ответа.
size_t receive(char* data, size_t size, size_t count, void* context) {
    try {
        static_cast<std::string*>(context)->append(data, size * count);
        return size * count;
    } catch (...) { return 0; }
}
}

// Разрешает относительные ссылки, удаляет фрагмент и стандартный порт.
Address normalize(const std::string& base, const std::string& reference) {
    std::unique_ptr<CURLU, decltype(&curl_url_cleanup)> u(curl_url(), curl_url_cleanup);
    if (!u) throw std::bad_alloc();
    if (!base.empty() && curl_url_set(u.get(), CURLUPART_URL, base.c_str(), 0)) return {};
    auto first = reference.find_first_not_of(" \t\r\n");
    std::string ref = first == std::string::npos ? "" :
        reference.substr(first, reference.find_last_not_of(" \t\r\n") - first + 1);
    // Пустая ссылка и фрагмент указывают на текущий документ, включая его query.
    if (!ref.empty() && ref.front() != '#') {
        if (curl_url_set(u.get(), CURLUPART_URL, ref.c_str(), CURLU_DISALLOW_USER)) return {};
    }
    auto scheme = lower(part(u.get(), CURLUPART_SCHEME));
    auto host = lower(part(u.get(), CURLUPART_HOST));
    if ((scheme != "http" && scheme != "https") || host.empty()) return {};
    curl_url_set(u.get(), CURLUPART_HOST, host.c_str(), 0);
    curl_url_set(u.get(), CURLUPART_FRAGMENT, nullptr, 0);
    auto port = part(u.get(), CURLUPART_PORT, CURLU_NO_DEFAULT_PORT);
    return {part(u.get(), CURLUPART_URL, CURLU_NO_DEFAULT_PORT),
            scheme + "://" + host + (port.empty() ? "" : ":" + port)};
}

// HTML-парсер декодирует сущности и выбирает href у ссылок, учитывая первый base.
std::set<std::string> links(const std::string& page, const std::string& origin, const std::string& html) {
    std::set<std::string> result;
    if (html.empty()) return result;
    std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(
        htmlReadMemory(html.data(), static_cast<int>(html.size()), nullptr, nullptr,
                       HTML_PARSE_NONET | HTML_PARSE_NOERROR | HTML_PARSE_NOWARNING), xmlFreeDoc);
    if (!doc) return result;
    std::unique_ptr<xmlXPathContext, decltype(&xmlXPathFreeContext)> context(
        xmlXPathNewContext(doc.get()), xmlXPathFreeContext);
    if (!context) throw std::bad_alloc();
    std::string base = page;
    for (auto expression : {"(//base[@href])[1]/@href", "//a/@href"}) {
        std::unique_ptr<xmlXPathObject, decltype(&xmlXPathFreeObject)> matches(
            xmlXPathEvalExpression(BAD_CAST expression, context.get()), xmlXPathFreeObject);
        if (!matches) throw std::runtime_error("HTML query failed");
        auto nodes = matches->nodesetval;
        for (int i = 0; nodes && i < nodes->nodeNr; ++i) {
            xmlChar* raw = xmlNodeGetContent(nodes->nodeTab[i]);
            if (!raw) continue;
            auto target = normalize(base, reinterpret_cast<const char*>(raw));
            xmlFree(raw);
            if (expression[0] == '(') {
                if (!target.url.empty()) base = target.url;
            } else if (target.origin == origin) result.insert(target.url);
        }
    }
    return result;
}

// Общие настройки синхронного и асинхронного запросов.
Request::Request(const std::string& url, int timeout) {
    if (!handle) throw std::bad_alloc();
    curl_easy_setopt(handle.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(handle.get(), CURLOPT_TIMEOUT_MS, static_cast<long>(timeout));
    curl_easy_setopt(handle.get(), CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(handle.get(), CURLOPT_WRITEFUNCTION, receive);
    curl_easy_setopt(handle.get(), CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(handle.get(), CURLOPT_ACCEPT_ENCODING, "");
#ifdef LAB2_USE_NATIVE_CA
    curl_easy_setopt(handle.get(), CURLOPT_SSL_OPTIONS, static_cast<long>(CURLSSLOPT_NATIVE_CA));
#endif
    if (url.starts_with("http://127.0.0.1:"))
        curl_easy_setopt(handle.get(), CURLOPT_NOPROXY, "127.0.0.1");
    curl_easy_setopt(handle.get(), CURLOPT_USERAGENT, "OOP-Lab2/1.0");
}

// Проверяет сетевой результат, HTTP-код и тип содержимого.
std::string Request::status(CURLcode result) const {
    if (result != CURLE_OK) return curl_easy_strerror(result);
    long code = 0;
    char* type = nullptr;
    curl_easy_getinfo(handle.get(), CURLINFO_RESPONSE_CODE, &code);
    curl_easy_getinfo(handle.get(), CURLINFO_CONTENT_TYPE, &type);
    if (code < 200 || code >= 300) return "HTTP " + std::to_string(code);
    if (type) {
        auto mime = lower(type);
        mime.resize(mime.find(';') == std::string::npos ? mime.size() : mime.find(';'));
        if (mime != "text/html" && mime != "application/xhtml+xml") return "Non-HTML";
    }
    return "OK";
}
