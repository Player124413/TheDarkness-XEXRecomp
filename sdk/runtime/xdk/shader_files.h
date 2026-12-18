#pragma once
// The shader containers a title keeps in its own files, read with the XDK's container layout
#include <cstdint>
#include <functional>
#include <vector>

#include "gpu/shaders.h"

namespace d3d {

// every shader container in a game file (an archive the title loads its shaders from, containers at any byte), its
// microcode in host order and a pixel shader's VPOS register (-1 none)
void ForEachShaderContainer(const std::vector<uint8_t>& file,
                            const std::function<void(gpu::ShaderStage, const std::vector<uint32_t>&, int8_t)>& f);
// every container in the files GameInfo::shader_files names, handed to the renderers with gpu::AddShaderSource;
// read is how a file is read, false when it is missing
void AddShaderFiles(const std::function<bool(const char* path, std::vector<uint8_t>& out)>& read);

}  // namespace d3d
