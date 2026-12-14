#include "pool_scenarios.hpp"
#include "pool_resources.hpp"
#include "request_pool.hpp"

#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <unistd.h>
#include <vector>

int runSmallLargeAndAdvanceScenario()
{
    std::cout << "=== Scenario 1: small_large_and_current_advance ===\n";
    RequestPool pool(256);

    void* u1 = pool.pnalloc(3);
    void* u2 = pool.pnalloc(5);
    void* a1 = pool.palloc(17);
    const std::uintptr_t diff_unaligned =
        reinterpret_cast<std::uintptr_t>(u2) - reinterpret_cast<std::uintptr_t>(u1);
    const std::uintptr_t a1_addr = reinterpret_cast<std::uintptr_t>(a1);

    std::cout << "[align check] pnalloc delta=" << diff_unaligned
              << " palloc mod16=" << (a1_addr % RequestPool::kAlignment)
              << " max_small=" << pool.maxSmallSize() << "\n";
    if (diff_unaligned != 3 || (a1_addr % RequestPool::kAlignment) != 0) {
        std::cerr << "FAIL: palloc/pnalloc alignment contract violated\n";
        return 1;
    }

    const void* initial_current = pool.currentBlockPtr();
    // Repeatedly request nearly max_small_size_ to trigger block chain expansion and failed > 4.
    for (int i = 0; i < 8; ++i) {
        void* chunk = pool.palloc(pool.maxSmallSize() - 16);
        if (chunk == nullptr) {
            std::cerr << "FAIL: pallocBlock returned nullptr\n";
            return 1;
        }
    }

    const void* advanced_current = pool.currentBlockPtr();
    std::cout << "[current advance] blocks=" << pool.stats().block_count
              << " current_advances=" << pool.stats().current_advances
              << " current_moved=" << (advanced_current != initial_current) << "\n";
    if (pool.stats().block_count < 6 || pool.stats().current_advances == 0 ||
        advanced_current == initial_current) {
        std::cerr << "FAIL: current_ did not advance past exhausted early blocks\n";
        return 1;
    }

    void* big1 = pool.palloc(4096);
    void* big2 = pool.palloc(8192);
    const bool freed = pool.pfree(big1);
    void* big3 = pool.palloc(2048);

    std::cout << "[large pool] large_allocs=" << pool.stats().large_allocs
              << " freed_early=" << pool.stats().large_freed_early
              << " slot_reuses=" << pool.stats().large_slot_reuses
              << " active=" << pool.stats().large_active << "\n";

    if (!freed || big2 == nullptr || big3 == nullptr ||
        pool.stats().large_freed_early != 1 || pool.stats().large_slot_reuses != 1 ||
        pool.stats().large_active != 2) {
        std::cerr << "FAIL: large block allocation or pfree slot reuse failed\n";
        return 1;
    }

    pool.destroy();
    std::cout << "[destroy] isAlive=" << pool.isAlive()
              << " large_active=" << pool.stats().large_active << "\n";
    if (pool.isAlive() || pool.stats().large_active != 0) {
        std::cerr << "FAIL: pool destroy did not release all blocks\n";
        return 1;
    }

    std::cout << "PASS: Scenario 1 verified alignment, block chain current advance, and large slot reuse.\n";
    return 0;
}

int runCleanupLifoAndFdScenario()
{
    std::cout << "=== Scenario 2: cleanup_lifo_and_fd_release ===\n";
    RequestPool pool(512);
    CleanupLog log;

    // 1. Register temp file FD + path cleanup.
    char tmpl[] = "/tmp/day017-pool-XXXXXX";
    const int tmp_fd = ::mkstemp(tmpl);
    if (tmp_fd < 0) {
        std::cerr << "FAIL: mkstemp failed\n";
        return 1;
    }
    auto* tmp_res = static_cast<TempFileResource*>(
        pool.addCleanupWithData(cleanupTempFile, sizeof(TempFileResource)));
    tmp_res->fd = tmp_fd;
    std::snprintf(tmp_res->path, sizeof(tmp_res->path), "%s", tmpl);
    tmp_res->log = &log;
    tmp_res->label = "cleanup_1_tempfile";

    // 2. Register pipe FD cleanup.
    int pipes[2] = {-1, -1};
    if (::pipe(pipes) != 0) {
        ::close(tmp_fd);
        ::unlink(tmpl);
        std::cerr << "FAIL: pipe failed\n";
        return 1;
    }
    ::close(pipes[1]);
    auto* pipe_res = static_cast<PipeFdResource*>(
        pool.addCleanupWithData(cleanupPipeFd, sizeof(PipeFdResource)));
    pipe_res->fd = pipes[0];
    pipe_res->log = &log;
    pipe_res->label = "cleanup_2_pipefd";

    // 3. Register pool-allocated request context cleanup (verifies pool bytes are valid during cleanup).
    auto* ctx_res = static_cast<PoolContextResource*>(
        pool.addCleanupWithData(cleanupPoolContext, sizeof(PoolContextResource)));
    std::snprintf(ctx_res->request_uri, sizeof(ctx_res->request_uri), "%s", "/api/v1/upload");
    ctx_res->log = &log;
    ctx_res->label = "cleanup_3_poolctx";

    std::cout << "[before destroy] tmp_fd_open=" << isFdOpen(tmp_fd)
              << " pipe_fd_open=" << isFdOpen(pipes[0])
              << " registered=" << pool.stats().cleanup_registered << "\n";

    pool.destroy();

    std::cout << "[after destroy] tmp_fd_open=" << isFdOpen(tmp_fd)
              << " pipe_fd_open=" << isFdOpen(pipes[0])
              << " temp_exists=" << (::access(tmpl, F_OK) == 0)
              << " executed=" << pool.stats().cleanup_executed << "\n";
    for (std::size_t i = 0; i < log.events.size(); ++i) {
        std::cout << "  order[" << i << "] = " << log.events[i] << "\n";
    }

    if (isFdOpen(tmp_fd) || isFdOpen(pipes[0]) || ::access(tmpl, F_OK) == 0) {
        std::cerr << "FAIL: OS FD or temp file leaked after pool.destroy()\n";
        return 1;
    }
    if (log.events.size() != 3 ||
        log.events[0] != "cleanup_3_poolctx:/api/v1/upload" ||
        log.events[1] != "cleanup_2_pipefd" ||
        log.events[2].rfind("cleanup_1_tempfile:", 0) != 0) {
        std::cerr << "FAIL: cleanup execution order was not strict LIFO\n";
        return 1;
    }

    std::cout << "PASS: Scenario 2 verified LIFO cleanup order, live pool context read, and FD/file release.\n";
    return 0;
}

