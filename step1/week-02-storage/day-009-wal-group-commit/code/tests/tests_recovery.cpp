#include "test_support.hpp"
#include "wal_record.hpp"

#include <array>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace mini_wal::test {

using detail::Frame;

void short_tail() {
    const TempWal log;
    {
        GroupCommit wal(log.path());
        wal.submit({1, 10}).get();
        wal.submit({1, 20}).get();
        wal.submit({1, 30}).get();
    }

    fs::resize_file(log.path(), fs::file_size(log.path()) - 3);
    const auto state = recover(log.path());
    require(state.short_tail && state.last_lsn == 2 && state.valid_bytes == 2 * Frame{}.size() &&
                state.values.at(1) == 20,
            "recovery must stop at the last full frame");
    require_error<std::runtime_error>([&] { GroupCommit wal(log.path()); }, "truncate short");

    fs::resize_file(log.path(), state.valid_bytes);
    {
        GroupCommit wal(log.path());
        require(wal.submit({1, 31}).get() == 3, "reopen must resume at LSN 3");
    }
    const auto repaired = recover(log.path());
    require(!repaired.short_tail && repaired.last_lsn == 3 && repaired.values.at(1) == 31,
            "replay after repair must include the new record");
    std::cout << "[  OK  ] short-tail (kept LSN 1-2, resumed at 3)\n";
}

void corrupt_record() {
    const TempWal log;
    {
        GroupCommit wal(log.path());
        wal.submit({1, 10}).get();
        wal.submit({1, 20}).get();
        wal.submit({1, 30}).get();
    }
    {
        std::fstream file(log.path(), std::ios::binary | std::ios::in | std::ios::out);
        const auto offset = static_cast<std::streamoff>(Frame{}.size() + 12);
        file.seekg(offset);
        const int byte = file.get();
        require(byte != std::char_traits<char>::eof(), "could not read the frame to corrupt");
        file.seekp(offset);
        file.put(static_cast<char>(byte ^ 1));
        file.close();
        require(static_cast<bool>(file), "could not inject a bit flip");
    }
    require_error<std::runtime_error>([&] { recover(log.path()); }, "checksum mismatch at byte 20");
    require_error<std::runtime_error>([&] { GroupCommit wal(log.path()); }, "checksum mismatch");
    std::cout << "[  OK  ] corrupt-record (CRC rejected the second frame)\n";
}

}  // namespace mini_wal::test
