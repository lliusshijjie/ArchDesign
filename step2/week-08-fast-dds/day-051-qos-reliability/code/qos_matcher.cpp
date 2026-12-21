#include "qos_matcher.hpp"

CompatibilityResult QosMatcher::checkRxo(const EndpointQos& offered, const EndpointQos& requested)
{
    CompatibilityResult res;
    if (static_cast<int>(offered.reliability) < static_cast<int>(requested.reliability)) {
        res.compatible = false;
        res.incompatible_policies.push_back(QosPolicyId::Reliability);
    }
    if (static_cast<int>(offered.durability) < static_cast<int>(requested.durability)) {
        res.compatible = false;
        res.incompatible_policies.push_back(QosPolicyId::Durability);
    }
    // Offered deadline period must be <= requested period.
    if (offered.deadline_ms > requested.deadline_ms) {
        res.compatible = false;
        res.incompatible_policies.push_back(QosPolicyId::Deadline);
    }
    return res;
}
