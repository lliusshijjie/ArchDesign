#include "bidi_scenarios.hpp"
#include "test_reactors.hpp"

#include <atomic>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error("Assertion failed: " + msg);
    }
}

void waitServerDestroyed(const std::atomic<bool>& destroyed)
{
    for (int i = 0; i < 100 && !destroyed.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

}  // namespace

int runBidiOwnershipTraceScenario()
{
    std::cout << "=== Scenario 1: bidi_ownership_trace ===\n";

    CallbackExecutor exec(2);
    OwnershipTracker tracker;
    auto bridge = BidiStreamBridge::create(exec, tracker, std::chrono::milliseconds{4});

    std::atomic<bool> server_destroyed{false};
    new FanoutEchoServerReactor(bridge, tracker, server_destroyed);
    QueuedBidiClientReactor client(bridge, {"req-1", "req-2", "req-3"});
    client.begin();

    require(client.waitForDone(std::chrono::seconds(3)), "client OnDone must fire");
    waitServerDestroyed(server_destroyed);
    exec.shutdown();

    const auto replies = client.replies();
    const std::vector<std::string> expected{
        "req-1#1", "req-1#2", "req-2#1", "req-2#2", "req-3#1", "req-3#2"
    };
    require(replies == expected, "all 6 fanout replies received in order");
    require(client.finalStatus().code == StatusCode::kOk, "final status must be OK");
    require(server_destroyed.load(), "server reactor self-deleted in OnDone");
    require(tracker.maxConcurrentReadsPerSide() == 1, "at most 1 concurrent read per side");
    require(tracker.maxConcurrentWritesPerSide() == 1, "at most 1 concurrent write per side");
    require(tracker.violationCount() == 0, "zero ownership violations");
    require(tracker.eventsAfterOnDone() == 0, "no callbacks after OnDone");

    const auto events = tracker.events();
    std::cout << "[trace] total_events=" << events.size()
              << " max_concurrent_reads=" << tracker.maxConcurrentReadsPerSide()
              << " max_concurrent_writes=" << tracker.maxConcurrentWritesPerSide()
              << " violations=" << tracker.violationCount()
              << " post_done_events=" << tracker.eventsAfterOnDone() << "\n";
    for (const auto& ev : events) {
        if (ev.action == "StartRead" || ev.action == "OnReadDone" ||
            ev.action == "StartWrite" || ev.action == "OnWriteDone" ||
            ev.action == "StartWritesDone" || ev.action == "Finish" ||
            ev.action == "OnDone" || ev.action == "ReactorDestroyed") {
            std::cout << "  #" << ev.seq << " [" << ev.side << "] " << ev.action
                      << " msg=" << ev.msg_id << " own=" << ev.transition
                      << " ops=" << ev.active_ops
                      << (ev.detail.empty() ? "" : (" (" + ev.detail + ")")) << "\n";
        }
    }

    std::cout << "PASS: Scenario 1 verified full-duplex ownership handoffs and OnDone barrier.\n";
    return 0;
}

int runClientHoldAndAsyncProducerScenario()
{
    std::cout << "=== Scenario 2: client_hold_and_async_producer ===\n";

    // Part A: 服务端在 ~5ms 就 Finish(PERMISSION_DENIED)，但客户端 AddHold 保护了外部异步线程直到 ~60ms 才 RemoveHold。
    {
        CallbackExecutor exec(2);
        OwnershipTracker tracker;
        auto bridge = BidiStreamBridge::create(exec, tracker, std::chrono::milliseconds{2});

        new ImmediateDenyServerReactor(bridge);
        HoldClientReactor client(bridge);
        client.AddHold();
        client.StartCall();
        OwnedMessage req{1, "probe"};
        client.StartWrite(&req);

        std::thread producer([&]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
            client.RemoveHold();
        });

        std::this_thread::sleep_for(std::chrono::milliseconds(35));
        require(bridge->isServerFinished(), "server wire RPC has already finished at 35ms");
        require(!client.isDone(), "AddHold prevents OnDone while external producer is still running");
        std::cout << "[at 35ms] server_finished=1 holds=" << bridge->currentClientHolds()
                  << " client_on_done=" << (client.isDone() ? 1 : 0) << "\n";

        producer.join();
        require(client.waitForDone(std::chrono::seconds(2)), "OnDone fires immediately after RemoveHold");
        exec.shutdown();

        require(client.finalStatus().code == StatusCode::kPermissionDenied, "status preserved");
        require(tracker.violationCount() == 0, "no violations in valid AddHold flow");
        std::cout << "[after RemoveHold] client_on_done=1 status="
                  << statusCodeName(client.finalStatus().code) << "\n";
    }

    // Part B: 遗漏 RemoveHold 诊断：服务端早已结束，但客户端因 holds==1 永远等不到 OnDone，必须释放 hold 才能回收。
    {
        CallbackExecutor exec(2);
        OwnershipTracker tracker;
        auto bridge = BidiStreamBridge::create(exec, tracker, std::chrono::milliseconds{2});

        new ImmediateDenyServerReactor(bridge);
        HoldClientReactor client(bridge);
        client.AddHold();
        client.StartCall();
        OwnedMessage req{2, "leak-probe"};
        client.StartWrite(&req);

        require(!client.waitForDone(std::chrono::milliseconds(40)),
                "missing RemoveHold blocks OnDone past server completion");
        require(bridge->isServerFinished() && bridge->currentClientHolds() == 1,
                "leak diagnosis: server_finished=1 and holds=1");
        std::cout << "[hold leak probe] waitForDone(40ms)=timeout server_finished=1 holds="
                  << bridge->currentClientHolds() << "\n";

        client.RemoveHold();
        require(client.waitForDone(std::chrono::seconds(2)), "drains cleanly once hold is released");
        exec.shutdown();
    }

    std::cout << "PASS: Scenario 2 verified AddHold protection and missing-RemoveHold diagnosis.\n";
    return 0;
}

