#include "capture/duplication.h"

#include "log.h"

#include <algorithm>
#include <cmath>
#include <cstring>

using namespace std::chrono_literals;

namespace {

bool device_lost(HRESULT hr)
{
    return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG ||
           hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR;
}

} // namespace

DuplicationSource::DuplicationSource(std::shared_ptr<GpuDevice> gpu, ComPtr<IDXGIOutput1> output,
                                     MonitorInfo monitor)
    : gpu_(std::move(gpu)), output_(std::move(output)), monitor_(std::move(monitor))
{
    output_.As(&output5_); // DuplicateOutput1 (HDR aware) needs Windows 10 1703+
}

DuplicationSource::~DuplicationSource()
{
    unmap();
    release_frame();
}

bool DuplicationSource::configure(int width, int height, std::string& error)
{
    width_ = width;
    height_ = height;
    auto* device = gpu_->device.Get();

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    HRESULT hr = device->CreateTexture2D(&desc, nullptr, &target_);
    if (SUCCEEDED(hr))
        hr = device->CreateRenderTargetView(target_.Get(), nullptr, &target_view_);
    if (SUCCEEDED(hr)) {
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        hr = device->CreateTexture2D(&desc, nullptr, &staging_);
    }
    if (SUCCEEDED(hr)) {
        D3D11_BUFFER_DESC cb{};
        cb.ByteWidth = sizeof(DownscaleParams);
        cb.Usage = D3D11_USAGE_DEFAULT;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        hr = device->CreateBuffer(&cb, nullptr, &constants_);
    }
    if (FAILED(hr)) {
        error = "Could not allocate GPU resources: " + hresult_text(hr);
        return false;
    }
    params_ = {};
    bars.reset(width, height);
    return true;
}

void DuplicationSource::retry_in(std::chrono::milliseconds delay, std::string problem)
{
    retry_at_ = Clock::now() + delay;
    if (problem != problem_ && !problem.empty())
        hlog::warn("{}: {}", monitor_.name, problem);
    problem_ = std::move(problem);
}

AcquireResult DuplicationSource::open()
{
    if (Clock::now() < retry_at_)
        return AcquireResult::Unavailable;

    ComPtr<IDXGIOutputDuplication> duplication;
    HRESULT hr = E_FAIL;
    if (output5_ && !legacy_duplication_) {
        // Offering FP16 makes Windows hand out the real scRGB desktop on HDR displays (tone mapped in the
        // shader) instead of a washed-out 8-bit conversion.
        const DXGI_FORMAT formats[] = {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_B8G8R8A8_UNORM};
        hr = output5_->DuplicateOutput1(gpu_->device.Get(), 0, static_cast<UINT>(std::size(formats)), formats,
                                        &duplication);
        const bool transient = hr == E_ACCESSDENIED || hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE ||
                               hr == DXGI_ERROR_SESSION_DISCONNECTED || device_lost(hr);
        if (FAILED(hr) && !transient) {
            hlog::warn("{}: DuplicateOutput1 failed ({}), falling back to DuplicateOutput", monitor_.name,
                       hresult_text(hr));
            legacy_duplication_ = true;
        }
    }
    if (legacy_duplication_ || !output5_)
        hr = output_->DuplicateOutput(gpu_->device.Get(), &duplication);

    if (FAILED(hr)) {
        if (device_lost(hr) || gpu_->lost())
            return AcquireResult::Rebuild;
        switch (hr) {
        case E_ACCESSDENIED:
            // The secure desktop (UAC prompt, lock screen, Ctrl+Alt+Del) cannot be duplicated.
            retry_in(250ms, "Protected desktop active (UAC prompt or lock screen)");
            break;
        case DXGI_ERROR_NOT_CURRENTLY_AVAILABLE:
            retry_in(1s, "Too many applications are capturing this display");
            break;
        case DXGI_ERROR_SESSION_DISCONNECTED:
            retry_in(1s, "Remote session is disconnected");
            break;
        case DXGI_ERROR_UNSUPPORTED:
            retry_in(3s, "Desktop duplication is not supported on this display");
            break;
        case E_INVALIDARG:
        case DXGI_ERROR_NOT_FOUND:
            return AcquireResult::Rebuild; // the output is gone
        default:
            retry_in(1s, "Could not start duplication: " + hresult_text(hr));
            break;
        }
        return AcquireResult::Unavailable;
    }

    DXGI_OUTDUPL_DESC desc{};
    duplication->GetDesc(&desc);
    int width = static_cast<int>(desc.ModeDesc.Width);
    int height = static_cast<int>(desc.ModeDesc.Height);
    if (desc.Rotation == DXGI_MODE_ROTATION_ROTATE90 || desc.Rotation == DXGI_MODE_ROTATION_ROTATE270)
        std::swap(width, height);
    if (width != monitor_.width() || height != monitor_.height()) {
        hlog::info("{}: resolution changed to {}x{}", monitor_.name, width, height);
        return AcquireResult::Rebuild;
    }

    duplication_ = std::move(duplication);
    rotation_ = desc.Rotation;
    has_frame_ = false;
    if (!problem_.empty())
        hlog::info("{}: duplication restored", monitor_.name);
    problem_.clear();
    return AcquireResult::NewFrame;
}

