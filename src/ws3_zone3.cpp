#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

struct Options {
    std::string base;
    std::string initial;
    std::string output = "attempts/zone3_ls_candidate.json";
    int width = 250;
    int seconds = 90;
    int threads = 8;
    std::uint64_t seed = 20270101;
};

struct Problem {
    explicit Problem(int n) : width(n) {
        for (auto& color : adjacent) color.resize(width);
    }

    int width;
    std::array<std::vector<std::vector<int>>, 4> adjacent;
    long long edges = 0;
};

struct Shared {
    Clock::time_point deadline;
    std::atomic<bool> stop{false};
    std::atomic<long long> best_conflicts{INT64_MAX};
    std::atomic<std::uint64_t> moves{0};
    std::mutex result_mutex;
    std::vector<int> solution;
    std::vector<int> best_wing;
};

bool read_colors(const std::string& path, std::vector<int>& colors) {
    std::ifstream input(path);
    if (!input) return false;
    const std::string text((std::istreambuf_iterator<char>(input)), {});
    const auto key = text.find("\"colors\"");
    if (key == std::string::npos) return false;
    const auto open = text.find('[', key);
    const auto close = text.find(']', open);
    if (open == std::string::npos || close == std::string::npos) return false;
    for (std::size_t i = open + 1; i < close;) {
        if (text[i] == ',' || text[i] == ' ' || text[i] == '\n' || text[i] == '\r' ||
            text[i] == '\t') {
            ++i;
            continue;
        }
        if (text[i] < '0' || text[i] > '9') return false;
        int value = 0;
        while (i < close && text[i] >= '0' && text[i] <= '9') {
            value = value * 10 + text[i++] - '0';
        }
        colors.push_back(value);
    }
    return !colors.empty();
}

bool positive_integer(const char* text, int& value) {
    try {
        std::size_t consumed = 0;
        const int parsed = std::stoi(text, &consumed);
        if (consumed != std::string(text).size() || parsed <= 0) return false;
        value = parsed;
        return true;
    } catch (...) {
        return false;
    }
}

class Search {
public:
    Search(const Problem& problem, Shared& shared, const std::vector<int>& initial,
           std::uint64_t seed, int worker)
        : problem_(problem), shared_(shared), rng_(seed), colors_(problem.width),
          costs_(problem.width), bad_position_(problem.width, -1), tabu_(problem.width),
          worker_(worker) {
        for (int vertex = 0; vertex < problem_.width; ++vertex) {
            colors_[vertex] = vertex < static_cast<int>(initial.size())
                                  ? initial[vertex]
                                  : static_cast<int>(rng_() % 4);
        }
        const int perturb_percent = worker_ == 0 ? 0 : 2 + (worker_ * 7) % 31;
        std::uniform_int_distribution<int> percent(0, 99);
        for (int vertex = 0; vertex < std::min(problem_.width, static_cast<int>(initial.size()));
             ++vertex) {
            if (percent(rng_) < perturb_percent) colors_[vertex] = static_cast<int>(rng_() % 4);
        }
        rebuild();
        best_colors_ = colors_;
        best_conflicts_ = conflicts_;
    }

