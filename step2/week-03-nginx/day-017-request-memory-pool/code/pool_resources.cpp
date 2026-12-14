#include "pool_resources.hpp"

#include <cstring>
#include <fcntl.h>
#include <unistd.h>

void cleanupTempFile(void* data)
{
    auto* res = static_cast<TempFileResource*>(data);
    if (res->fd >= 0) {
        ::close(res->fd);
        res->fd = -1;
    }
    if (res->path[0] != '\0') {
        ::unlink(res->path);
    }
    if (res->log != nullptr) {
        res->log->events.push_back(std::string(res->label ? res->label : "temp_file") + ":" + res->path);
    }
}

void cleanupPipeFd(void* data)
{
    auto* res = static_cast<PipeFdResource*>(data);
    if (res->fd >= 0) {
        ::close(res->fd);
        res->fd = -1;
    }
    if (res->log != nullptr) {
        res->log->events.push_back(res->label ? res->label : "pipe_fd");
    }
}

void cleanupPoolContext(void* data)
{
    auto* res = static_cast<PoolContextResource*>(data);
    if (res->log != nullptr) {
        res->log->events.push_back(
            std::string(res->label ? res->label : "pool_ctx") + ":" + res->request_uri);
    }
}

bool isFdOpen(int fd)
{
    return fd >= 0 && ::fcntl(fd, F_GETFD) != -1;
}
