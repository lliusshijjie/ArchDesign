// demo.cpp
//
// 演示 coop budget 让出、BlockingPool 隔离、select! 取消与取消安全帧读取。

#include <deque>
#include <iostream>
#include <string>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    std::cout << "== 1. 取消安全性对照（Unsafe vs CancelSafe FrameReader） ==\n";
    {
        std::deque<char> s1 = {'H', 'E', 'L'};
        std::string out;
        UnsafeFrameReader bad;
        (void)bad.poll_frame(s1, 5, out);
        bad.drop_on_cancel();
        s1.push_back('L');
        s1.push_back('O');
        const PollStatus st = bad.poll_frame(s1, 5, out);
        std::cout << "  UnsafeFrameReader after cancel+resume: "
                  << (st == PollStatus::Ready ? out : "<LOST BYTES / PENDING>") << "\n";
    }
    {
        std::deque<char> s2 = {'H', 'E', 'L'};
        std::string ext_buf;
        std::string out;
        CancelSafeFrameReader good;
        (void)good.poll_frame(s2, 5, ext_buf, out);
        s2.push_back('L');
        s2.push_back('O');
        CancelSafeFrameReader good2;
        const PollStatus st = good2.poll_frame(s2, 5, ext_buf, out);
        std::cout << "  CancelSafeFrameReader after cancel+resume: "
                  << (st == PollStatus::Ready ? out : "<PENDING>") << "\n\n";
    }

    std::cout << "== 2. TaskSet 结构化并发取消 ==\n";
    AsyncRuntime rt(2, 2);
    int drops = 0;
    {
        TaskSet set(rt);
        (void)set.spawn("done", [](PollContext&) { return PollStatus::Ready; });
        (void)set.spawn("slow", [](PollContext&) { return PollStatus::Pending; },
                        [&]() { ++drops; });
        (void)rt.run_until_idle();
    }
    std::cout << "  unfinished tasks cancelled on scope exit: " << drops << "\n";
}

}  // namespace archdesign::test
