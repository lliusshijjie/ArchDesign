#include "scenarios.hpp"

#include "search_lab.hpp"

#include <iostream>

namespace {

using review::Plan;
using review::QueryResult;
using review::Segment;

constexpr std::size_t threshold = 3;
constexpr Filter broad{'A', 1, 3};
constexpr Filter narrow{'A', 2, 3};

std::vector<Segment> fixture() {
    const Layer chain{{1}, {0, 2}, {1, 3}, {2}};
    return {
        {"base", 0, {{4.0, 6.0, 1.0, 9.0}, {chain}, 0},
         {{'A', 2}, {'A', 1}, {'A', 2}, {'A', 1}}},
        {"delta", 4, {{2.0, 0.5}, {}, 0}, {{'A', 2}, {'B', 2}}},
    };
}

void print_ids(const std::vector<NodeId>& ids) {
    std::cout << '[';
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (i != 0) {
            std::cout << ',';
        }
        std::cout << ids[i];
    }
    std::cout << ']';
}

void print_best(const std::optional<Hit>& hit) {
    if (hit) {
        std::cout << hit->id;
    } else {
        std::cout << '-';
    }
}

void print_result(std::string_view name, const QueryResult& result, const QueryResult& exact) {
    std::cout << name << '\n';
    std::size_t score_count = 0;
    for (const auto& segment : result.segments) {
        std::cout << "  " << segment.name << " bounds=[" << segment.bounds.min << ','
                  << segment.bounds.max << "] route="
                  << (segment.route == Route::graph ? "graph" : "scan") << " eligible=";
        print_ids(segment.eligible);
        std::cout << " scored=";
        print_ids(segment.scored);
        std::cout << " expanded=";
        print_ids(segment.expanded);
        std::cout << " local_top1=";
        print_best(segment.best);
        std::cout << '\n';
        score_count += segment.scored.size();
    }
    std::cout << "  top1=";
    print_best(result.best);
    std::cout << " exact=";
    print_best(exact.best);
    if (exact.best) {
        std::cout << " recall@1=" << (result.best && result.best->id == exact.best->id);
    }
    std::cout << " vector_scores=" << score_count << '\n';
}

bool top_is(const QueryResult& result, NodeId id) {
    return result.best && result.best->id == id;
}

bool check(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
    }
    return condition;
}

} // namespace

bool run_baseline() {
    const auto segments = fixture();
    const auto exact = review::search(segments, {0.0, broad, 2, Plan::exact}, threshold);
    const auto adaptive = review::search(segments, {0.0, broad, 2}, threshold);
    const auto empty = review::search(segments, {0.0, {'Z', 1, 3}, 2, Plan::force_graph}, threshold);
    print_result("broad exact", exact, exact);
    print_result("broad adaptive ef=2", adaptive, exact);
    return check(top_is(exact, 2) && top_is(adaptive, 2) &&
                     exact.segments.at(0).route == Route::scan &&
                     adaptive.segments.at(0).route == Route::graph &&
                     adaptive.segments.at(1).route == Route::scan &&
                     adaptive.segments.at(1).best && adaptive.segments.at(1).best->id == 4 &&
                     adaptive.segments.at(1).scored == std::vector<NodeId>{4} && !empty.best &&
                     empty.segments.at(0).scored.empty() && empty.segments.at(1).scored.empty(),
                 "mixed routes must agree with exact and preserve the tenant constraint");
}

bool run_budget_regression() {
    const auto segments = fixture();
    const auto exact = review::search(segments, {0.0, broad, 1, Plan::exact}, threshold);
    const auto small = review::search(segments, {0.0, broad, 1}, threshold);
    const auto wider = review::search(segments, {0.0, broad, 2}, threshold);
    print_result("broad adaptive ef=1", small, exact);
    print_result("broad adaptive ef=2", wider, exact);
    return check(top_is(exact, 2) && top_is(small, 4) && top_is(wider, 2) &&
                     small.segments.at(0).scored == std::vector<NodeId>{0, 1} &&
                     small.segments.at(0).expanded == std::vector<NodeId>{0} &&
                     wider.segments.at(0).scored == std::vector<NodeId>{0, 1, 2, 3} &&
                     wider.segments.at(0).expanded == std::vector<NodeId>{0, 1, 2},
                 "only the wider search should expand the eligible bridge");
}

bool run_filter_regression() {
    const auto segments = fixture();
    const auto exact = review::search(segments, {0.0, narrow, 8, Plan::exact}, threshold);
    const auto broad_graph = review::search(segments, {0.0, broad, 8, Plan::force_graph}, threshold);
    const auto narrow_graph = review::search(segments, {0.0, narrow, 8, Plan::force_graph}, threshold);
    const auto adaptive = review::search(segments, {0.0, narrow, 8}, threshold);
    print_result("narrow forced graph ef=8", narrow_graph, exact);
    print_result("narrow adaptive ef=8", adaptive, exact);
    return check(top_is(exact, 2) && top_is(broad_graph, 2) &&
                     top_is(narrow_graph, 4) && top_is(adaptive, 2) &&
                     narrow_graph.segments.at(0).eligible == std::vector<NodeId>{0, 2} &&
                     narrow_graph.segments.at(0).scored == std::vector<NodeId>{0} &&
                     adaptive.segments.at(0).route == Route::scan &&
                     adaptive.segments.at(0).scored == std::vector<NodeId>{0, 2},
                 "the narrow filter must cut the graph path, while a scan still scores both matches");
}