int runAbortAndResetScenario()
{
    std::cout << "=== Scenario 3: early_abort_and_reset_pitfall ===\n";

    // Part A: early mid-request 502 abort -> destroy cleans up partial large allocs and temp FD.
    {
        RequestPool req_pool(256);
        CleanupLog abort_log;

        void* req_headers = req_pool.palloc(128);
        void* large_body_buf = req_pool.palloc(4096);
        (void)req_headers;
        (void)large_body_buf;

        char tmpl[] = "/tmp/day017-abort-XXXXXX";
        const int fd = ::mkstemp(tmpl);
        if (fd < 0) {
            std::cerr << "FAIL: mkstemp in Part A failed\n";
            return 1;
        }
        auto* tmp_res = static_cast<TempFileResource*>(
            req_pool.addCleanupWithData(cleanupTempFile, sizeof(TempFileResource)));
        tmp_res->fd = fd;
        std::snprintf(tmp_res->path, sizeof(tmp_res->path), "%s", tmpl);
        tmp_res->log = &abort_log;
        tmp_res->label = "abort_tempfile";

        // Simulated upstream 502 error aborts request early.
        req_pool.destroy();
        std::cout << "[early abort 502] fd_open=" << isFdOpen(fd)
                  << " temp_exists=" << (::access(tmpl, F_OK) == 0)
                  << " large_active=" << req_pool.stats().large_active
                  << " cleanups_ran=" << req_pool.stats().cleanup_executed << "\n";
        if (isFdOpen(fd) || ::access(tmpl, F_OK) == 0 ||
            req_pool.stats().large_active != 0 || abort_log.events.size() != 1) {
            std::cerr << "FAIL: early abort left leaked resources\n";
            return 1;
        }
    }

    // Part B: reset() frees large blocks & rewinds small blocks WITHOUT invoking cleanup handlers.
    {
        RequestPool reusable_pool(256);
        CleanupLog reset_log;

        auto* ctx = static_cast<PoolContextResource*>(
            reusable_pool.addCleanupWithData(cleanupPoolContext, sizeof(PoolContextResource)));
        std::snprintf(ctx->request_uri, sizeof(ctx->request_uri), "%s", "/keep-before-reset");
        ctx->log = &reset_log;
        ctx->label = "deferred_ctx";

        void* big = reusable_pool.palloc(2048);
        (void)big;

        reusable_pool.reset();
        std::cout << "[after reset()] large_active=" << reusable_pool.stats().large_active
                  << " cleanups_ran=" << reusable_pool.stats().cleanup_executed
                  << " head_equals_current=" << (reusable_pool.headBlockPtr() == reusable_pool.currentBlockPtr())
                  << "\n";

        if (reusable_pool.stats().large_active != 0 ||
            reusable_pool.stats().cleanup_executed != 0 ||
            !reset_log.events.empty() ||
            reusable_pool.headBlockPtr() != reusable_pool.currentBlockPtr()) {
            std::cerr << "FAIL: reset() semantics violated\n";
            return 1;
        }

        // Pitfall demonstration: rewound small chunk memory is reused by fresh pallocs,
        // so callers must NEVER keep cleanup nodes pointing into reset pool memory in real code,
        // or must trigger/re-register cleanups before reset(). Verify destroy() invokes 1 cleanup total.
        reusable_pool.destroy();
        std::cout << "[after final destroy()] cleanups_ran=" << reusable_pool.stats().cleanup_executed << "\n";
        if (reusable_pool.stats().cleanup_executed != 1) {
            std::cerr << "FAIL: cleanup count after final destroy() mismatch\n";
            return 1;
        }
    }

    std::cout << "PASS: Scenario 3 verified early abort cleanup and reset() vs destroy() semantics.\n";
    return 0;
}

int runAllScenarios()
{
    if (runSmallLargeAndAdvanceScenario() != 0) {
        return 1;
    }
    if (runCleanupLifoAndFdScenario() != 0) {
        return 1;
    }
    if (runAbortAndResetScenario() != 0) {
        return 1;
    }
    return 0;
}
