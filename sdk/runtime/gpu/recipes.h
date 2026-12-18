#pragma once
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "gpu/shader_object.h"
#include "gpu/shaders.h"

namespace gpu {

struct RecipeState {
    uint32_t blend[4] = {};      // RB_BLENDCONTROL0 to 3
    uint32_t color_mask = 0;     // RB_COLOR_MASK
    uint32_t color_control = 0;  // RB_COLORCONTROL's alpha to coverage, bit 4
    uint32_t depth_control = 0;  // PipelineDepthControl's, 0 without a depth target
    uint32_t stencil = 0;        // read and write masks, with stencil on
    uint32_t su_mode = 0;        // PA_SU_SC_MODE_CNTL & 0x9FFF
    float poly_offset[2] = {};   // slope (per host pixel) and constant, with polygon offset on
    uint32_t colors[4] = {};     // each colour target drawn to, its ColorFormat (a DXGI_FORMAT); 0 none
    uint32_t depth = 0;          // 1 with a depth target
    uint32_t samples = 1;
    uint32_t topology = 0;       // the class: 1 points, 2 lines, 3 triangles (D3D12_PRIMITIVE_TOPOLOGY_TYPE)
    uint32_t strip_cut = 0;      // 1: strips restart at an all ones index
    uint32_t flags = 0;          // kRecipe*: what a renderer may make from it, variants alone without any
};
static_assert(sizeof(RecipeState) == 80, "hashed and written as bytes: no padding");
enum : uint32_t {
    kRecipePipeline = 1,    // the whole state: every renderer makes the pipeline
    kRecipeVulkanOnly = 2,  // converted from Vulkan's own file, which kept no depth, stencil or raster state
};

class Recipes {
public:
    struct Recipe {
        uint64_t vs = 0;  // a vertex shader, or the one shader of a recipe of variants alone
        uint64_t ps = 0;  // 0: none
        ShaderOptions vs_opt;
        ShaderOptions ps_opt;
        RecipeState state;
    };
    // a variant translated and compiled for the renderer's target
    struct Built {
        uint64_t hash = 0;
        ShaderStage stage = ShaderStage::Vertex;
        const ShaderOptions* opt = nullptr;
        std::vector<uint8_t> code;  // empty when it failed
    };
    using Runner = std::function<void(size_t count, const std::function<void(size_t)>& job)>;

    // the one store every renderer shares
    static Recipes& Shared();
    // every recipe so far, the files read the first time; the options as target's draws give them
    std::vector<Recipe> Load(ShaderTarget target);
    // each recipe's variants built once on run's threads, as the renderer's FindVariant translates them: from the
    // shader cache when it holds the code, else compiled into it. uses gets each recipe's two indexes into the result,
    // SIZE_MAX for no pixel shader
    std::vector<Built> Build(const std::vector<Recipe>& recipes, ShaderTarget target, const Runner& run,
                             std::vector<std::pair<size_t, size_t>>& uses, size_t& compiled);
    // a recipe the first time it is seen, and the microcode it names; any thread
    void Record(const Shader* vs, const ShaderOptions& vs_opt, const Shader* ps, const ShaderOptions* ps_opt,
                const RecipeState& state);

private:
    struct Microcode {
        ShaderStage stage;
        std::vector<uint32_t> code;
    };
    void ReadFiles();
    void ReadOld(const wchar_t* suffix, uint32_t state_bytes,
                 const std::function<bool(const char* old, RecipeState& state)>& convert);
    void Add(Recipe r);  // under lock_, once each, written when the files are open
    void WriteMicrocode(uint64_t hash);

    bool read_ = false;
    std::vector<Recipe> recipes_;
    std::unordered_map<uint64_t, Microcode> microcode_;
    std::mutex lock_;
    std::ofstream recipes_file_;
    std::ofstream microcode_file_;
    std::unordered_set<uint64_t> recorded_;  // each recipe's hash
    std::unordered_set<uint64_t> written_;   // Shader::hash of each microcode written
};

void AddShaderSource(ShaderStage stage, const uint32_t* code, size_t dwords, int8_t vpos_reg);
void PrecompileSources(ShaderTarget target);

// Before the game starts: every renderer's build of every source its shader cache lacks, so none is built in game
struct SourceBuild {
    const char* renderer;
    ShaderTarget target;
    const wchar_t* profile;
    std::string hlsl;
};
// the sources translated for each renderer on threads threads, the ones the caches lack
std::vector<SourceBuild> MissingSourceBuilds(unsigned threads);
bool RunSourceBuild(const SourceBuild& b);  // into the cache; any thread
// the sources were all built by this executable before, and no cache file has shrunk since (deleted or started over)
bool SourcesPrepared();
void MarkSourcesPrepared();

}  // namespace gpu
