#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"spi_register_and_instantiate", test_spi_register_and_instantiate},
        {"spi_version_compatibility", test_spi_version_compatibility},
        {"spi_duplicate_name_rejected", test_spi_duplicate_name_rejected},
        {"onion_execution_order", test_onion_execution_order},
        {"short_circuit_skips_downstream_and_backend", test_short_circuit_skips_downstream_and_backend},
        {"cache_filter_hit_and_miss", test_cache_filter_hit_and_miss},
        {"priority_sorting_overrides_registration_order", test_priority_sorting_overrides_registration_order},
        {"capability_sandbox_blocks_unauthorized_mutation", test_capability_sandbox_blocks_unauthorized_mutation},
        {"fuel_budget_traps_runaway_plugin", test_fuel_budget_traps_runaway_plugin},
        {"fault_isolation_fail_open", test_fault_isolation_fail_open},
        {"fault_isolation_fail_closed", test_fault_isolation_fail_closed},
        {"plugin_hot_disable_and_swap", test_plugin_hot_disable_and_swap},
        {"grpc_interceptor_metadata_propagation", test_grpc_interceptor_metadata_propagation},
        {"end_to_end", test_end_to_end},
    };
    return cases;
}

}  // namespace archdesign::test
