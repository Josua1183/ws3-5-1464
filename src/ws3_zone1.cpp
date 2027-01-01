#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

struct Options {
    int n = 368;
    int seconds = 60;
    int threads = 8;
    int solution_limit = 1;
    std::uint64_t seed = 20270101;
    std::string output = "attempts/zone1_candidates.jsonl";
};

struct Shared {
    Clock::time_point deadline;
    std::atomic<int> solutions{0};
    std::atomic<bool> stop{false};
    std::mutex output_mutex;
    std::mutex stats_mutex;
    std::uint64_t nodes = 0;
    int max_prefix = 0;
};

class Search {
public:
    Search(const Options& options, Shared& shared, int worker)
        : n_(options.n), target_solutions_(options.solution_limit), shared_(shared),
          worker_(worker), rng_(options.seed + 0x9e3779b97f4a7c15ULL * (worker + 1)),
          color_(n_ + 1, -1), blocked_(4, std::vector<std::uint16_t>(n_ + 1)),
          members_(4), same_color_pairs_(4), best_prefix_colors_(n_ + 1, -1) {}

    void set_output_path(const std::string& path) { output_path_ = path; }

    void run() {
        dfs(1, 0);
        if (best_prefix_ > 0) write_solution(best_prefix_, best_prefix_colors_, false);
        std::lock_guard lock(shared_.stats_mutex);
        shared_.nodes += nodes_;
        shared_.max_prefix = std::max(shared_.max_prefix, best_prefix_);
    }

private:
    void write_solution(int limit, const std::vector<int>& colors, bool complete) {
        std::lock_guard lock(shared_.output_mutex);
        std::ofstream out(output_path_, std::ios::app);
        if (!out) return;
        out << "{\"k\":4,\"m\":" << limit << ",\"colors\":[";
        for (int value = 1; value <= limit; ++value) {
            if (value > 1) out << ',';
            out << colors[value];
        }
        out << "]}\n";
        if (complete) std::cout << "SOLUTION worker=" << worker_ << " M=" << limit << '\n';
    }

    bool dfs(int value, int used_colors) {
        if (shared_.stop.load(std::memory_order_relaxed) || Clock::now() >= shared_.deadline) {
            return true;
        }
        if (value > n_) {
            const int count = shared_.solutions.fetch_add(1) + 1;
            write_solution(n_, color_, true);
            if (count >= target_solutions_) {
                shared_.stop.store(true);
                return true;
            }
            return false;
        }

        ++nodes_;
        if (value - 1 > best_prefix_) {
            best_prefix_ = value - 1;
            best_prefix_colors_ = color_;
        }

        std::vector<int> choices;
        const int max_color = std::min(3, used_colors);
        for (int color = 0; color <= max_color; ++color) {
            if (blocked_[color][value] == 0) choices.push_back(color);
        }
        std::shuffle(choices.begin(), choices.end(), rng_);
        std::stable_sort(choices.begin(), choices.end(), [this](int left, int right) {
            const auto left_score = members_[left].size() * 4 + same_color_pairs_[left].size();
            const auto right_score = members_[right].size() * 4 + same_color_pairs_[right].size();
            return left_score < right_score;
        });

        for (int color : choices) {
            color_[value] = color;
            const int next_used = used_colors + (color == used_colors ? 1 : 0);
            members_[color].push_back(value);
            const std::size_t old_pair_count = same_color_pairs_[color].size();
            std::vector<int> changed_targets;
            for (const auto& pair : same_color_pairs_[color]) {
                const int target = pair.first + pair.second + value;
                if (target <= n_) {
                    ++blocked_[color][target];
                    changed_targets.push_back(target);
                }
            }
            for (int earlier : members_[color]) {
                if (earlier != value) same_color_pairs_[color].emplace_back(earlier, value);
            }

            const bool stop = dfs(value + 1, next_used);

            same_color_pairs_[color].resize(old_pair_count);
            for (int target : changed_targets) --blocked_[color][target];
            members_[color].pop_back();
            color_[value] = -1;
            if (stop) return true;
        }
        return false;
    }

    int n_;
    int target_solutions_;
    Shared& shared_;
    int worker_;
    std::mt19937_64 rng_;
    std::string output_path_;
    std::vector<int> color_;
    std::vector<std::vector<std::uint16_t>> blocked_;
    std::vector<std::vector<int>> members_;
    std::vector<std::vector<std::pair<int, int>>> same_color_pairs_;
    std::vector<int> best_prefix_colors_;
    std::uint64_t nodes_ = 0;
    int best_prefix_ = 0;
};

bool parse_positive(const char* text, int& value) {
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

} // namespace

int main(int argc, char** argv) {
    Options options;
    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        if (index + 1 >= argc) {
            std::cerr << "missing value for " << argument << '\n';
            return 2;
        }
        const char* value = argv[++index];
        if (argument == "--output") {
            options.output = value;
        } else if (argument == "--seed") {
            try { options.seed = std::stoull(value); }
            catch (...) { std::cerr << "invalid seed\n"; return 2; }
        } else {
            int parsed = 0;
            if (!parse_positive(value, parsed)) {
                std::cerr << "invalid positive integer for " << argument << '\n';
                return 2;
            }
            if (argument == "--n") options.n = parsed;
            else if (argument == "--seconds") options.seconds = parsed;
            else if (argument == "--threads") options.threads = parsed;
            else if (argument == "--solutions") options.solution_limit = parsed;
            else { std::cerr << "unknown option: " << argument << '\n'; return 2; }
        }
    }
    if (options.n < 1 || options.threads > 64) {
        std::cerr << "n must be positive and threads must be at most 64\n";
        return 2;
    }

    Shared shared;
    shared.deadline = Clock::now() + std::chrono::seconds(options.seconds);
    std::vector<std::thread> workers;
    workers.reserve(options.threads);
    for (int worker = 0; worker < options.threads; ++worker) {
        workers.emplace_back([&, worker] {
            Search search(options, shared, worker);
            search.set_output_path(options.output);
            search.run();
        });
    }
    for (auto& worker : workers) worker.join();

    std::cout << "SUMMARY target=" << options.n << " solutions=" << shared.solutions.load()
              << " max_prefix=" << shared.max_prefix << " nodes=" << shared.nodes << '\n';
    return 0;
}