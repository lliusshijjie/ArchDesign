#include "loaned_channel.hpp"

LoanedReader::LoanedReader(LoanPayloadPool& pool)
    : pool_(pool)
{
}

void LoanedReader::deliverSlot(std::size_t slot_index)
{
    queue_.push_back(slot_index);
}

std::optional<ReaderLoanHandle> LoanedReader::takeLoan()
{
    if (queue_.empty()) {
        return std::nullopt;
    }
    const std::size_t slot_index = queue_.front();
    queue_.pop_front();
    return ReaderLoanHandle{slot_index, pool_.constSlot(slot_index)};
}

void LoanedReader::returnLoan(const ReaderLoanHandle& handle)
{
    pool_.readerReturnLoan(handle.slot_index);
}

std::size_t LoanedReader::pendingCount() const
{
    return queue_.size();
}

LoanedWriter::LoanedWriter(LoanPayloadPool& pool)
    : pool_(pool)
{
}

void LoanedWriter::attachReader(LoanedReader* reader)
{
    readers_.push_back(reader);
}

std::optional<WriterLoanHandle> LoanedWriter::loanSample()
{
    const auto slot_index = pool_.writerLoan();
    if (!slot_index.has_value()) {
        return std::nullopt;
    }
    return WriterLoanHandle{*slot_index, pool_.mutableSlot(*slot_index)};
}

void LoanedWriter::discardLoan(const WriterLoanHandle& handle)
{
    pool_.writerDiscardLoan(handle.slot_index);
}

void LoanedWriter::publish(const WriterLoanHandle& handle)
{
    pool_.writerPublish(handle.slot_index, readers_.size());
    for (auto* reader : readers_) {
        reader->deliverSlot(handle.slot_index);
    }
}