AcquireResult DuplicationSource::on_failure(HRESULT hr, const char* operation)
{
    frame_held_ = false;
    duplication_.Reset();
    if (device_lost(hr) || gpu_->lost()) {
        hlog::warn("{}: GPU device lost during {} ({})", monitor_.name, operation, hresult_text(hr));
        return AcquireResult::Rebuild;
    }
    if (hr == DXGI_ERROR_ACCESS_LOST) {
        // Desktop switch, mode change or a full-screen app toggling exclusive mode: recreate right away.
        retry_at_ = Clock::now();
        problem_ = "Reconnecting";
        return AcquireResult::Unavailable;
    }
    retry_in(500ms, std::string(operation) + " failed: " + hresult_text(hr));
    return AcquireResult::Unavailable;
}

void DuplicationSource::release_frame()
{
    if (frame_held_ && duplication_)
        duplication_->ReleaseFrame();
    frame_held_ = false;
}

AcquireResult DuplicationSource::acquire(UINT timeout_ms)
{
    if (!duplication_) {
        const AcquireResult opened = open();
        if (opened != AcquireResult::NewFrame)
            return opened;
        timeout_ms = 0; // the first frame of a new duplication is available immediately
    }

    release_frame();
    DXGI_OUTDUPL_FRAME_INFO info{};
    ComPtr<IDXGIResource> resource;
    const HRESULT hr = duplication_->AcquireNextFrame(timeout_ms, &info, &resource);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT)
        return AcquireResult::NoChange;
    if (FAILED(hr))
        return on_failure(hr, "AcquireNextFrame");
    frame_held_ = true;

    // LastPresentTime == 0 means only the mouse pointer moved; the desktop image is unchanged.
    if (info.LastPresentTime.QuadPart == 0 && has_frame_)
        return AcquireResult::NoChange;

    ComPtr<ID3D11Texture2D> desktop;
    if (FAILED(resource.As(&desktop)) || !render(desktop.Get())) {
        if (gpu_->lost())
            return AcquireResult::Rebuild;
        return AcquireResult::NoChange;
    }
    has_frame_ = true;
    return AcquireResult::NewFrame;
}