    void run() {
        std::uint64_t step = 0;
        std::uint64_t last_improvement = 0;
        while (!shared_.stop.load() && Clock::now() < shared_.deadline) {
            if (conflicts_ == 0) {
                publish_solution();
                return;
            }
            if (bad_.empty()) {
                rebuild();
                if (conflicts_ == 0) {
                    publish_solution();
                    return;
                }
            }

            std::uniform_int_distribution<int> pick(0, static_cast<int>(bad_.size()) - 1);
            const int vertex = bad_[pick(rng_)];
            const int old_color = colors_[vertex];
            const int old_cost = costs_[vertex][old_color];
            std::array<int, 3> candidates{};
            int count = 0;
            int best_delta = INT32_MAX;
            for (int color = 0; color < 4; ++color) {
                if (color == old_color) continue;
                const int delta = costs_[vertex][color] - old_cost;
                if (tabu_[vertex][color] > step && conflicts_ + delta >= best_conflicts_) continue;
                if (delta < best_delta) {
                    best_delta = delta;
                    count = 0;
                    candidates[count++] = color;
                } else if (delta == best_delta) {
                    candidates[count++] = color;
                }
            }
            if (count == 0) {
                for (int color = 0; color < 4; ++color) {
                    if (color == old_color) continue;
                    const int delta = costs_[vertex][color] - old_cost;
                    if (delta < best_delta) {
                        best_delta = delta;
                        count = 0;
                        candidates[count++] = color;
                    } else if (delta == best_delta) {
                        candidates[count++] = color;
                    }
                }
            }

            const int new_color = candidates[static_cast<std::size_t>(rng_() % count)];
            const int delta = costs_[vertex][new_color] - old_cost;
            const double temperature = 0.4 + 2.4 * (0.5 + 0.5 *
                std::sin(static_cast<double>(step % 20000) * 6.283185307179586 / 20000.0));
            bool accept = delta <= 0;
            if (!accept) {
                std::uniform_real_distribution<double> draw(0.0, 1.0);
                accept = draw(rng_) < std::exp(-static_cast<double>(delta) / temperature);
            }
            if (accept) {
                recolor(vertex, new_color, step);
                ++moves_;
                if (conflicts_ < best_conflicts_) {
                    best_conflicts_ = conflicts_;
                    best_colors_ = colors_;
                    last_improvement = step;
                    std::lock_guard lock(shared_.result_mutex);
                    if (conflicts_ < shared_.best_conflicts.load()) {
                        shared_.best_conflicts.store(conflicts_);
                        shared_.best_wing = colors_;
                    }
                }
            }
            ++step;

            if (step - last_improvement >= 30000) {
                colors_ = best_colors_;
                const int shake = std::max(3, problem_.width / 25);
                for (int i = 0; i < shake; ++i) {
                    const int v = static_cast<int>(rng_() % problem_.width);
                    colors_[v] = static_cast<int>(rng_() % 4);
                }
                rebuild();
                last_improvement = step;
            }
        }
        shared_.moves.fetch_add(moves_);
    }

private:
    void refresh_bad(int vertex) {
        const bool should_be_bad = costs_[vertex][colors_[vertex]] > 0;
        const bool is_bad = bad_position_[vertex] >= 0;
        if (should_be_bad == is_bad) return;
        if (should_be_bad) {
            bad_position_[vertex] = static_cast<int>(bad_.size());
            bad_.push_back(vertex);
        } else {
            const int slot = bad_position_[vertex];
            const int moved = bad_.back();
            bad_[slot] = moved;
            bad_position_[moved] = slot;
            bad_.pop_back();
            bad_position_[vertex] = -1;
        }
    }

    void rebuild() {
        for (auto& row : costs_) row.fill(0);
        bad_.clear();
        std::fill(bad_position_.begin(), bad_position_.end(), -1);
        conflicts_ = 0;
        for (int color = 0; color < 4; ++color) {
            for (int vertex = 0; vertex < problem_.width; ++vertex) {
                for (int other : problem_.adjacent[color][vertex]) {
                    if (colors_[other] == color) ++costs_[vertex][color];
                }
            }
        }
        for (int vertex = 0; vertex < problem_.width; ++vertex) {
            conflicts_ += costs_[vertex][colors_[vertex]];
            refresh_bad(vertex);
        }
        conflicts_ /= 2;
    }

    void recolor(int vertex, int new_color, std::uint64_t step) {
        const int old_color = colors_[vertex];
        const int delta = costs_[vertex][new_color] - costs_[vertex][old_color];
        conflicts_ += delta;
        std::vector<int> touched;
        touched.reserve(problem_.adjacent[old_color][vertex].size() +
                        problem_.adjacent[new_color][vertex].size());
        for (int other : problem_.adjacent[old_color][vertex]) {
            --costs_[other][old_color];
            touched.push_back(other);
        }
        for (int other : problem_.adjacent[new_color][vertex]) {
            ++costs_[other][new_color];
            touched.push_back(other);
        }
        colors_[vertex] = new_color;
        tabu_[vertex][old_color] = step + 7 + (rng_() % 19);
        std::sort(touched.begin(), touched.end());
        touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
        for (int other : touched) refresh_bad(other);
        refresh_bad(vertex);
    }

    void publish_solution() {
        rebuild();
        if (conflicts_ != 0) return;
        std::lock_guard lock(shared_.result_mutex);
        if (shared_.solution.empty()) {
            shared_.solution = colors_;
            shared_.stop.store(true);
        }
        shared_.moves.fetch_add(moves_);
    }

    const Problem& problem_;
    Shared& shared_;
    std::mt19937_64 rng_;
    std::vector<int> colors_;
    std::vector<std::array<int, 4>> costs_;
    std::vector<int> bad_;
    std::vector<int> bad_position_;
    std::vector<std::array<std::uint64_t, 4>> tabu_;
    std::vector<int> best_colors_;
    long long conflicts_ = 0;
    long long best_conflicts_ = 0;
    std::uint64_t moves_ = 0;
    int worker_;
};

} // namespace

