// Host CI tool (Linux x86_64): precompiles ALL The Darkness Xenos shaders from
// share/microcode_all.bin + share/recipes_all.bin + kPassHlsl (from vulkan.cpp)
// into share/shaders_spirv.bin ('SPRV' v2) using Linux DXC.
// Hash and binary format match android/app/src/main/cpp/android_shader_compiler.cpp byte-for-byte.
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "app/app.h"
#include "core/log.h"
#include "gpu/compiler.h"
#include "gpu/recipes.h"
#include "gpu/shaders.h"

namespace fs = std::filesystem;

static fs::path g_share_dir;
static std::string g_dxc_bin = "dxc";

// Minimal logx/app stubs for linking sdk/runtime/gpu/{shaders,recipes,xenos_format}.cpp on Linux
namespace logx {
void Init(const std::string&, const std::string&, bool) {}
void Write(Level, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
}
void Flush() { fflush(stderr); }
const std::string& Path() {
    static std::string p;
    return p;
}
}  // namespace logx

namespace app {
std::filesystem::path ExeDir() { return g_share_dir.parent_path(); }
}  // namespace app

namespace gpu {

constexpr uint64_t kCacheVersion = 2;
constexpr uint64_t kCheckSeed = 0x5EC0D0C4EC4ull;
constexpr uint32_t kSpirvMagic = 0x56525053u;  // 'SPRV'

struct FileHeader {
    uint32_t magic;
    uint32_t version;
};
struct Record {
    uint64_t key;
    uint64_t check;
    uint32_t size;
    uint32_t sum;
};

uint64_t Hash64(const void* data, size_t n, uint64_t seed) {
    constexpr uint64_t kMul = 0x9E3779B97F4A7C15ull;
    auto* p = static_cast<const uint8_t*>(data);
    uint64_t h = seed ^ (n * kMul);
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t v;
        std::memcpy(&v, p + i, 8);
        h = (h ^ v) * kMul;
        h ^= h >> 29;
    }
    uint64_t tail = 0;
    if (n > i) std::memcpy(&tail, p + i, n - i);
    h = (h ^ tail) * kMul;
    return h ^ (h >> 32);
}

static uint64_t KeyOf(const std::string& hlsl, const wchar_t* profile) {
    uint64_t key = Hash64(hlsl.data(), hlsl.size(), kCacheVersion);
    std::vector<uint16_t> utf16;
    if (profile) {
        size_t n = std::wcslen(profile);
        utf16.reserve(n);
        for (size_t i = 0; i < n; i++) utf16.push_back(uint16_t(profile[i]));
    }
    return Hash64(utf16.data(), utf16.size() * sizeof(uint16_t), key);
}

static uint64_t CheckOf(const std::string& hlsl) { return Hash64(hlsl.data(), hlsl.size(), kCheckSeed); }

std::filesystem::path ShareDir() { return g_share_dir; }
HlslKey KeyHlsl(const std::string& hlsl, const wchar_t* profile) { return {KeyOf(hlsl, profile), CheckOf(hlsl)}; }
bool FindHlsl(const std::string&, const wchar_t*, std::vector<uint8_t>&, ShaderTarget) { return false; }
bool FindDxil(const HlslKey&, std::vector<uint8_t>&, ShaderTarget) { return false; }
uint64_t ShaderCacheBytes(ShaderTarget) { return 0; }
void Post(std::function<void()> j, bool) { if (j) j(); }
void PostIdle(std::function<void()> j) { if (j) j(); }
void Want(Wanted&) {}
void PostShader(std::function<void()> j, const Wanted&, bool) { if (j) j(); }
void BoostBuilds(uint32_t) {}

static std::mutex g_out_lock;
static std::ofstream g_out;
static std::unordered_set<uint64_t> g_seen;
static std::atomic<size_t> g_ok{0}, g_fail{0}, g_idx{0};

