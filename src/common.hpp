#pragma once
#include <charconv>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>

// Разбирает целое число, проверяя знак, диапазон и лишние символы.
inline int number(const std::string& text, int minimum = 0) {
    int value = 0;
    auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, value);
    if (result.ec != std::errc{} || result.ptr != end || value < minimum)
        throw std::runtime_error("Invalid number: " + text);
    return value;
}

// Печатает время запуска, окончания и длительность даже при ошибке.
struct RunLog {
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    static void stamp(const char* label) {
        auto now = std::time(nullptr);
        std::cout << label << std::put_time(std::localtime(&now), "%F %T") << '\n';
    }
    RunLog() { stamp("Start: "); }
    ~RunLog() {
        stamp("End: ");
        std::cout << "Elapsed ms: " << std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count() << '\n';
    }
};
