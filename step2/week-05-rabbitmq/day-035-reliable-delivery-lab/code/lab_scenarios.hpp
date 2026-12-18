#pragma once

int runHealthyE2ePipelineScenario();
int runPublisherDisconnectIndoubtIdempotentScenario();
int runConsumerCrashAndLeaderFailoverScenario();
int runPoisonDlqAndSlowConsumerIsolationScenario();
int runAllScenarios();
