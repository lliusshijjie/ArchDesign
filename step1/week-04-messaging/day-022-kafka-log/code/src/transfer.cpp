#include "transfer.hpp"

namespace archdesign {

TransferStats buffered_send(u64 bytes) {
    return TransferStats{bytes, 2, 2, 2};
}

TransferStats zero_copy_send(u64 bytes) {
    return TransferStats{bytes, 0, 2, 1};
}

}  // namespace archdesign
