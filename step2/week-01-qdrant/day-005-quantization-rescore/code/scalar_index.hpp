#pragma once

#include "top_k.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

using EncodedVector = std::array<std::uint8_t, 2>;

class ScalarQuantizer {
public:
    ScalarQuantizer(double lower, double upper, std::uint8_t maximum_code);
    EncodedVector encode(Coordinates values) const;

private:
    double lower_;
    double upper_;
    std::uint8_t maximum_code_;
};

struct Ranking {
    std::vector<Hit> candidates;
    std::vector<Hit> hits;
    std::size_t quantized_scores = 0;
    std::size_t original_scores = 0;
};

class ScalarIndex {
public:
    ScalarIndex(std::span<const Point> points, ScalarQuantizer quantizer);
    Ranking search(Coordinates query, std::size_t top, std::size_t shortlist_size, bool rescore) const;

private:
    ScalarQuantizer quantizer_;
    std::vector<Point> originals_;
    std::vector<EncodedVector> encoded_;
};