static bool CompileWithDxc(const std::string& hlsl, const wchar_t* profile, std::vector<uint8_t>& spirv, int id) {
    char pbuf[16] = {};
    for (size_t i = 0; i < 15 && profile[i]; i++) pbuf[i] = char(profile[i]);

    fs::path tmp_in = fs::temp_directory_path() / ("td_sh_" + std::to_string(id) + ".hlsl");
    fs::path tmp_out = fs::temp_directory_path() / ("td_sh_" + std::to_string(id) + ".spv");
    {
        std::ofstream f(tmp_in, std::ios::binary | std::ios::trunc);
        f.write(hlsl.data(), std::streamsize(hlsl.size()));
    }

    // Exact same DXC flags as sdk/runtime/gpu/compiler.cpp CompileSpirv()
    std::string cmd = g_dxc_bin + " -spirv -E main -T " + pbuf +
                      " -HV 2021 -O3 -fspv-target-env=vulkan1.3 -fvk-use-dx-layout -fvk-use-dx-position-w"
                      " -fvk-t-shift " + std::to_string(kSpirvPassTexture) + " 0"
                      " -fvk-s-shift " + std::to_string(kSpirvPassSampler) + " 0"
                      " -fvk-u-shift " + std::to_string(kSpirvPassStorage) + " 0"
                      " -fvk-s-shift " + std::to_string(kSpirvSamplerBinding) + " 1"
                      " -fvk-s-shift " + std::to_string(kSpirvSamplerBinding) + " 2"
                      " -fvk-s-shift " + std::to_string(kSpirvSamplerBinding) + " 3"
                      " -Fo " + tmp_out.string() + " " + tmp_in.string() + " >/dev/null 2>&1";
    int rc = std::system(cmd.c_str());
    bool ok = false;
    if (rc == 0 && fs::exists(tmp_out)) {
        std::ifstream f(tmp_out, std::ios::binary | std::ios::ate);
        auto sz = f.tellg();
        if (sz > 0) {
            spirv.resize(size_t(sz));
            f.seekg(0);
            f.read(reinterpret_cast<char*>(spirv.data()), sz);
            ok = true;
        }
    }
    std::error_code ec;
    fs::remove(tmp_in, ec);
    fs::remove(tmp_out, ec);
    return ok;
}

bool CompileHlsl(const std::string& hlsl, const wchar_t* profile, std::vector<uint8_t>& code, ShaderTarget) {
    uint64_t key = KeyOf(hlsl, profile);
    uint64_t check = CheckOf(hlsl);
    {
        std::lock_guard<std::mutex> lock(g_out_lock);
        if (!g_seen.insert(key).second) return true;
    }
    int id = int(g_idx.fetch_add(1));
    if (!CompileWithDxc(hlsl, profile, code, id)) {
        g_fail.fetch_add(1);
        return false;
    }
    Record r{key, check, uint32_t(code.size()), uint32_t(Hash64(code.data(), code.size()))};
    {
        std::lock_guard<std::mutex> lock(g_out_lock);
        g_out.write(reinterpret_cast<const char*>(&r), sizeof(r));
        g_out.write(reinterpret_cast<const char*>(code.data()), std::streamsize(code.size()));
    }
    g_ok.fetch_add(1);
    return true;
}

// Extracts kPassHlsl literal directly from sdk/runtime/gpu/vulkan.cpp so pass shaders never drift
static std::string ExtractPassHlsl(const fs::path& vulkan_cpp) {
    std::ifstream f(vulkan_cpp);
    if (!f) return {};
    std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    const std::string marker = "const char* kPassHlsl = R\"(";
    size_t a = content.find(marker);
    if (a == std::string::npos) return {};
    a += marker.size();
    size_t b = content.find(")\";", a);
    if (b == std::string::npos) return {};
    return content.substr(a, b - a);
}

}  // namespace gpu

