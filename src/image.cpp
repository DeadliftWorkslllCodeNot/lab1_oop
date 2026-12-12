#include "common.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <mutex>
#include <numeric>
#include <thread>
#include <vector>

using Pixel = std::array<unsigned char, 3>;
using Histogram = std::array<std::array<std::uint64_t, 256>, 3>;
using Table = std::array<unsigned char, 256>;

// Хранит размеры и пиксели по строкам.
struct Image {
    int width, height;
    std::vector<Pixel> pixels;
};

// Читает число или метку формата, пропуская пробелы и комментарии PPM.
std::string token(std::istream& in) {
    in >> std::ws;
    while (in.peek() == '#') {
        std::string comment;
        std::getline(in, comment);
        in >> std::ws;
    }
    std::string word;
    while (in.peek() != EOF && in.peek() != '#' && !std::isspace(in.peek()))
        word += static_cast<char>(in.get());
    if (word.empty()) throw std::runtime_error("Incomplete PPM");
    return word;
}

// Загружает текстовый P3 или двоичный P6 и приводит компоненты к диапазону 0..255.
Image load(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot open input (missing, locked or denied): " + path);
    auto format = token(in);
    if (format != "P3" && format != "P6") throw std::runtime_error("Expected P3 or P6");
    Image image{number(token(in), 1), number(token(in), 1), {}};
    int maximum = number(token(in), 1);
    if (maximum > 65535) throw std::runtime_error("Invalid PPM maximum");
    if (format == "P6") {
        int separator = in.get();
        if (separator == EOF || !std::isspace(separator)) throw std::runtime_error("Missing P6 separator");
        if (separator == '\r' && in.peek() == '\n') in.get();
    }
    if (static_cast<size_t>(image.width) > image.pixels.max_size() / image.height)
        throw std::runtime_error("Image too large");
    image.pixels.resize(static_cast<size_t>(image.width) * image.height);
    for (auto& pixel : image.pixels) {
        for (auto& channel : pixel) {
            int value;
            if (format == "P3") value = number(token(in));
            else {
                value = in.get();
                if (maximum > 255) value = value * 256 + in.get();
                if (!in) throw std::runtime_error("Truncated P6");
            }
            if (value > maximum) throw std::runtime_error("Component above maximum");
            channel = static_cast<unsigned char>((value * 255 + maximum / 2) / maximum);
        }
    }
    return image;
}

// Записывает компактный двоичный PPM, проверяет также отложенные ошибки записи.
void save(const Image& image, const std::string& path) {
    std::ofstream out(path, std::ios::binary);
    out << "P6\n" << image.width << ' ' << image.height << "\n255\n";
    for (const auto& pixel : image.pixels)
        out.write(reinterpret_cast<const char*>(pixel.data()), 3);
    out.close();
    if (!out) throw std::runtime_error("Cannot write output (locked, denied or disk full): " + path);
}

// Управляет режимами подсчёта гистограммы. Чтение PPM и коррекция выполняются отдельно.
class HistogramBuilder {
    enum class Mode { sequential, unsafe, mutex, local };

    Mode mode;
    size_t workers;

    // Проверяет название режима до чтения изображения.
    static Mode parseMode(const std::string& name) {
        if (name == "seq") return Mode::sequential;
        if (name == "unsafe") return Mode::unsafe;
        if (name == "mutex") return Mode::mutex;
        if (name == "local") return Mode::local;
        throw std::runtime_error("Unknown mode: " + name);
    }

    // Прибавляет к гистограмме частоты на отрезке [begin, end).
    static void count(const Image& image, size_t begin, size_t end, Histogram& h) {
        for (size_t i = begin; i < end; ++i)
            for (int c = 0; c < 3; ++c) ++h[c][image.pixels[i][c]];
    }

    // Прибавляет частичную гистограмму к общей по всем каналам и яркостям.
    static void merge(Histogram& total, const Histogram& part) {
        for (int c = 0; c < 3; ++c)
            for (int v = 0; v < 256; ++v) total[c][v] += part[c][v];
    }

    // Обновляет общую гистограмму, защищая три приращения одного пикселя.
    static void countLocked(const Image& image, size_t begin, size_t end,
                            Histogram& total, std::mutex& guard) {
        for (size_t i = begin; i < end; ++i) {
            std::lock_guard lock(guard);
            count(image, i, i + 1, total);
        }
    }

public:
    // Сохраняет выбранный режим и запрошенное число рабочих потоков.
    HistogramBuilder(const std::string& name, size_t requested)
        : mode(parseMode(name)), workers(requested) {}