int main(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (i + 1 >= argc) {
            std::cerr << "missing value for " << arg << '\n';
            return 2;
        }
        const char* value = argv[++i];
        if (arg == "--base") options.base = value;
        else if (arg == "--initial") options.initial = value;
        else if (arg == "--output") options.output = value;
        else if (arg == "--seed") {
            try { options.seed = std::stoull(value); }
            catch (...) { std::cerr << "invalid seed\n"; return 2; }
        } else {
            int parsed = 0;
            if (!positive_integer(value, parsed)) {
                std::cerr << "invalid positive integer for " << arg << '\n';
                return 2;
            }
            if (arg == "--width") options.width = parsed;
            else if (arg == "--seconds") options.seconds = parsed;
            else if (arg == "--threads") options.threads = parsed;
            else { std::cerr << "unknown option: " << arg << '\n'; return 2; }
        }
    }
    if (options.base.empty() || options.threads > 64) {
        std::cerr << "--base is required; --threads must be at most 64\n";
        return 2;
    }

    std::vector<int> base_colors;
    if (!read_colors(options.base, base_colors) ||
        std::any_of(base_colors.begin(), base_colors.end(), [](int c) { return c < 0 || c > 3; })) {
        std::cerr << "invalid k=4 base coloring\n";
        return 2;
    }
    const int base_size = static_cast<int>(base_colors.size());
    const int a = base_size + 1;
    const int b = 3 * a + 2;
    if (options.width > b + 3) {
        std::cerr << "requested wing exceeds the proved M <= 2*b+3 regime\n";
        return 2;
    }

    std::array<std::vector<bool>, 4> difference;
    for (auto& values : difference) values.resize(2 * base_size + 1, false);
    std::array<std::vector<int>, 4> members;
    for (int value = 1; value <= base_size; ++value) members[base_colors[value - 1]].push_back(value);
    for (int color = 0; color < 4; ++color) {
        const auto& group = members[color];
        for (std::size_t i = 0; i < group.size(); ++i) {
            for (std::size_t j = i + 1; j < group.size(); ++j) {
                difference[color][group[i] + group[j]] = true;
            }
        }
    }

    Problem problem(options.width);
    for (int color = 0; color < 4; ++color) {
        for (int delta = 1; delta < static_cast<int>(difference[color].size()); ++delta) {
            if (!difference[color][delta]) continue;
            for (int vertex = 0; vertex + delta < options.width; ++vertex) {
                problem.adjacent[color][vertex].push_back(vertex + delta);
                problem.adjacent[color][vertex + delta].push_back(vertex);
                ++problem.edges;
            }
        }
    }

    std::vector<int> initial_wing;
    if (!options.initial.empty()) {
        std::vector<int> full;
        if (!read_colors(options.initial, full) || static_cast<int>(full.size()) < b) {
            std::cerr << "invalid initial full coloring\n";
            return 2;
        }
        if (!std::equal(base_colors.begin(), base_colors.end(), full.begin()) ||
            !std::all_of(full.begin() + base_size, full.begin() + b,
                         [](int c) { return c == 4; })) {
            std::cerr << "initial coloring does not match the fixed Zone-1/Zone-2 base\n";
            return 2;
        }
        initial_wing.assign(full.begin() + b, full.end());
        if (!std::all_of(initial_wing.begin(), initial_wing.end(), [](int c) { return c >= 0 && c < 4; })) {
            std::cerr << "initial Zone-3 colors must be in 0..3\n";
            return 2;
        }
    }

    Shared shared;
    shared.deadline = Clock::now() + std::chrono::seconds(options.seconds);
    std::vector<std::thread> workers;
    for (int worker = 0; worker < options.threads; ++worker) {
        workers.emplace_back([&, worker] {
            Search search(problem, shared, initial_wing,
                          options.seed + 0x9e3779b97f4a7c15ULL * (worker + 1), worker);
            search.run();
        });
    }
    for (auto& thread : workers) thread.join();

    if (!shared.solution.empty()) {
        std::ofstream output(options.output);
        const int final_m = b + options.width;
        output << "{\"k\":5,\"m\":" << final_m << ",\"colors\":[";
        for (int i = 0; i < base_size; ++i) {
            if (i) output << ',';
            output << base_colors[i];
        }
        for (int i = base_size; i < b; ++i) output << ",4";
        for (int color : shared.solution) output << ',' << color;
        output << "]}\n";
        std::cout << "FOUND M=" << final_m << " wing=" << options.width
                  << " edges=" << problem.edges << " moves=" << shared.moves.load() << '\n';
        return output ? 0 : 1;
    }
    if (!shared.best_wing.empty()) {
        std::ofstream output(options.output);
        const int final_m = b + options.width;
        output << "{\"k\":5,\"m\":" << final_m << ",\"colors\":[";
        for (int i = 0; i < base_size; ++i) {
            if (i) output << ',';
            output << base_colors[i];
        }
        for (int i = base_size; i < b; ++i) output << ",4";
        for (int color : shared.best_wing) output << ',' << color;
        output << "]}\n";
        if (!output) return 1;
    }
    std::cout << "NO_SOLUTION width=" << options.width << " edges=" << problem.edges
              << " best_conflicts=" << shared.best_conflicts.load()
              << " moves=" << shared.moves.load()
              << (shared.best_wing.empty() ? "" : " partial_written=1") << '\n';
    return 0;
}