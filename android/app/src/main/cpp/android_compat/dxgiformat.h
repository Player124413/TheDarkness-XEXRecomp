#pragma once
// Android compatibility additions on top of sdk/harness/compat/dxgiformat.h
#include_next <dxgiformat.h>

static constexpr DXGI_FORMAT DXGI_FORMAT_R8G8B8A8_TYPELESS = static_cast<DXGI_FORMAT>(27);
static constexpr DXGI_FORMAT DXGI_FORMAT_R8G8B8A8_UNORM_SRGB = static_cast<DXGI_FORMAT>(29);
static constexpr DXGI_FORMAT DXGI_FORMAT_B8G8R8A8_UNORM_SRGB = static_cast<DXGI_FORMAT>(91);
static constexpr DXGI_FORMAT DXGI_FORMAT_BC1_UNORM_SRGB = static_cast<DXGI_FORMAT>(72);
static constexpr DXGI_FORMAT DXGI_FORMAT_BC2_UNORM_SRGB = static_cast<DXGI_FORMAT>(75);
static constexpr DXGI_FORMAT DXGI_FORMAT_BC3_UNORM_SRGB = static_cast<DXGI_FORMAT>(78);
static constexpr DXGI_FORMAT DXGI_FORMAT_BC7_UNORM = static_cast<DXGI_FORMAT>(98);
