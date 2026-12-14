#pragma once

#include <string>
#include <vector>

struct CleanupLog {
    std::vector<std::string> events;
};

struct TempFileResource {
    int fd = -1;
    char path[64] = {};
    CleanupLog* log = nullptr;
    const char* label = nullptr;
};

struct PipeFdResource {
    int fd = -1;
    CleanupLog* log = nullptr;
    const char* label = nullptr;
};

struct PoolContextResource {
    char request_uri[64] = {};
    CleanupLog* log = nullptr;
    const char* label = nullptr;
};

void cleanupTempFile(void* data);
void cleanupPipeFd(void* data);
void cleanupPoolContext(void* data);
bool isFdOpen(int fd);
