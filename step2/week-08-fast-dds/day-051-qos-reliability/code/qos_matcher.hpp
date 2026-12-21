#pragma once

#include "qos_types.hpp"

class QosMatcher {
public:
    static CompatibilityResult checkRxo(const EndpointQos& offered, const EndpointQos& requested);
};