bool DuplicationSource::render(ID3D11Texture2D* desktop)
{
    auto* device = gpu_->device.Get();
    auto* ctx = gpu_->context.Get();

    D3D11_TEXTURE2D_DESC desc{};
    desktop->GetDesc(&desc);

    ComPtr<ID3D11ShaderResourceView> view;
    if (desc.BindFlags & D3D11_BIND_SHADER_RESOURCE)
        device->CreateShaderResourceView(desktop, nullptr, &view);
    if (!view) {
        // Fall back to a private copy that can be sampled.
        D3D11_TEXTURE2D_DESC copy_desc{};
        if (copy_)
            copy_->GetDesc(&copy_desc);
        if (!copy_ || copy_desc.Width != desc.Width || copy_desc.Height != desc.Height ||
            copy_desc.Format != desc.Format) {
            copy_.Reset();
            copy_view_.Reset();
            copy_desc = desc;
            copy_desc.MipLevels = 1;
            copy_desc.ArraySize = 1;
            copy_desc.Usage = D3D11_USAGE_DEFAULT;
            copy_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            copy_desc.CPUAccessFlags = 0;
            copy_desc.MiscFlags = 0;
            if (FAILED(device->CreateTexture2D(&copy_desc, nullptr, &copy_)) ||
                FAILED(device->CreateShaderResourceView(copy_.Get(), nullptr, &copy_view_))) {
                copy_.Reset();
                copy_view_.Reset();
                return false;
            }
        }
        ctx->CopyResource(copy_.Get(), desktop);
        view = copy_view_;
    }

    // Map output pixels to desktop texels. Duplication hands out the unrotated scan-out image, so
    // rotated (portrait) displays are turned upright here.
    DownscaleParams p{};
    float o[2] = {0, 0}, ax[2] = {1, 0}, ay[2] = {0, 1};
    switch (rotation_) {
    case DXGI_MODE_ROTATION_ROTATE90:
        o[0] = 0; o[1] = 1; ax[0] = 0; ax[1] = -1; ay[0] = 1; ay[1] = 0;
        break;
    case DXGI_MODE_ROTATION_ROTATE180:
        o[0] = 1; o[1] = 1; ax[0] = -1; ax[1] = 0; ay[0] = 0; ay[1] = -1;
        break;
    case DXGI_MODE_ROTATION_ROTATE270:
        o[0] = 1; o[1] = 0; ax[0] = 0; ax[1] = 1; ay[0] = -1; ay[1] = 0;
        break;
    default:
        break;
    }
    std::memcpy(p.origin, o, sizeof o);
    std::memcpy(p.axis_x, ax, sizeof ax);
    std::memcpy(p.axis_y, ay, sizeof ay);
    p.out_size[0] = static_cast<float>(width_);
    p.out_size[1] = static_cast<float>(height_);
    const float span_x = std::hypot(ax[0] * desc.Width, ax[1] * desc.Height) / static_cast<float>(width_);
    const float span_y = std::hypot(ay[0] * desc.Width, ay[1] * desc.Height) / static_cast<float>(height_);
    p.taps_x = std::clamp(static_cast<int>(std::ceil(span_x / 2.0f)), 1, 16);
    p.taps_y = std::clamp(static_cast<int>(std::ceil(span_y / 2.0f)), 1, 16);
    p.hdr = desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 1 : 0;
    p.hdr_scale = 80.0f / std::max(80.0f, monitor_.sdr_white_nits);
    if (std::memcmp(&p, &params_, sizeof p) != 0) {
        params_ = p;
        ctx->UpdateSubresource(constants_.Get(), 0, nullptr, &params_, 0, 0);
    }

    const D3D11_VIEWPORT viewport{0, 0, static_cast<float>(width_), static_cast<float>(height_), 0, 1};
    ID3D11RenderTargetView* rtv = target_view_.Get();
    ID3D11ShaderResourceView* srv = view.Get();
    ID3D11SamplerState* sampler = gpu_->sampler.Get();
    ID3D11Buffer* cb = constants_.Get();
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    ctx->RSSetViewports(1, &viewport);
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(gpu_->vertex_shader.Get(), nullptr, 0);
    ctx->PSSetShader(gpu_->pixel_shader.Get(), nullptr, 0);
    ctx->PSSetShaderResources(0, 1, &srv);
    ctx->PSSetSamplers(0, 1, &sampler);
    ctx->PSSetConstantBuffers(0, 1, &cb);
    ctx->Draw(3, 0);

    ID3D11ShaderResourceView* none = nullptr;
    ctx->PSSetShaderResources(0, 1, &none);
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
    ctx->CopyResource(staging_.Get(), target_.Get());
    return true;
}

bool DuplicationSource::map(const uint8_t*& data, size_t& pitch)
{
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(gpu_->context->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
        return false;
    mapped_ = true;
    data = static_cast<const uint8_t*>(mapped.pData);
    pitch = mapped.RowPitch;
    return true;
}

void DuplicationSource::unmap()
{
    if (mapped_)
        gpu_->context->Unmap(staging_.Get(), 0);
    mapped_ = false;
}
