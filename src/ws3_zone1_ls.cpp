#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
using Edge = std::array<int, 4>;

struct Options {
    int n = 368;
    int seconds = 60;
    int threads = 8;
    std::uint64_t seed = 20270101;
    std::string output = "attempts/zone1_ls_candidates.jsonl";
    std::string initial;
    bool self_test = false;
    bool optimize_d = false;
};

struct Problem {
    explicit Problem(int limit) : n(limit), incidence(limit + 1) {
        for (int fourth = 1; fourth <= n; ++fourth) {
            for (int first = 1; first < fourth; ++first) {
                for (int second = first + 1; second < fourth; ++second) {
                    const int third = fourth - first - second;
                    if (third > second && third < fourth) {
                        const int id = static_cast<int>(edges.size());
                        edges.push_back({first, second, third, fourth});
                        for (int value : edges.back()) incidence[value].push_back(id);
                    }
                }
            }
        }
    }

    int n;
    std::vector<Edge> edges;
    std::vector<std::vector<int>> incidence;
};

struct Shared {
    Clock::time_point deadline;
    std::atomic<bool> stop{false};
    std::atomic<bool> drift{false};
    std::atomic<int> best_prefix{0};
    std::atomic<std::uint64_t> flips{0};
    std::atomic<std::uint64_t> restarts{0};
    std::atomic<std::uint64_t> d_improvements{0};
    std::mutex output_mutex;
    std::mutex console_mutex;
};

class State {
public:
    explicit State(const Problem& problem)
        : problem_(problem), colors_(problem.n + 1, -1), position_(problem.n + 1, -1),
          two_sum_(4, std::vector<int>(std::max(problem.n, 450) + 1)),
          violated_(problem.edges.size()),
          edge_position_(problem.edges.size(), -1) {}

    void randomize(std::mt19937_64& rng, const std::vector<int>& initial_colors = {}) {
        for (auto& group : members_) group.clear();
        for (auto& sums : two_sum_) std::fill(sums.begin(), sums.end(), 0);
        std::fill(colors_.begin(), colors_.end(), -1);
        std::fill(position_.begin(), position_.end(), -1);
        std::fill(violated_.begin(), violated_.end(), false);
        std::fill(edge_position_.begin(), edge_position_.end(), -1);
        unsatisfied_.clear();
        conflicts_ = 0;
        d_cost_ = 0.0;
        formula_error_ = false;

        std::uniform_int_distribution<int> color_dist(0, 3);
        for (int value = 1; value <= problem_.n; ++value) {
            const int color = value <= static_cast<int>(initial_colors.size())
                                  ? initial_colors[value - 1]
                                  : color_dist(rng);
            add_member(value, color);
        }
        for (int edge_id = 0; edge_id < static_cast<int>(problem_.edges.size()); ++edge_id) {
            if (is_violated(edge_id)) activate(edge_id);
        }
        conflicts_ = static_cast<long long>(unsatisfied_.size());
    }

    long long conflicts() const { return conflicts_; }
    std::uint64_t flips() const { return flips_; }
    bool formula_error() const { return formula_error_; }
    const std::vector<int>& colors() const { return colors_; }
    double d_cost() const { return d_cost_; }

    double naive_d_cost() const {
        double result = 0.0;
        for (int color = 0; color < 4; ++color) {
            std::vector<bool> sums(std::min(450, 2 * problem_.n) + 1, false);
            for (std::size_t i = 0; i < members_[color].size(); ++i) {
                for (std::size_t j = i + 1; j < members_[color].size(); ++j) {
                    const int sum = members_[color][i] + members_[color][j];
                    if (sum < static_cast<int>(sums.size())) sums[sum] = true;
                }
            }
            for (int sum = 1; sum < static_cast<int>(sums.size()); ++sum) {
                if (sums[sum]) result += d_weight(sum);
            }
        }
        return result;
    }

    long long naive_count() const {
        long long result = 0;
        for (const Edge& edge : problem_.edges) {
            const int color = colors_[edge[0]];
            if (color >= 0 && colors_[edge[1]] == color && colors_[edge[2]] == color &&
                colors_[edge[3]] == color) {
                ++result;
            }
        }
        return result;
    }

    bool check_exact() const {
        return !formula_error_ && conflicts_ == naive_count() &&
               conflicts_ == static_cast<long long>(unsatisfied_.size()) &&
               std::abs(d_cost_ - naive_d_cost()) < 1e-10;
    }

