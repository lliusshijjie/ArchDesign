#include "scalar_index.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace {

int code_distance(const EncodedVector& left, const EncodedVector& right) {
    const auto dx = static_cast<int>(left[0]) - static_cast<int>(right[0]);
    const auto dy = static_cast<int>(left[1]) - static_cast<int>(right[1]);
    return dx * dx + dy * dy;
}

struct ScoredIndex {
    std::size_t offset;
    int distance;
};

} // namespace

ScalarQuantizer::ScalarQuantizer(double lower, double upper, std::uint8_t maximum_code)
    : lower_(lower), upper_(upper), maximum_code_(maximum_code) {
    if (maximum_code == 0 || lower >= upper || !std::isfinite(upper - lower)) {
        throw std::invalid_argument("Expected a finite nonempty range and at least two codes");
    }
}

EncodedVector ScalarQuantizer::encode(Coordinates values) const {
    EncodedVector codes{};
    for (std::size_t axis = 0; axis < values.size(); ++axis) {
        if (!std::isfinite(values[axis])) {
            throw std::invalid_argument("Expected finite vector coordinates");
        }
        const auto normalized = (std::clamp(values[axis], lower_, upper_) - lower_) / (upper_ - lower_);
        const auto scaled = normalized * static_cast<double>(maximum_code_);
        codes[axis] = static_cast<std::uint8_t>(std::lround(scaled));
    }
    return codes;
}

ScalarIndex::ScalarIndex(std::span<const Point> points, ScalarQuantizer quantizer)
    : quantizer_(quantizer), originals_(points.begin(), points.end()) {
    encoded_.reserve(originals_.size());
    for (const auto& point : originals_) {
        encoded_.push_back(quantizer_.encode(point.position));
    }
}

Ranking ScalarIndex::search(Coordinates query, std::size_t top, std::size_t shortlist_size, bool rescore) const {
    Ranking ranking;
    if (top == 0 || encoded_.empty()) {
        return ranking;
    }

    const auto encoded_query = quantizer_.encode(query);
    std::vector<ScoredIndex> scored;
    scored.reserve(encoded_.size());
    for (std::size_t offset = 0; offset < encoded_.size(); ++offset) {
        scored.push_back({offset, code_distance(encoded_query, encoded_[offset])});
    }
    ranking.quantized_scores = scored.size();
    std::ranges::sort(scored, {}, [&](const ScoredIndex& item) {
        return std::tie(item.distance, originals_[item.offset].id);
    });
    scored.resize(std::min(std::max(top, shortlist_size), scored.size()));

    ranking.candidates.reserve(scored.size());
    for (const auto& item : scored) {
        ranking.candidates.push_back({originals_[item.offset].id, static_cast<double>(item.distance)});
    }
    if (rescore) {
        std::vector<Point> candidates;
        candidates.reserve(scored.size());
        for (const auto& item : scored) {
            candidates.push_back(originals_[item.offset]);
        }
        auto reranked = top_k_heap(candidates, query, top);
        ranking.original_scores = reranked.distance_evaluations;
        ranking.hits = std::move(reranked.hits);
    } else {
        ranking.hits = ranking.candidates;
        ranking.hits.resize(std::min(top, ranking.hits.size()));
    }
    return ranking;
}
