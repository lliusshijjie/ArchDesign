#include "quantization_lab.hpp"

#include "scalar_index.hpp"

#include <array>
#include <iomanip>
#include <iostream>
#include <span>
#include <vector>

namespace {

constexpr Coordinates zero{0.0, 0.0};
constexpr std::array neighbors{
    Point{0, {0.55, 0.0}}, Point{1, {0.49, 0.49}}, Point{2, {0.45, 0.45}},
    Point{3, {0.49, -0.49}}, Point{4, {1.3, 0.1}}, Point{5, {-1.6, 0.1}},
};

std::vector<int> ids(std::span<const Hit> hits) {
    std::vector<int> result;
    result.reserve(hits.size());
    for (const auto& hit : hits) {
        result.push_back(hit.id);
    }
    return result;
}

void print_ids(std::span<const Hit> hits) {
    std::cout << '[';
    bool first = true;
    for (const auto& hit : hits) {
        if (!first) {
            std::cout << ' ';
        }
        std::cout << hit.id;
        first = false;
    }
    std::cout << ']';
}

void print(std::string_view label, std::span<const Hit> exact, const Ranking& ranking) {
    std::cout << label << " exact=";
    print_ids(exact);
    std::cout << " pool=";
    print_ids(ranking.candidates);
    std::cout << " hits=";
    print_ids(ranking.hits);
    std::cout << " coverage=" << std::fixed << std::setprecision(2) << recall_at_k(exact, ranking.candidates).value()
              << " recall=" << recall_at_k(exact, ranking.hits).value()
              << " quantized_scores=" << ranking.quantized_scores
              << " original_scores=" << ranking.original_scores << '\n';
}

bool ordering() {
    const ScalarIndex index(neighbors, ScalarQuantizer(-2.0, 2.0, 4));
    const auto exact = top_k(neighbors, zero, 2);
    const auto approximate = index.search(zero, 2, 4, false);
    print("quantized only (B=4)", exact.hits, approximate);
    return ids(exact.hits) == std::vector{0, 2} &&
           ids(approximate.candidates) == std::vector{1, 2, 3, 0} &&
           ids(approximate.hits) == std::vector{1, 2} && approximate.original_scores == 0 &&
           approximate.quantized_scores == neighbors.size();
}

bool candidate_budget() {
    const ScalarIndex index(neighbors, ScalarQuantizer(-2.0, 2.0, 4));
    const auto exact = top_k(neighbors, zero, 2);
    const auto narrow = index.search(zero, 2, 2, true);
    const auto intermediate = index.search(zero, 2, 3, true);
    const auto wide = index.search(zero, 2, 4, true);
    const auto full = index.search(zero, 2, 6, true);
    print("rescore (B=2)", exact.hits, narrow);
    print("rescore (B=3)", exact.hits, intermediate);
    print("rescore (B=4)", exact.hits, wide);
    print("rescore (B=6)", exact.hits, full);
    return ids(narrow.hits) == std::vector{2, 1} && ids(intermediate.hits) == ids(narrow.hits) &&
           ids(wide.hits) == ids(exact.hits) && ids(full.hits) == ids(exact.hits) &&
           narrow.original_scores == 2 && intermediate.original_scores == 3 && wide.original_scores == 4 &&
           full.original_scores == 6 && wide.quantized_scores == neighbors.size();
}

bool clipping() {
    constexpr Coordinates query{5.2, 0.0};
    constexpr std::array points{
        Point{0, {2.1, 0.0}}, Point{1, {3.1, 0.0}}, Point{2, {5.1, 0.0}},
        Point{3, {7.5, 0.0}}, Point{4, {0.0, 0.0}},
    };
    const ScalarQuantizer narrow_scale(-2.0, 2.0, 4);
    const ScalarQuantizer wider_scale(0.0, 8.0, 4);
    const ScalarIndex narrow_index(points, narrow_scale);
    const ScalarIndex wider_index(points, wider_scale);
    const auto exact = top_k(points, query, 1);
    const auto narrow = narrow_index.search(query, 1, 2, true);
    const auto wider = wider_index.search(query, 1, 2, true);
    print("clipped range [-2,2]", exact.hits, narrow);
    print("covering range [0,8]", exact.hits, wider);
    return narrow_scale.encode(points[0].position) == narrow_scale.encode(points[2].position) &&
           ids(exact.hits) == std::vector{2} && ids(narrow.candidates) == std::vector{0, 1} &&
           ids(narrow.hits) == std::vector{1} && ids(wider.candidates) == std::vector{2, 1} &&
           ids(wider.hits) == ids(exact.hits) && narrow.original_scores == 2 && wider.original_scores == 2;
}

} // namespace

bool run_quantization_scenario(std::string_view name) {
    if (name == "ordering") {
        return ordering();
    }
    if (name == "coverage") {
        return candidate_budget();
    }
    if (name == "clipping") {
        return clipping();
    }
    std::cerr << "Unknown scenario: " << name << '\n';
    return false;
}