    int valid_prefix() const {
        int first_conflicting_fourth = problem_.n + 1;
        for (int edge_id : unsatisfied_) {
            first_conflicting_fourth =
                std::min(first_conflicting_fourth, problem_.edges[edge_id][3]);
        }
        return std::min(problem_.n, first_conflicting_fourth - 1);
    }

    int proposed_color(int value, std::mt19937_64& rng, std::uint64_t proposal) {
        const int old_color = colors_[value];
        unassign(value);
        if (formula_error_) return old_color;

        std::array<long long, 4> costs{};
        long long minimum = std::numeric_limits<long long>::max();
        for (int color = 0; color < 4; ++color) {
            costs[color] = count_added(value, color);
            minimum = std::min(minimum, costs[color]);
        }
        if (formula_error_) return old_color;

        const std::uint64_t phase = proposal % 30000;
        const double temperature = 14.0 * std::pow(0.035, static_cast<double>(phase) / 30000.0);
        std::array<double, 4> weights{};
        double weight_sum = 0.0;
        for (int color = 0; color < 4; ++color) {
            weights[color] = std::exp(-static_cast<double>(costs[color] - minimum) / temperature);
            weight_sum += weights[color];
        }
        std::uniform_real_distribution<double> draw(0.0, weight_sum);
        double selected = draw(rng);
        int new_color = 3;
        for (int color = 0; color < 4; ++color) {
            selected -= weights[color];
            if (selected <= 0.0) {
                new_color = color;
                break;
            }
        }
        assign(value, new_color, costs[new_color]);
        return new_color;
    }

    bool optimize_d_move(std::mt19937_64& rng, std::uint64_t proposal) {
        if (conflicts_ != 0) return false;
        std::uniform_int_distribution<int> value_dist(1, problem_.n);
        const int value = value_dist(rng);
        const int old_color = colors_[value];
        unassign(value);
        if (formula_error_) return false;

        std::array<long long, 4> conflict_costs{};
        std::array<double, 4> d_costs{};
        double minimum = std::numeric_limits<double>::infinity();
        for (int color = 0; color < 4; ++color) {
            conflict_costs[color] = count_added(value, color);
            d_costs[color] = added_d_cost(value, color);
            if (conflict_costs[color] == 0) minimum = std::min(minimum, d_costs[color]);
        }
        if (formula_error_) return false;
        if (!std::isfinite(minimum)) {
            formula_error_ = true;
            return false;
        }

        const std::uint64_t phase = proposal % 50000;
        const double temperature = 0.04 * std::pow(0.025, static_cast<double>(phase) / 50000.0);
        std::array<double, 4> weights{};
        double weight_sum = 0.0;
        for (int color = 0; color < 4; ++color) {
            if (conflict_costs[color] == 0) {
                weights[color] = std::exp(-(d_costs[color] - minimum) / temperature);
                weight_sum += weights[color];
            }
        }
        std::uniform_real_distribution<double> draw(0.0, weight_sum);
        double selected = draw(rng);
        int new_color = old_color;
        for (int color = 0; color < 4; ++color) {
            selected -= weights[color];
            if (selected <= 0.0 && weights[color] > 0.0) {
                new_color = color;
                break;
            }
        }
        assign(value, new_color, conflict_costs[new_color]);
        ++flips_;
        return new_color != old_color;
    }

    void recolor(int value, int new_color) {
        if (colors_[value] == new_color) return;
        unassign(value);
        if (formula_error_) return;
        const long long added = count_added(value, new_color);
        if (formula_error_) return;
        assign(value, new_color, added);
        ++flips_;
    }

    int random_conflict_vertex(std::mt19937_64& rng) const {
        std::uniform_int_distribution<int> edge_dist(0, static_cast<int>(unsatisfied_.size()) - 1);
        std::uniform_int_distribution<int> slot_dist(0, 3);
        return problem_.edges[unsatisfied_[edge_dist(rng)]][slot_dist(rng)];
    }

private:
    static double d_weight(int sum) { return 1.0 / static_cast<double>(sum + 10); }

    double added_d_cost(int value, int color) const {
        double result = 0.0;
        for (int other : members_[color]) {
            const int sum = value + other;
            if (sum <= 450 && two_sum_[color][sum] == 0) {
                result += d_weight(sum);
            }
        }
        return result;
    }
    bool is_violated(int edge_id) const {
        const Edge& edge = problem_.edges[edge_id];
        const int color = colors_[edge[0]];
        return color >= 0 && colors_[edge[1]] == color && colors_[edge[2]] == color &&
               colors_[edge[3]] == color;
    }

