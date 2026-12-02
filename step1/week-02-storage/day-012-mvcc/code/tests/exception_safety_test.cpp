// 只在这个测试程序中替换普通对齐的 new/delete，用真实分配失败检查异常路径。
// mvcc_demo 不链接此文件；故障窗口以外的准备、断言和输出不受影响。
#include "mvcc_store.hpp"

#include <array>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace allocation_fault {

thread_local std::ptrdiff_t remaining = -1;

void* allocate(std::size_t bytes) {
    if (remaining == 0) {
        remaining = -1; // 只失败一次，允许异常传播和清理正常进行。
        throw std::bad_alloc();
    }
    if (remaining > 0) --remaining;
    if (void* memory = std::malloc(bytes == 0 ? 1 : bytes)) return memory;
    throw std::bad_alloc();
}

class Scope {
public:
    explicit Scope(std::ptrdiff_t after) { remaining = after; }
    ~Scope() { remaining = -1; }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};

} // namespace allocation_fault

void* operator new(std::size_t bytes) { return allocation_fault::allocate(bytes); }
void* operator new[](std::size_t bytes) { return allocation_fault::allocate(bytes); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }

namespace {

using archdesign::MVCCStore;
using archdesign::MVCCWriteConflict;
using archdesign::TxId;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

bool same_stats(const MVCCStore::Stats& left, const MVCCStore::Stats& right) {
    return left.keys == right.keys && left.versions == right.versions &&
           left.active_transactions == right.active_transactions;
}

template<class Action>
void expect_logic_error(Action action) {
    bool rejected = false;
    try { action(); }
    catch (const std::logic_error&) { rejected = true; }
    check(rejected, "inactive or unknown transaction was not rejected");
}

void seed(MVCCStore& store, const std::string& key, const std::string& value) {
    const auto tx = store.begin();
    store.put(tx, key, value);
    store.commit(tx);
}

void test_begin_registration_rollback() {
    std::size_t failures = 0;
    bool reached_success = false;
    for (std::ptrdiff_t point = 0; point < 128; ++point) {
        MVCCStore store;
        const auto anchor = store.begin(); // 让快照复制也经过分配路径。
        const auto before = store.stats();
        TxId created = 0;
        bool failed = false;
        try {
            allocation_fault::Scope fault(point);
            created = store.begin();
        } catch (const std::bad_alloc&) { failed = true; }
        if (!failed) {
            store.abort(created);
            store.abort(anchor);
            reached_success = true;
            break;
        }
        ++failures;
        check(same_stats(before, store.stats()), "failed begin changed the active set");
        expect_logic_error([&store, anchor] { (void)store.get(anchor + 1, "probe"); });
        store.abort(anchor);
    }
    check(reached_success && failures > 0, "begin allocation sweep did not complete");
}

void test_failed_begin_preserves_id() {
    MVCCStore store;
    const auto anchor = store.begin();
    bool failed = false;
    try {
        allocation_fault::Scope fault(0);
        (void)store.begin();
    } catch (const std::bad_alloc&) { failed = true; }
    check(failed, "begin snapshot copy did not fail");
    const auto retry = store.begin();
    check(retry == anchor + 1, "failed begin consumed a transaction id");
    store.abort(retry);
    store.abort(anchor);
}

void sweep_write_failure(bool deleting, bool new_key) {
    const std::string key(80, 'k'); // 也覆盖新 key 的字符串复制分配。
    const std::string old_value(128, 'o');
    std::size_t failures = 0;
    bool reached_success = false;
    for (std::ptrdiff_t point = 0; point < 128; ++point) {
        MVCCStore store;
        if (!new_key) seed(store, key, old_value);
        const auto reader = store.begin();
        const auto writer = store.begin();
        const auto before = store.stats();
        std::string next_value(256, 'n');
        bool failed = false;
        try {
            allocation_fault::Scope fault(point);
            if (deleting) store.erase(writer, key);
            else store.put(writer, key, std::move(next_value));
        } catch (const std::bad_alloc&) { failed = true; }
        if (!failed) {
            store.abort(writer);
            store.commit(reader);
            reached_success = true;
            break;
        }
        ++failures;
        check(same_stats(before, store.stats()), "failed write changed keys or versions");
        const auto expected = new_key ? std::optional<std::string>{}
                                      : std::optional<std::string>{old_value};
        check(store.get(writer, key) == expected, "failed write invalidated the old version");
        check(store.get(reader, key) == expected, "failed write damaged the old snapshot");
        // 关键：即使调用者继续提交，此次失败也不能变成一次隐性删除。
        store.commit(writer);
        const auto fresh = store.begin();
        check(store.get(fresh, key) == expected, "committing after failed write lost data");
        store.commit(fresh);
        store.commit(reader);
    }
    check(reached_success && failures > 0, "write allocation sweep did not complete");
}

void test_failed_update_keeps_old_value() { sweep_write_failure(false, false); }
void test_failed_delete_keeps_old_value() { sweep_write_failure(true, false); }
void test_failed_insert_leaves_no_key() { sweep_write_failure(false, true); }
void test_failed_new_delete_leaves_no_key() { sweep_write_failure(true, true); }

void test_failed_get_preserves_transaction() {
    MVCCStore store;
    const std::string key = "read-key";
    const std::string value(256, 'v');
    seed(store, key, value);
    const auto reader = store.begin();
    const auto before = store.stats();
    std::optional<std::string> result;
    bool failed = false;
    try {
        allocation_fault::Scope fault(0);
        result = store.get(reader, key);
    } catch (const std::bad_alloc&) { failed = true; }
    check(failed, "get result copy did not fail");
    check(same_stats(before, store.stats()), "failed get changed store state");
    check(store.get(reader, key) == std::optional<std::string>{value}, "get cannot be retried");
    store.commit(reader);
}

void check_inactive_operations(MVCCStore& store, TxId tx) {
    const auto before = store.stats();
    expect_logic_error([&store, tx] { (void)store.get(tx, "key"); });
    expect_logic_error([&store, tx] { store.put(tx, "key", "value"); });
    expect_logic_error([&store, tx] { store.erase(tx, "key"); });
    expect_logic_error([&store, tx] { store.commit(tx); });
    expect_logic_error([&store, tx] { store.abort(tx); });
    check(same_stats(before, store.stats()), "invalid operation changed store state");
}

void test_inactive_transaction_errors() {
    MVCCStore store;
    check_inactive_operations(store, 0);
    const auto committed = store.begin();
    store.put(committed, "key", "old");
    store.commit(committed);
    check_inactive_operations(store, committed);
    const auto aborted = store.begin();
    store.abort(aborted);
    check_inactive_operations(store, aborted);
}

void test_conflict_preserves_state() {
    MVCCStore store;
    const auto first = store.begin();
    store.put(first, "key", "first");
    const auto second = store.begin();
    const auto before = store.stats();
    std::size_t conflicts = 0;
    try { store.put(second, "key", "second"); }
    catch (const MVCCWriteConflict&) { ++conflicts; }
    try { store.erase(second, "key"); }
    catch (const MVCCWriteConflict&) { ++conflicts; }
    check(conflicts == 2, "put/delete conflicts must reach the caller");
    check(same_stats(before, store.stats()), "conflict changed version history");
    store.commit(first);
    store.put(second, "key", "second");
    check(store.get(second, "key") == std::optional<std::string>{"second"},
          "transaction cannot continue after a rejected write");
    store.abort(second);
}

void test_purge_counts_all_removed_versions() {
    MVCCStore store;
    seed(store, "key", "old");
    const auto writer = store.begin();
    store.put(writer, "key", "aborted");
    store.put(writer, "only-aborted", "aborted");
    store.abort(writer);
    const auto before = store.stats();
    std::size_t removed = 0;
    {
        allocation_fault::Scope fault(0); // purge 不应为了异常安全复制整个存储。
        removed = store.purge();
    }
    check(removed == 2, "purge did not count aborted versions");
    check(before.versions - store.stats().versions == removed, "purge count differs from actual removal");
    const auto reader = store.begin();
    check(store.get(reader, "key") == std::optional<std::string>{"old"}, "purge lost committed value");
    check(store.get(reader, "only-aborted") == std::nullopt, "purge retained aborted insert");
    store.commit(reader);
}

} // namespace

