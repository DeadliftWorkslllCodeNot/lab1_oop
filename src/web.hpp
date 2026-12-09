#pragma once
#include <curl/curl.h>
#include <memory>
#include <set>
#include <string>

// Адрес страницы и ключ сайта (схема, имя узла и порт).
struct Address { std::string url, origin; };
Address normalize(const std::string& base, const std::string& reference);
std::set<std::string> links(const std::string& page, const std::string& origin, const std::string& html);

// Один HTTP-запрос владеет дескриптором curl и буфером принятого документа.
struct Request {
    std::string body;
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> handle{curl_easy_init(), curl_easy_cleanup};
    Request(const std::string& url, int timeout);
    std::string status(CURLcode result) const;
};