    void activate(int edge_id) {
        if (violated_[edge_id]) return;
        violated_[edge_id] = true;
        edge_position_[edge_id] = static_cast<int>(unsatisfied_.size());
        unsatisfied_.push_back(edge_id);
    }

    void deactivate(int edge_id) {
        if (!violated_[edge_id]) return;
        const int slot = edge_position_[edge_id];
        const int moved = unsatisfied_.back();
        unsatisfied_[slot] = moved;
        edge_position_[moved] = slot;
        unsatisfied_.pop_back();
        edge_position_[edge_id] = -1;
        violated_[edge_id] = false;
    }

    void remove_member(int value, int color) {
        for (int other : members_[color]) {
            if (other == value) continue;
            const int sum = value + other;
            if (sum <= std::max(problem_.n, 450)) {
                --two_sum_[color][sum];
                if (sum <= 450 && two_sum_[color][sum] == 0) d_cost_ -= d_weight(sum);
            }
        }
        const int slot = position_[value];
        const int moved = members_[color].back();
        members_[color][slot] = moved;
        position_[moved] = slot;
        members_[color].pop_back();
        position_[value] = -1;
        colors_[value] = -1;
    }

    void add_member(int value, int color) {
        for (int other : members_[color]) {
            const int sum = value + other;
            if (sum <= std::max(problem_.n, 450)) {
                if (sum <= 450 && two_sum_[color][sum] == 0) d_cost_ += d_weight(sum);
                ++two_sum_[color][sum];
            }
        }
        colors_[value] = color;
        position_[value] = static_cast<int>(members_[color].size());
        members_[color].push_back(value);
    }

    long long count_added(int value, int color) {
        long long fourth_role_sum = 0;
        for (int third : members_[color]) {
            if (third >= value) continue;
            const int pair_sum = value - third;
            int pairs = two_sum_[color][pair_sum];
            const int repeated_member = value - 2 * third;
            if (repeated_member >= 1 && repeated_member <= problem_.n &&
                repeated_member != third && colors_[repeated_member] == color) {
                --pairs;
            }
            fourth_role_sum += pairs;
        }
        if (fourth_role_sum % 3 != 0) {
            formula_error_ = true;
            return 0;
        }

        long long summand_role_count = 0;
        for (int fourth : members_[color]) {
            if (fourth > value) {
                summand_role_count += two_sum_[color][fourth - value];
            }
        }
        return fourth_role_sum / 3 + summand_role_count;
    }

    void unassign(int value) {
        const int old_color = colors_[value];
        if (conflicts_ != 0) {
            for (int edge_id : problem_.incidence[value]) deactivate(edge_id);
        }
        remove_member(value, old_color);
        const long long removed = count_added(value, old_color);
        if (formula_error_ || removed > conflicts_) {
            formula_error_ = true;
            return;
        }
        conflicts_ -= removed;
    }

    void assign(int value, int color, long long added) {
        add_member(value, color);
        conflicts_ += added;
        if (added != 0) {
            for (int edge_id : problem_.incidence[value]) {
                if (is_violated(edge_id)) activate(edge_id);
            }
        }
    }

    const Problem& problem_;
    std::vector<int> colors_;
    std::vector<int> position_;
    std::array<std::vector<int>, 4> members_;
    std::vector<std::vector<int>> two_sum_;
    std::vector<bool> violated_;
    std::vector<int> edge_position_;
    std::vector<int> unsatisfied_;
    long long conflicts_ = 0;
    double d_cost_ = 0.0;
    std::uint64_t flips_ = 0;
    bool formula_error_ = false;
};

void write_json(std::ostream& out, int limit, const std::vector<int>& colors) {
    out << "{\"k\":4,\"m\":" << limit << ",\"colors\":[";
    for (int value = 1; value <= limit; ++value) {
        if (value > 1) out << ',';
        out << colors[value];
    }
    out << "]}\n";
}

class Worker {
public:
    Worker(const Options& options, Shared& shared, const Problem& problem,
           const std::vector<int>& initial_colors, int id)
        : options_(options), shared_(shared), problem_(problem), id_(id),
          rng_(options.seed + 0x9e3779b97f4a7c15ULL * static_cast<std::uint64_t>(id + 1)),
          state_(problem), initial_colors_(initial_colors) {}

