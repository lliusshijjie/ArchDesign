// transfer.hpp
//
// 零拷贝的“计数模型”，不真的开 socket：
//
//   传统 read + write:
//     disk --DMA--> page cache --CPU--> user buffer --CPU--> socket --DMA--> NIC
//     = 2 次 CPU 数据拷贝 + 2 次系统调用
//
//   sendfile:
//     disk --DMA--> page cache --(scatter/gather)--> socket --DMA--> NIC
//     = 0 次 CPU 数据拷贝 + 1 次系统调用
//
// 注意：sendfile 不省磁盘 I/O，也不省 page cache；它省的是用户态拷贝。

#pragma once

#include "common.hpp"

namespace archdesign {

struct TransferStats {
    u64 bytes = 0;
    u64 cpu_data_copies = 0;
    u64 dma_copies = 0;
    u64 syscalls = 0;
};

TransferStats buffered_send(u64 bytes);
TransferStats zero_copy_send(u64 bytes);

}  // namespace archdesign