    // Делит пиксели на отрезки и возвращает три гистограммы RGB.
    Histogram build(const Image& image) const {
        Histogram total{};
        size_t n = image.pixels.size();
        if (mode == Mode::sequential) {
            count(image, 0, n, total);
            return total;
        }

        size_t active = std::min(workers, n);
        std::vector<Histogram> parts(mode == Mode::local ? active : 0);
        std::mutex guard;
        std::vector<std::jthread> threads;
        size_t begin = 0;
        for (size_t t = 0; t < active; ++t) {
            size_t end = begin + n / active + (t < n % active);
            threads.emplace_back([&, t, begin, end] {
                switch (mode) {
                case Mode::unsafe:
                    // Учебная гонка данных: обычные общие счётчики без блокировки.
                    count(image, begin, end, total);
                    break;
                case Mode::mutex:
                    countLocked(image, begin, end, total, guard);
                    break;
                case Mode::local:
                    count(image, begin, end, parts[t]);
                    break;
                case Mode::sequential:
                    break;
                }
            });
            begin = end;
        }
        for (auto& thread : threads) thread.join();
        for (const auto& part : parts) merge(total, part);
        return total;
    }
};

// Печатает сумму частот по каждому каналу. В корректной гистограмме она равна N.
void logChannelTotals(const Histogram& h, size_t pixels) {
    for (int c = 0; c < 3; ++c) {
        auto sum = std::accumulate(h[c].begin(), h[c].end(), std::uint64_t{0});
        std::cout << "Count " << "RGB"[c] << ": " << sum << " / " << pixels << '\n';
    }
}

// Находит CDFmin и строит таблицу замены для одного канала.
Table mapping(const std::array<std::uint64_t, 256>& h, std::uint64_t n, bool literal) {
    Table table{};
    auto firstBin = std::find_if(h.begin(), h.end(), [](auto value) { return value > 0; });
    // Пустой канал возможен только при некорректной гистограмме.
    auto first = firstBin == h.end() ? n : *firstBin;
    std::uint64_t sum = 0;
    for (int v = 0; v < 256; ++v) {
        sum += h[v];
        if (n == first) table[v] = static_cast<unsigned char>(v);
        else if (sum >= first) {
            double numerator = 255.0 * (sum - first);
            if (literal) numerator = 255.0 * sum - first;
            double value = std::min(255.0, numerator / (n - first));
            table[v] = static_cast<unsigned char>(std::lround(value));
        }
    }
    return table;
}

// Печатает ненулевые частоты и применяет три таблицы замены к пикселям.
void equalize(Image& image, const Histogram& h, bool literal) {
    std::array<Table, 3> tables;
    for (int c = 0; c < 3; ++c) {
        tables[c] = mapping(h[c], image.pixels.size(), literal);
        std::cout << "RGB"[c] << " [value:count]";
        for (int v = 0; v < 256; ++v)
            if (h[c][v]) std::cout << ' ' << v << ':' << h[c][v];
        std::cout << '\n';
    }
    for (auto& pixel : image.pixels)
        for (int c = 0; c < 3; ++c) pixel[c] = tables[c][pixel[c]];
}

// Точка входа CPU-bound задания.
int main(int argc, char** argv) {
    RunLog log;
    try {
        if (argc != 5 && argc != 6) throw std::runtime_error("image seq|unsafe|mutex|local THREADS INPUT.ppm OUTPUT.ppm [--literal]");
        bool literal = argc == 6;
        if (literal && std::string(argv[5]) != "--literal") throw std::runtime_error("Unknown formula option");
        HistogramBuilder builder(argv[1], number(argv[2], 1));
        if (std::string(argv[1]) == "unsafe")
            std::cout << "Unsafe demo: shared counters can lose updates.\n";
        auto image = load(argv[3]);
        auto start = std::chrono::steady_clock::now();
        auto h = builder.build(image);
        std::cout << "Histogram ms: " << std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count() << '\n';
        logChannelTotals(h, image.pixels.size());
        equalize(image, h, literal);
        save(image, argv[4]);
        std::cout << "Saved: " << argv[4] << '\n';
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
