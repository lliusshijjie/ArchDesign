#include "segment_store.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace {

void merge_latest(SegmentRows& target, const SegmentRows& source) {
    for (const auto& [id, version] : source) {
        const auto [row, inserted] = target.try_emplace(id, version);
        if (!inserted && version.sequence > row->second.sequence) {
            row->second = version;
        }
    }
}

} // namespace

SegmentStore::SegmentStore(std::vector<SegmentRows> sealed) {
    sealed_.reserve(sealed.size());
    for (auto& segment : sealed) {
        for (const auto& [id, version] : segment) {
            sequence_ = std::max(sequence_, version.sequence);
        }
        sealed_.push_back(std::make_shared<const SegmentRows>(std::move(segment)));
    }
}

void SegmentStore::upsert(int id, Coordinates vector) {
    writable_.insert_or_assign(id, PointVersion{++sequence_, vector});
}

void SegmentStore::erase(int id) {
    writable_.insert_or_assign(id, PointVersion{++sequence_, std::nullopt});
}

SegmentView SegmentStore::read_view() const {
    return {sealed_, writable_};
}

void SegmentStore::begin_rebuild() {
    if (pending_) {
        throw std::logic_error("A rebuild is already in progress");
    }

    SegmentRows copied;
    for (const auto& segment : sealed_) {
        merge_latest(copied, *segment);
    }
    pending_.emplace(std::move(copied));
}

void SegmentStore::publish_rebuild() {
    if (!pending_) {
        throw std::logic_error("No pending rebuild");
    }

    // A newer writable row or tombstone supersedes a copy taken earlier.
    for (const auto& [id, version] : writable_) {
        const auto stale = pending_->find(id);
        if (stale != pending_->end() && stale->second.sequence <= version.sequence) {
            pending_->erase(stale);
        }
    }

    std::vector<std::shared_ptr<const SegmentRows>> replacement;
    replacement.reserve(1);
    replacement.push_back(std::make_shared<const SegmentRows>(std::move(*pending_)));
    sealed_.swap(replacement);
    pending_.reset();
}

void SegmentStore::cancel_rebuild() {
    pending_.reset();
}

SearchResult search_visible(const SegmentView& view, Coordinates query, std::size_t top) {
    SegmentRows latest;
    for (const auto& segment : view.sealed) {
        merge_latest(latest, *segment);
    }
    merge_latest(latest, view.writable);

    std::vector<Point> visible;
    visible.reserve(latest.size());
    for (const auto& [id, version] : latest) {
        if (version.vector) {
            visible.push_back({id, *version.vector});
        }
    }
    return top_k_heap(visible, query, top);
}
