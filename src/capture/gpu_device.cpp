#include "capture/gpu_device.h"

#include "log.h"
#include "util.h"

#include <d3dcompiler.h>

#include <format>
#include <mutex>

namespace {

// A full-screen triangle samples the desktop texture with a box of bilinear taps per output pixel.
// Every tap already averages 2x2 texels, so N taps cover a 2N x 2N footprint: a proper area filter in
// a single pass, without copying the desktop or generating mipmaps. It also applies the display
// rotation and maps HDR (scRGB) desktops to SDR, so Hyperion always gets what the user sees.
constexpr char kShaderSource[] = R"(
cbuffer Params : register(b0)
{
    float2 origin;
    float2 axis_x;
    float2 axis_y;
    float2 out_size;
    int taps_x;
    int taps_y;
    float hdr_scale;
    int hdr;
};

Texture2D desktop : register(t0);
SamplerState bilinear : register(s0);

struct VsOut
{
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

VsOut vs_main(uint id : SV_VertexID)
{
    VsOut o;
    float2 t = float2((id << 1) & 2, id & 2);
    o.uv = t;
    o.pos = float4(t * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

float3 linear_to_srgb(float3 c)
{
    float3 lo = c * 12.92;
    float3 hi = 1.055 * pow(max(c, 1e-6), 1.0 / 2.4) - 0.055;
    return lerp(lo, hi, step(0.0031308, c));
}

float4 ps_main(VsOut i) : SV_Target
{
    float2 pixel = 1.0 / out_size;
    float2 corner = i.uv - 0.5 * pixel;
    float3 sum = 0;
    [loop] for (int y = 0; y < taps_y; ++y)
    {
        [loop] for (int x = 0; x < taps_x; ++x)
        {
            float2 o = corner + float2((x + 0.5) / taps_x, (y + 0.5) / taps_y) * pixel;
            sum += desktop.SampleLevel(bilinear, origin + o.x * axis_x + o.y * axis_y, 0).rgb;
        }
    }
    float3 c = sum / (taps_x * taps_y);
    if (hdr != 0)
    {
        // scRGB is linear with 1.0 = 80 nits. Normalise to the SDR white level, keep the hue of
        // highlights brighter than SDR white instead of clipping each channel, then encode as sRGB.
        c = max(c * hdr_scale, 0.0);
        c /= max(1.0, max(c.r, max(c.g, c.b)));
        c = linear_to_srgb(c);
    }
    return float4(c, 1.0);
}
)";

struct ShaderBlobs {
    ComPtr<ID3DBlob> vs;
    ComPtr<ID3DBlob> ps;
    std::string error;
};

ComPtr<ID3DBlob> compile(const char* entry, const char* target, std::string& error)
{
    ComPtr<ID3DBlob> code, messages;
    const HRESULT hr = D3DCompile(kShaderSource, sizeof(kShaderSource) - 1, "downscale.hlsl", nullptr, nullptr,
                                  entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &messages);
    if (FAILED(hr)) {
        error = std::format("Shader compilation failed ({}): {}", entry,
                            messages ? static_cast<const char*>(messages->GetBufferPointer()) : hresult_text(hr));
        return nullptr;
    }
    return code;
}

// Compiled once per process; shader model 4.0 keeps feature level 10 GPUs working.
const ShaderBlobs& shader_blobs()
{
    static ShaderBlobs blobs;
    static std::once_flag once;
    std::call_once(once, [] {
        blobs.vs = compile("vs_main", "vs_4_0", blobs.error);
        if (blobs.vs)
            blobs.ps = compile("ps_main", "ps_4_0", blobs.error);
    });
    return blobs;
}

} // namespace

std::shared_ptr<GpuDevice> GpuDevice::create(IDXGIAdapter1* adapter, std::string& error)
{
    auto gpu = std::make_shared<GpuDevice>();
    DXGI_ADAPTER_DESC1 desc{};
    adapter->GetDesc1(&desc);
    gpu->luid = desc.AdapterLuid;

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                        D3D_FEATURE_LEVEL_10_0};
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, levels,
                                   static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &gpu->device, nullptr,
                                   &gpu->context);
    if (hr == E_INVALIDARG) // pre-11.1 runtimes reject D3D_FEATURE_LEVEL_11_1
        hr = D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, levels + 1,
                               static_cast<UINT>(std::size(levels) - 1), D3D11_SDK_VERSION, &gpu->device, nullptr,
                               &gpu->context);
    if (FAILED(hr)) {
        error = std::format("Could not create a Direct3D 11 device on {}: {}", to_utf8(desc.Description),
                            hresult_text(hr));
        return nullptr;
    }

    // Our GPU work is tiny but latency sensitive; ask for priority so a busy game does not delay it.
    // Fails without the required privilege, which is fine.
    ComPtr<IDXGIDevice> dxgi_device;
    if (SUCCEEDED(gpu->device.As(&dxgi_device)))
        dxgi_device->SetGPUThreadPriority(7);

    const ShaderBlobs& blobs = shader_blobs();
    if (!blobs.vs || !blobs.ps) {
        error = blobs.error;
        return nullptr;
    }
    hr = gpu->device->CreateVertexShader(blobs.vs->GetBufferPointer(), blobs.vs->GetBufferSize(), nullptr,
                                         &gpu->vertex_shader);
    if (SUCCEEDED(hr))
        hr = gpu->device->CreatePixelShader(blobs.ps->GetBufferPointer(), blobs.ps->GetBufferSize(), nullptr,
                                            &gpu->pixel_shader);
    if (SUCCEEDED(hr)) {
        D3D11_SAMPLER_DESC sampler{};
        sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler.MaxLOD = D3D11_FLOAT32_MAX;
        sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
        hr = gpu->device->CreateSamplerState(&sampler, &gpu->sampler);
    }
    if (FAILED(hr)) {
        error = std::format("Could not create the downscale pipeline: {}", hresult_text(hr));
        return nullptr;
    }
    hlog::info("Created D3D11 device on {} (feature level {:x})", to_utf8(desc.Description),
               static_cast<unsigned>(gpu->device->GetFeatureLevel()));
    return gpu;
}

bool GpuDevice::lost() const
{
    return device && device->GetDeviceRemovedReason() != S_OK;
}