int runViolationGuardAndSafeTeardownScenario()
{
    std::cout << "=== Scenario 3: violation_guard_and_safe_teardown ===\n";

    // A: 拦截双写和半关闭后再写。
    {
        CallbackExecutor exec(2);
        OwnershipTracker tracker;
        auto bridge = BidiStreamBridge::create(exec, tracker, std::chrono::milliseconds{5});
        std::atomic<bool> server_destroyed{false};
        new FanoutEchoServerReactor(bridge, tracker, server_destroyed);
        FaultyWriteClientReactor client(bridge);
        client.triggerViolations();

        require(client.waitForDone(std::chrono::seconds(2)), "faulty client reaches OnDone");
        waitServerDestroyed(server_destroyed);
        exec.shutdown();

        require(tracker.countViolation(ViolationKind::kDoubleStartWrite) == 1,
                "double StartWrite caught");
        require(tracker.countViolation(ViolationKind::kWriteAfterHalfCloseOrFinish) == 1,
                "write after StartWritesDone caught");
        require(server_destroyed.load() && tracker.eventsAfterOnDone() == 0,
                "safe teardown despite caller bugs");
        std::cout << "[faulty client] double_write="
                  << tracker.countViolation(ViolationKind::kDoubleStartWrite)
                  << " write_after_half_close="
                  << tracker.countViolation(ViolationKind::kWriteAfterHalfCloseOrFinish)
                  << " server_destroyed=1\n";
    }

    // B: 写借用期间改写缓冲 + 流进行中途 TryCancel，确认 OnCancel、OnReadDone(false)、OnDone 收口与自毁顺序。
    {
        CallbackExecutor exec(2);
        OwnershipTracker tracker;
        auto bridge = BidiStreamBridge::create(exec, tracker, std::chrono::milliseconds{20});
        std::atomic<bool> server_destroyed{false};
        new FanoutEchoServerReactor(bridge, tracker, server_destroyed);
        CancelAndMutateClientReactor client(bridge);
        client.runAndCancel();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        client.TryCancel();

        require(client.waitForDone(std::chrono::seconds(2)), "cancelled client reaches OnDone");
        waitServerDestroyed(server_destroyed);
        exec.shutdown();

        require(client.finalStatus().code == StatusCode::kCancelled, "status is CANCELLED");
        require(tracker.countViolation(ViolationKind::kBufferMutatedWhileLent) == 1,
                "buffer mutation during RUNTIME_WRITE caught");
        require(server_destroyed.load() && tracker.eventsAfterOnDone() == 0,
                "cancel drain completes before OnDone and delete this");

        bool saw_on_cancel = false;
        for (const auto& ev : tracker.events()) {
            if (ev.side == "server" && ev.action == "OnCancel") {
                saw_on_cancel = true;
            }
        }
        require(saw_on_cancel, "server received OnCancel");
        std::cout << "[mid-stream TryCancel] mutated_while_lent="
                  << tracker.countViolation(ViolationKind::kBufferMutatedWhileLent)
                  << " status=" << statusCodeName(client.finalStatus().code)
                  << " post_done_events=" << tracker.eventsAfterOnDone()
                  << " server_destroyed=1\n";
    }

    // C: 在首条回复写入途中取消，第二条回复仍在队列中。
    {
        class CancelDuringReply final : public FanoutEchoServerReactor {
        public:
            CancelDuringReply(std::shared_ptr<BidiStreamBridge> bridge, OwnershipTracker& tracker,
                              std::atomic<bool>& destroyed, ClientBidiReactor& client)
                : FanoutEchoServerReactor(bridge, tracker, destroyed), client_(client) {}

            void OnReadDone(bool ok) override
            {
                FanoutEchoServerReactor::OnReadDone(ok);
                if (ok) {
                    client_.TryCancel();
                }
            }

        private:
            ClientBidiReactor& client_;
        };

        // 单线程执行器先处理已入队的 OnCancel，再取延迟写完成任务。
        CallbackExecutor exec(1);
        OwnershipTracker tracker;
        auto bridge = BidiStreamBridge::create(exec, tracker, std::chrono::milliseconds{1});
        std::atomic<bool> server_destroyed{false};
        QueuedBidiClientReactor client(bridge, {"cancel-during-reply"});
        new CancelDuringReply(bridge, tracker, server_destroyed, client);
        client.begin();

        require(client.waitForDone(std::chrono::seconds(2)), "cancelled reply reaches client OnDone");
        waitServerDestroyed(server_destroyed);
        exec.shutdown();

        std::vector<std::string> server_events;
        for (const auto& ev : tracker.events()) {
            if (ev.side == "server" && ev.action != "StartRead" && ev.action != "OnReadDone") {
                server_events.push_back(ev.action);
                if (ev.action == "OnWriteDone") {
                    require(ev.detail == "ok=0", "cancelled write must return its buffer with ok=false");
                }
            }
        }
        const std::vector<std::string> expected{
            "StartWrite", "OnCancel", "OnWriteDone", "Finish", "OnDone", "ReactorDestroyed"
        };
        require(server_events == expected, "server must wait for OnWriteDone before Finish and destroy once");
        require(client.finalStatus().code == StatusCode::kCancelled && client.replies().empty(),
                "cancelled stream must not send queued replies");
        require(tracker.violationCount() == 0 && tracker.eventsAfterOnDone() == 0,
                "no violations or late callbacks during server write cancellation");
        std::cout << "[cancel during server write] OnCancel -> OnWriteDone(false) -> Finish -> OnDone -> destroyed\n";
    }

    std::cout << "PASS: Scenario 3 verified violation guards, TryCancel propagation, and safe teardown.\n";
    return 0;
}

int runAllScenarios()
{
    if (runBidiOwnershipTraceScenario() != 0) {
        return 1;
    }
    if (runClientHoldAndAsyncProducerScenario() != 0) {
        return 1;
    }
    if (runViolationGuardAndSafeTeardownScenario() != 0) {
        return 1;
    }
    std::cout << "ALL DAY 023 SCENARIOS PASSED\n";
    return 0;
}
