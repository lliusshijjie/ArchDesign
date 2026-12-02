#include "aries.hpp"

#include <sstream>
#include <stdexcept>
#include <utility>

namespace archdesign {

const char* to_string(LogType type) {
    switch (type) {
    case LogType::Begin:
        return "BEGIN";
    case LogType::Update:
        return "UPDATE";
    case LogType::Commit:
        return "COMMIT";
    case LogType::Abort:
        return "ABORT";
    case LogType::Clr:
        return "CLR";
    case LogType::Checkpoint:
        return "CHECKPOINT";
    }
    return "?";
}

// ---- 日志 ----

Lsn AriesEngine::append(LogRecord record) {
    record.lsn = next_lsn_++;
    const Lsn lsn = record.lsn;
    log_.emplace(lsn, std::move(record));
    return lsn;
}

void AriesEngine::flush_log(Lsn upto) {
    if (upto == kNoLsn) {
        return;
    }
    if (upto > last_lsn()) {
        throw std::logic_error("flush_log: LSN " + std::to_string(upto) + " does not exist");
    }
    if (upto > durable_hw_) {
        durable_hw_ = upto;
    }
}

void AriesEngine::flush_log_tail() {
    flush_log(last_lsn());
}

const LogRecord& AriesEngine::log_at(Lsn lsn) const {
    const auto it = log_.find(lsn);
    if (it == log_.end()) {
        throw std::logic_error("log_at: missing LSN " + std::to_string(lsn));
    }
    return it->second;
}

// ---- 调试输出 ----

std::string AriesEngine::dump_log() const {
    std::ostringstream out;
    for (const auto& entry : log_) {
        const LogRecord& record = entry.second;
        out << "LSN " << record.lsn << "  tx" << record.txid << "  " << to_string(record.type);
        if (record.type == LogType::Update || record.type == LogType::Clr) {
            out << "  page=" << record.page << " slot=" << record.slot << "  " << record.before
                << " -> " << record.after;
        }
        if (record.type == LogType::Clr) {
            out << "  undoNext=" << record.undo_next_lsn;
        }
        out << "  (prev=" << record.prev_lsn << ")";
        if (record.type == LogType::Checkpoint) {
            out << "  DPT={";
            bool first = true;
            for (const auto& page : record.dirty_page_table) {
                out << (first ? "" : ",") << page.first << "@" << page.second;
                first = false;
            }
            out << "}";
        }
        out << '\n';
    }
    return out.str();
}

}  // namespace archdesign
