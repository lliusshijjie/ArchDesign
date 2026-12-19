#include "overload_guard.hpp"

void OverloadGuard::setPressure(double pressure)
{
    if (!disable_keepalive_ && pressure >= 0.75) {
        disable_keepalive_ = true;
    } else if (disable_keepalive_ && pressure <= 0.65) {
        disable_keepalive_ = false;
    }

    if (!stop_accepting_ && pressure >= 0.90) {
        stop_accepting_ = true;
    } else if (stop_accepting_ && pressure <= 0.80) {
        stop_accepting_ = false;
    }
}
