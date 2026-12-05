#pragma once

#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <memory>
#include <string>

using Microsoft::WRL::ComPtr;

// Parameters of the downscale shader; layout matches the HLSL cbuffer.
struct alignas(16) DownscaleParams {
    float origin[2];   // source uv of the output's top-left corner
    float axis_x[2];   // source uv delta across the full output width (encodes rotation)
    float axis_y[2];   // source uv delta across the full output height
    float out_size[2]; // output size in pixels
    int32_t taps_x;    // bilinear taps per output pixel, horizontally
    int32_t taps_y;
    float hdr_scale;   // scRGB -> SDR scale (80 nits / SDR white level)
    int32_t hdr;       // source is FP16 scRGB
};
static_assert(sizeof(DownscaleParams) == 48);

// A D3D11 device on one adapter plus the pipeline objects shared by every display on that adapter.
// Desktop duplication requires the device to be created on the adapter that owns the output.
struct GpuDevice {
    LUID luid{};
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11VertexShader> vertex_shader;
    ComPtr<ID3D11PixelShader> pixel_shader;
    ComPtr<ID3D11SamplerState> sampler;

    static std::shared_ptr<GpuDevice> create(IDXGIAdapter1* adapter, std::string& error);
    bool lost() const;
};
