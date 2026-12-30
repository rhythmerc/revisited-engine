#include "render/gpu_timer.h"

#include <algorithm>

namespace gt3r::render {

bool GpuTimer::time(SDL_GPUCommandBuffer* cmd, Uint64 tag) {
#ifdef SDL_GPU_TIMING
    return cmd && SDL_TimeGPUCommandBuffer(cmd, tag);
#else
    (void)cmd, (void)tag;
    return false;
#endif
}

std::vector<GpuTimer::Time> GpuTimer::take(SDL_GPUDevice* device) {
    std::vector<Time> out;
#ifdef SDL_GPU_TIMING
    struct Span { Uint64 tag, begin, end; };
    std::vector<Span> all;
    for (Span t{}; SDL_GetGPUCommandBufferTime(device, &t.tag, &t.begin, &t.end);) all.push_back(t);
    std::sort(all.begin(), all.end(), [](const Span& a, const Span& b) { return a.end < b.end; });
    for (const Span& t : all) {
        const Uint64 from = std::max(t.begin, last_end_ < t.end ? last_end_ : 0);
        if (t.end > from) out.push_back({t.tag, double(t.end - from) / 1e6});
        last_end_ = t.end;
    }
#else
    (void)device;
#endif
    return out;
}

} // namespace gt3r::render
