#include "event_pipe.hpp"
#include "pipe_runner.hpp"

PipeStats EventPipe::run(int upstream_fd, int downstream_fd, const PipeConfig& config)
{
    PipeRunner runner(upstream_fd, downstream_fd, config);
    return runner.execute();
}