int main() {
    const std::array<std::pair<const char*, void (*)()>, 10> tests = {{
        {"begin_registration_rollback", test_begin_registration_rollback},
        {"failed_begin_preserves_id", test_failed_begin_preserves_id},
        {"failed_update_keeps_old_value", test_failed_update_keeps_old_value},
        {"failed_delete_keeps_old_value", test_failed_delete_keeps_old_value},
        {"failed_insert_leaves_no_key", test_failed_insert_leaves_no_key},
        {"failed_new_delete_leaves_no_key", test_failed_new_delete_leaves_no_key},
        {"failed_get_preserves_transaction", test_failed_get_preserves_transaction},
        {"inactive_transaction_errors", test_inactive_transaction_errors},
        {"conflict_preserves_state", test_conflict_preserves_state},
        {"purge_counts_all_removed_versions", test_purge_counts_all_removed_versions},
    }};
    int failed = 0;
    for (const auto& [name, run] : tests) {
        try {
            run();
            std::cout << "[  OK  ] " << name << '\n';
        } catch (const std::exception& error) {
            ++failed;
            std::cerr << "[FAILED] " << name << ": " << error.what() << '\n';
        } catch (...) {
            ++failed;
            std::cerr << "[FAILED] " << name << ": unknown exception\n";
        }
    }
    if (failed != 0) {
        std::cerr << failed << " test(s) failed\n";
        return 1;
    }
    std::cout << "\nAll " << tests.size() << " exception-safety tests passed.\n";
    return 0;
}
