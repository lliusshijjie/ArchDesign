#include "lifecycle_lab.hpp"

#include "segment_store.hpp"

#include <iostream>
#include <memory>
#include <vector>

namespace {

constexpr Coordinates query{0.0, 0.0};

SegmentStore seeded_store() {
    SegmentRows first{
        {1, {7, Coordinates{1.0, 0.0}}},
        {2, {8, Coordinates{2.0, 0.0}}},
    };
    SegmentRows second{{3, {9, Coordinates{4.0, 0.0}}}};
    return SegmentStore({first, second});
}

std::vector<int> trace(std::string_view stage, const SegmentView& view, std::size_t top = 3) {
    const auto ranked = search_visible(view, query, top);
    std::vector<int> ids;
    std::cout << stage << " sealed=" << view.sealed.size() << " writable=" << view.writable.size()
              << " scores=" << ranked.distance_evaluations << " ids=[";
    for (const auto& hit : ranked.hits) {
        if (!ids.empty()) {
            std::cout << ' ';
        }
        std::cout << hit.id;
        ids.push_back(hit.id);
    }
    std::cout << "]\n";
    return ids;
}

bool publish() {
    auto store = seeded_store();
    std::weak_ptr<const SegmentRows> retired;
    {
        const auto pinned = store.read_view();
        retired = pinned.sealed.front();
        const auto initial = trace("before copy", pinned);
        store.begin_rebuild();

        store.upsert(1, {8.0, 0.0});
        store.erase(2);
        store.upsert(4, {0.5, 0.0});

        const auto during = trace("after late writes", store.read_view());
        store.publish_rebuild();
        const auto after = store.read_view();
        const auto published = trace("after swap", after);
        const auto old_reader = trace("pinned reader", pinned);

        const auto& target = *after.sealed.front();
        if (initial != std::vector{1, 2, 3} || during != std::vector{4, 3, 1} || published != during ||
            old_reader != initial || after.sealed.size() != 1 || target.size() != 1 || !target.contains(3) ||
            after.writable.at(2).vector.has_value() || retired.expired()) {
            return false;
        }
    }
    std::cout << "retired segment released=" << retired.expired() << '\n';
    return retired.expired();
}

bool versions() {
    SegmentStore store({
        {{1, {1, Coordinates{0.0, 0.0}}}, {2, {2, Coordinates{2.0, 0.0}}}},
        {{1, {4, Coordinates{8.0, 0.0}}}},
    });
    const auto before = trace("version before score, top1", store.read_view(), 1);
    store.begin_rebuild();
    store.publish_rebuild();
    const auto after = store.read_view();
    const auto merged = trace("merged unique IDs", after, 2);
    return before == std::vector{2} && merged == std::vector{2, 1} &&
           after.sealed.front()->at(1).sequence == 4;
}

bool cancel() {
    auto store = seeded_store();
    store.begin_rebuild();
    store.erase(2);
    store.upsert(4, {0.5, 0.0});

    const auto expected = trace("before cancellation", store.read_view());
    store.cancel_rebuild();
    const auto after_cancel = store.read_view();
    const auto cancelled = trace("after cancellation", after_cancel);

    store.begin_rebuild();
    store.publish_rebuild();
    const auto after_retry = store.read_view();
    const auto retried = trace("after retry", after_retry);
    return expected == std::vector{4, 1, 3} && cancelled == expected && retried == expected &&
           after_cancel.sealed.size() == 2 && after_cancel.writable.size() == 2 && after_retry.sealed.size() == 1;
}

} // namespace

bool run_lifecycle_scenario(std::string_view name) {
    if (name == "publish") {
        return publish();
    }
    if (name == "versions") {
        return versions();
    }
    if (name == "cancel") {
        return cancel();
    }
    std::cerr << "Unknown scenario: " << name << '\n';
    return false;
}
