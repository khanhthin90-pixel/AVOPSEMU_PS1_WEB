// The same shader core, compiled in "string" mode exactly as d3d11_gpu_backend.cpp sees it.
#include "gpu_backend.hpp"
#include <cstddef>
namespace ps1 {
#include "gpu_raster_core.hpp"
}
const char* shader_core_text(){return ps1::gpu_raster_core_hlsl;}
std::size_t shader_core_size(){return sizeof(ps1::gpu_raster_core_hlsl)-1;}
