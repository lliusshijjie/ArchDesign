#pragma once

#include "loan_payload_pool.hpp"

#include <cstddef>
#include <deque>
#include <optional>
#include <vector>

struct ReaderLoanHandle {
    std::size_t slot_index = 0;
    const SampleData* ptr = nullptr;
};

struct WriterLoanHandle {
    std::size_t slot_index = 0;
    SampleData* ptr = nullptr;
};

class LoanedReader {
public:
    explicit LoanedReader(LoanPayloadPool& pool);

    void deliverSlot(std::size_t slot_index);
    std::optional<ReaderLoanHandle> takeLoan();
    void returnLoan(const ReaderLoanHandle& handle);
    std::size_t pendingCount() const;

private:
    LoanPayloadPool& pool_;
    std::deque<std::size_t> queue_;
};

class LoanedWriter {
public:
    explicit LoanedWriter(LoanPayloadPool& pool);

    void attachReader(LoanedReader* reader);
    std::optional<WriterLoanHandle> loanSample();
    void discardLoan(const WriterLoanHandle& handle);
    void publish(const WriterLoanHandle& handle);

private:
    LoanPayloadPool& pool_;
    std::vector<LoanedReader*> readers_;
};
