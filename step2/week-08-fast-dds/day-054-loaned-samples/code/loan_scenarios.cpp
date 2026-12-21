#include "loan_scenarios.hpp"

#include "loaned_channel.hpp"

#include <iostream>
#include <stdexcept>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error(msg);
    }
}

}  // namespace

int runSlotLifecycleAndRefcountScenario()
{
    LoanPayloadPool pool(4);
    LoanedWriter writer(pool);
    LoanedReader r1(pool);
    LoanedReader r2(pool);
    writer.attachReader(&r1);
    writer.attachReader(&r2);

    auto w_loan = writer.loanSample();
    require(w_loan.has_value(), "expected writer loan");
    const std::size_t idx = w_loan->slot_index;
    require(pool.slotSnapshot(idx).state == SlotState::WriterLoaned, "must be WriterLoaned");

    *w_loan->ptr = SampleData{1, 1234};
    writer.publish(*w_loan);
    auto snap = pool.slotSnapshot(idx);
    require(snap.state == SlotState::ReaderLoaned && snap.refcount == 2,
            "published slot must have refcount=2");

    auto h1 = r1.takeLoan();
    auto h2 = r2.takeLoan();
    require(h1.has_value() && h2.has_value(), "both readers must receive loan");
    require(h1->ptr == w_loan->ptr && h2->ptr == w_loan->ptr, "pointers must be zero-copy identical");
    require(h1->ptr->value == 1234, "payload mismatch");

    r1.returnLoan(*h1);
    snap = pool.slotSnapshot(idx);
    require(snap.state == SlotState::ReaderLoaned && snap.refcount == 1,
            "slot must remain pinned while r2 holds it");

    r2.returnLoan(*h2);
    snap = pool.slotSnapshot(idx);
    require(snap.state == SlotState::Free && snap.refcount == 0,
            "slot must return to Free after last reader returns");

    std::cout << "[day054 lifecycle-refcount] transitions=Free->Writer->Reader(2)->Reader(1)->Free\n";
    return 0;
}

int runDelayedReturnPoolExhaustionScenario()
{
    LoanPayloadPool pool(3);
    LoanedWriter writer(pool);
    LoanedReader slow_reader(pool);
    writer.attachReader(&slow_reader);

    std::vector<ReaderLoanHandle> held;
    for (int i = 1; i <= 3; ++i) {
        auto wl = writer.loanSample();
        require(wl.has_value(), "expected slot available");
        *wl->ptr = SampleData{i, i * 10};
        writer.publish(*wl);
        auto rl = slow_reader.takeLoan();
        require(rl.has_value(), "reader loan expected");
        held.push_back(*rl);
    }

    // 4th loan must fail cleanly because all 3 slots are pinned by slow_reader.
    require(!writer.loanSample().has_value(), "4th loan must fail when pool exhausted");
    require(pool.stats().exhaustions == 1, "exhaustion counter must increment");

    // Return 2 loans; writer can immediately publish 2 new samples without clobbering held[2].
    slow_reader.returnLoan(held[0]);
    slow_reader.returnLoan(held[1]);
    for (int i = 4; i <= 5; ++i) {
        auto wl = writer.loanSample();
        require(wl.has_value(), "freed slot must be reusable");
        *wl->ptr = SampleData{i, i * 10};
        writer.publish(*wl);
    }
    require(held[2].ptr->seq == 3 && held[2].ptr->value == 30,
            "still-pinned slot 3 must never be overwritten");

    std::cout << "[day054 delayed-return] exhaustions=" << pool.stats().exhaustions
              << " pinned_intact=1\n";
    return 0;
}

int runDiscardLoanAndReuseScenario()
{
    LoanPayloadPool pool(2);
    LoanedWriter writer(pool);
    LoanedReader reader(pool);
    writer.attachReader(&reader);

    auto wl = writer.loanSample();
    require(wl.has_value(), "loan expected");
    writer.discardLoan(*wl);
    require(pool.stats().discarded == 1 && pool.stats().published == 0,
            "discard must return slot without publishing");
    require(pool.stats().free_slots == 2, "all slots should be free after discard");

    auto wl2 = writer.loanSample();
    require(wl2.has_value(), "discarded slot must be reusable");
    *wl2->ptr = SampleData{9, 99};
    writer.publish(*wl2);

    auto rl = reader.takeLoan();
    require(rl.has_value() && rl->ptr->value == 99, "expected published sample");
    reader.returnLoan(*rl);

    bool threw_double_return = false;
    try {
        reader.returnLoan(*rl);
    } catch (const std::logic_error&) {
        threw_double_return = true;
    }
    require(threw_double_return, "double returnLoan must throw logic_error");

    std::cout << "[day054 discard-and-reuse] discarded=1 double_return_blocked=1\n";
    return 0;
}

int runAllScenarios()
{
    if (runSlotLifecycleAndRefcountScenario() != 0) return 1;
    if (runDelayedReturnPoolExhaustionScenario() != 0) return 1;
    if (runDiscardLoanAndReuseScenario() != 0) return 1;
    return 0;
}