    void run() {
        std::uint64_t proposal = 0;
        state_.randomize(rng_, initial_colors_);
        if (!check_drift("initial")) return;
        record_best(proposal);
        if (state_.conflicts() == 0) local_best_d_cost_ = state_.d_cost();

        while (!shared_.stop.load() && Clock::now() < shared_.deadline) {
            if (state_.conflicts() == 0) {
                record_best(proposal);
                if (!options_.optimize_d) break;
                const bool changed = state_.optimize_d_move(rng_, proposal++);
                if (state_.formula_error()) {
                    check_drift("D-cost update");
                    return;
                }
                if (changed) {
                    ++flips_local_;
                    if (flips_local_ % 5000 == 0 && !check_drift("D-cost periodic")) return;
                    record_d_candidate();
                }
                continue;
            }
            const int value = state_.random_conflict_vertex(rng_);
            const int old_color = state_.colors()[value];
            const int new_color = state_.proposed_color(value, rng_, proposal++);
            if (state_.formula_error()) {
                check_drift("two_sum formula");
                return;
            }
            if (new_color != old_color) {
                ++flips_local_;
                if (flips_local_ % 5000 == 0 && !check_drift("periodic")) return;
                if (flips_local_ % 1000 == 0 || state_.conflicts() == 0) record_best(proposal);
            }
            if (proposal - last_improvement_ >= 120000 && proposal % 30000 == 0) {
                state_.randomize(rng_, initial_colors_);
                ++restarts_local_;
                last_improvement_ = proposal;
                if (!check_drift("restart")) return;
                record_best(proposal);
            }
        }
        record_best(proposal);
        shared_.flips.fetch_add(flips_local_);
        shared_.restarts.fetch_add(restarts_local_);
    }

private:
    bool check_drift(const char* when) {
        if (state_.check_exact()) return true;
        shared_.drift.store(true);
        shared_.stop.store(true);
        std::lock_guard lock(shared_.console_mutex);
        std::cerr << "DRIFT worker=" << id_ << " n=" << problem_.n << " at=" << when
                  << " incremental=" << state_.conflicts() << " naive=" << state_.naive_count()
                  << " active=" << state_.valid_prefix() << '\n';
        return false;
    }

    void record_best(std::uint64_t proposal) {
        const int prefix = state_.valid_prefix();
        if (prefix > local_best_prefix_) {
            local_best_prefix_ = prefix;
            last_improvement_ = proposal;
        } else if (state_.conflicts() != 0) {
            return;
        }
        std::lock_guard lock(shared_.output_mutex);
        if (prefix > shared_.best_prefix.load()) {
            std::ofstream output(options_.output, std::ios::app);
            if (output) write_json(output, prefix, state_.colors());
            shared_.best_prefix.store(prefix);
            std::lock_guard console_lock(shared_.console_mutex);
            std::cout << "BEST worker=" << id_ << " zone1_m=" << prefix
                      << " conflicts=" << state_.conflicts() << " flips=" << flips_local_ << '\n';
        }
        if (!options_.optimize_d && prefix == problem_.n && state_.conflicts() == 0) {
            shared_.stop.store(true);
        }
    }

    void record_d_candidate() {
        const double cost = state_.d_cost();
        if (cost >= local_best_d_cost_ - 0.002) return;
        local_best_d_cost_ = cost;
        std::lock_guard lock(shared_.output_mutex);
        std::ofstream output(options_.output, std::ios::app);
        if (output) write_json(output, problem_.n, state_.colors());
        shared_.d_improvements.fetch_add(1);
        std::lock_guard console_lock(shared_.console_mutex);
        std::cout << "D_BEST worker=" << id_ << " n=" << problem_.n << " cost=" << cost
                  << " flips=" << flips_local_ << '\n';
    }

    const Options& options_;
    Shared& shared_;
    const Problem& problem_;
    int id_;
    std::mt19937_64 rng_;
    State state_;
    const std::vector<int>& initial_colors_;
    std::uint64_t flips_local_ = 0;
    std::uint64_t restarts_local_ = 0;
    std::uint64_t last_improvement_ = 0;
    int local_best_prefix_ = 0;
    double local_best_d_cost_ = std::numeric_limits<double>::infinity();
};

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

bool load_initial_colors(const std::string& path, std::vector<int>& colors) {
    std::ifstream input(path);
    if (!input) return false;
    const std::string document((std::istreambuf_iterator<char>(input)), {});
    const std::size_t key = document.find("\"colors\"");
    if (key == std::string::npos) return false;
    const std::size_t opening = document.find('[', key);
    const std::size_t closing = document.find(']', opening);
    if (opening == std::string::npos || closing == std::string::npos) return false;

    std::size_t position = opening + 1;
    while (position < closing) {
        while (position < closing &&
               (std::isspace(static_cast<unsigned char>(document[position])) ||
                document[position] == ',')) {
            ++position;
        }
        if (position == closing) break;
        char* end = nullptr;
        const long color = std::strtol(document.c_str() + position, &end, 10);
        if (end == document.c_str() + position || color < 0 || color > 4) return false;
        position = static_cast<std::size_t>(end - document.c_str());
        colors.push_back(static_cast<int>(color));
    }
    return !colors.empty();
}