int main(int argc, char** argv) {
    if (argc < 4) {
        std::cerr << "Usage: precompile_spirv <share_dir> <vulkan.cpp> <dxc_bin> [out_file]\n";
        return 1;
    }
    g_share_dir = fs::absolute(argv[1]);
    fs::path vulkan_cpp = argv[2];
    g_dxc_bin = argv[3];
    fs::path out_file = argc >= 5 ? fs::path(argv[4]) : (g_share_dir / "shaders_spirv.bin");

    // Preserve original microcode_all.bin and recipes_all.bin! (Recipes::Load rewrites them, so work on temp copy)
    fs::path tmp_share = fs::temp_directory_path() / "td_precomp_share";
    std::error_code ec;
    fs::remove_all(tmp_share, ec);
    fs::create_directories(tmp_share, ec);
    if (fs::exists(g_share_dir / "microcode_all.bin")) {
        fs::copy_file(g_share_dir / "microcode_all.bin", tmp_share / "microcode_all.bin", fs::copy_options::overwrite_existing);
    }
    if (fs::exists(g_share_dir / "recipes_all.bin")) {
        fs::copy_file(g_share_dir / "recipes_all.bin", tmp_share / "recipes_all.bin", fs::copy_options::overwrite_existing);
    }
    g_share_dir = tmp_share;

    gpu::g_out.open(out_file, std::ios::binary | std::ios::trunc);
    if (!gpu::g_out) {
        std::cerr << "Failed to open output: " << out_file << "\n";
        return 1;
    }
    gpu::FileHeader fh{gpu::kSpirvMagic, uint32_t(gpu::kCacheVersion)};
    gpu::g_out.write(reinterpret_cast<const char*>(&fh), sizeof(fh));

    // 1. Precompile built-in kPassHlsl variants (Resolve, ResolveMs, ResolveFilter, Blit)
    std::string pass_hlsl = gpu::ExtractPassHlsl(vulkan_cpp);
    if (pass_hlsl.empty()) {
        std::cerr << "Failed to extract kPassHlsl from " << vulkan_cpp << "\n";
        return 1;
    }
    struct PassDef { const char* entry; int ms; int filter; };
    const PassDef passes[] = {
        {"resolve", 0, 0}, {"resolve", 1, 0}, {"resolve", 0, 1}, {"blit", 0, 0}
    };
    for (const auto& p : passes) {
        std::string defs = std::string("#define MS ") + (p.ms ? "1" : "0") +
                           "\n#define FILTER " + (p.filter ? "1" : "0") + "\n";
        std::vector<uint8_t> spv;
        gpu::CompileHlsl(defs + "#define vs main\n" + pass_hlsl, L"vs_6_0", spv, gpu::ShaderTarget::Spirv);
        spv.clear();
        gpu::CompileHlsl(defs + "#define " + p.entry + " main\n" + pass_hlsl, L"ps_6_0", spv, gpu::ShaderTarget::Spirv);
    }

    // 2. Precompile ALL Darkness shaders from recipes_all.bin + microcode_all.bin in parallel!
    auto& recipes = gpu::Recipes::Shared();
    auto list = recipes.Load(gpu::ShaderTarget::Spirv);
    size_t jobs_n = std::max<size_t>(1, std::thread::hardware_concurrency());
    std::cout << "Loaded " << list.size() << " recipes, compiling with " << jobs_n << " threads...\n";

    std::vector<std::pair<size_t, size_t>> uses;
    size_t compiled = 0;
    recipes.Build(
        list, gpu::ShaderTarget::Spirv,
        [&](size_t count, const std::function<void(size_t)>& fn) {
            std::atomic<size_t> next{0};
            std::vector<std::thread> pool;
            for (size_t t = 0; t < jobs_n; t++) {
                pool.emplace_back([&] {
                    for (;;) {
                        size_t i = next.fetch_add(1);
                        if (i >= count) break;
                        fn(i);
                    }
                });
            }
            for (auto& th : pool) th.join();
        },
        uses, compiled);

    gpu::g_out.close();
    fs::remove_all(tmp_share, ec);

    std::cout << "Done! ok=" << gpu::g_ok.load() << " fail=" << gpu::g_fail.load()
              << " size=" << (fs::file_size(out_file) / 1024) << " KB -> " << out_file << "\n";
    return gpu::g_ok.load() > 0 ? 0 : 1;
}
