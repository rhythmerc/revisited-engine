#pragma once

// Command buffers' own times on the GPU (SDL_TimeGPUCommandBuffer, the timing patch of the VR builds' SDL; none without it).
// They come a frame or two after they were submitted, and nothing waits for them. From open-ac (MIT).

#include <SDL3/SDL_gpu.h>

#include <vector>

namespace gt3r::render {

class GpuTimer {
public:
    struct Time {
        Uint64 tag = 0; // as given to time()
        double ms = 0;  // from its start (or the last one's end, if later) to its end, other programs' work included
    };
    // A command buffer, right after it is acquired. False: it cannot be timed.
    bool time(SDL_GPUCommandBuffer* cmd, Uint64 tag);
    // Those the GPU is done with since the last call, in the order they ended.
    std::vector<Time> take(SDL_GPUDevice* device);

private:
    Uint64 last_end_ = 0;
};

} // namespace gt3r::render