int self_test() {
    for (int n : {20, 40, 80}) {
        Problem problem(n);
        State state(problem);
        std::mt19937_64 rng(20270101 + n);
        state.randomize(rng);
        if (!state.check_exact()) {
            std::cerr << "DRIFT self-test initialization n=" << n << '\n';
            return 1;
        }
        std::uniform_int_distribution<int> value_dist(1, n);
        std::uniform_int_distribution<int> color_dist(0, 3);
        constexpr int test_flips = 5000;
        for (int flip = 1; flip <= test_flips; ++flip) {
            const int value = value_dist(rng);
            state.recolor(value, color_dist(rng));
            if (!state.check_exact()) {
                std::cerr << "DRIFT self-test n=" << n << " flip=" << flip
                          << " incremental=" << state.conflicts()
                          << " naive=" << state.naive_count() << '\n';
                return 1;
            }
        }
        std::cout << "PASS self-test n=" << n << " flips=" << test_flips
                  << " hyperedges=" << problem.edges.size() << '\n';
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    Options options;
    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        if (argument == "--self-test") {
            options.self_test = true;
            continue;
        }
        if (argument == "--optimize-d") {
            options.optimize_d = true;
            continue;
        }
        if (index + 1 >= argc) {
            std::cerr << "missing value for " << argument << '\n';
            return 2;
        }
        const char* value = argv[++index];
        if (argument == "--output") {
            options.output = value;
        } else if (argument == "--initial") {
            options.initial = value;
        } else if (argument == "--seed") {
            try {
                options.seed = std::stoull(value);
            } catch (...) {
                std::cerr << "invalid seed\n";
                return 2;
            }
        } else {
            int parsed = 0;
            if (!positive_integer(value, parsed)) {
                std::cerr << "invalid positive integer for " << argument << '\n';
                return 2;
            }
            if (argument == "--n") options.n = parsed;
            else if (argument == "--seconds") options.seconds = parsed;
            else if (argument == "--threads") options.threads = parsed;
            else {
                std::cerr << "unknown option: " << argument << '\n';
                return 2;
            }
        }
    }
    if (options.self_test) return self_test();
    if (options.n < 1 || options.threads > 64) {
        std::cerr << "n must be positive and threads must be at most 64\n";
        return 2;
    }

    std::vector<int> initial_colors;
    if (!options.initial.empty() &&
        !load_initial_colors(options.initial, initial_colors)) {
        std::cerr << "invalid initial coloring or prefix longer than n\n";
        return 2;
    }
    if (options.optimize_d && initial_colors.empty()) {
        std::cerr << "--optimize-d requires an initial coloring prefix\n";
        return 2;
    }
    for (int value = 0; value < std::min(options.n, static_cast<int>(initial_colors.size())); ++value) {
        if (initial_colors[value] > 3) {
            std::cerr << "initial Zone-1 prefix must use colors 0..3\n";
            return 2;
        }
    }

    Problem problem(options.n);
    Shared shared;
    shared.deadline = Clock::now() + std::chrono::seconds(options.seconds);
    std::vector<std::thread> workers;
    for (int id = 0; id < options.threads; ++id) {
        workers.emplace_back([&, id] {
            Worker worker(options, shared, problem, initial_colors, id);
            worker.run();
        });
    }
    for (auto& worker : workers) worker.join();

    const double seconds = std::chrono::duration<double>(Clock::now() -
                                                         (shared.deadline -
                                                          std::chrono::seconds(options.seconds)))
                               .count();
    const auto flips = shared.flips.load();
    std::cout << "SUMMARY n=" << options.n << " best_prefix=" << shared.best_prefix.load()
              << " flips=" << flips << " flips_per_second="
              << (seconds > 0.0 ? static_cast<double>(flips) / seconds : 0.0)
              << " restarts=" << shared.restarts.load()
              << " d_improvements=" << shared.d_improvements.load()
              << " hyperedges=" << problem.edges.size()
              << " drift=" << (shared.drift.load() ? "yes" : "no") << '\n';
    return shared.drift.load() ? 1 : 0;
}
