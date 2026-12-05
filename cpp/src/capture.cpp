#include "capture.h"

#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi.h>
#include <inspectable.h>

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>

#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <mutex>

namespace wgc = winrt::Windows::Graphics::Capture;
namespace wdx = winrt::Windows::Graphics::DirectX;
namespace wd3d = winrt::Windows::Graphics::DirectX::Direct3D11;

namespace co {

// ---------------------------------------------------------------------------------------------
// window helpers
// ---------------------------------------------------------------------------------------------

std::vector<WindowInfo> list_capturable_windows() {
    std::vector<WindowInfo> out;
    EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto& v = *reinterpret_cast<std::vector<WindowInfo>*>(lp);
            if (!IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid == GetCurrentProcessId()) return TRUE;
            BOOL cloaked = FALSE;
            DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
            if (cloaked) return TRUE;
            if (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;
            const int len = GetWindowTextLengthW(hwnd);
            if (len <= 0) return TRUE;
            std::wstring title(static_cast<size_t>(len) + 1, L'\0');
            title.resize(static_cast<size_t>(GetWindowTextW(hwnd, title.data(), len + 1)));
            v.push_back({hwnd, std::move(title)});
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&out));
    return out;
}

bool window_frame_bounds(HWND hwnd, RECT& out) {
    if (!IsWindow(hwnd)) return false;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &out, sizeof(out))))
        return true;
    return GetWindowRect(hwnd, &out) != FALSE;
}

// ---------------------------------------------------------------------------------------------
// Capture::Impl
// ---------------------------------------------------------------------------------------------

struct Capture::Impl {
    winrt::com_ptr<ID3D11Device> d3d;
    winrt::com_ptr<ID3D11DeviceContext> ctx;
    wd3d::IDirect3DDevice device{nullptr};

    wgc::GraphicsCaptureItem item{nullptr};
    wgc::Direct3D11CaptureFramePool pool{nullptr};
    wgc::GraphicsCaptureSession session{nullptr};
    wgc::Direct3D11CaptureFramePool::FrameArrived_revoker frame_revoker;
    wgc::GraphicsCaptureItem::Closed_revoker closed_revoker;
    winrt::Windows::Graphics::SizeInt32 size{};

    winrt::com_ptr<ID3D11Texture2D> staging;
    mutable std::mutex mtx;   // guards frame, staging, ctx, err
    Frame frame;
    std::wstring err;
    std::atomic<uint64_t> count{0};
    std::atomic<bool> closed{false};
    std::atomic<bool> active{false};

    void set_error(std::wstring msg) {
        std::lock_guard lk(mtx);
        err = std::move(msg);
    }

    bool init_device() {
        if (d3d) return true;
        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                       D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 2,
                                       D3D11_SDK_VERSION, d3d.put(), nullptr, ctx.put());
        if (FAILED(hr)) {   // no usable GPU: software rasterizer
            hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 2,
                                   D3D11_SDK_VERSION, d3d.put(), nullptr, ctx.put());
        }
        if (FAILED(hr)) {
            set_error(L"D3D11CreateDevice failed");
            return false;
        }
        auto dxgi = d3d.as<IDXGIDevice>();
        winrt::com_ptr<::IInspectable> insp;
        if (FAILED(CreateDirect3D11DeviceFromDXGIDevice(dxgi.get(), insp.put()))) {
            set_error(L"CreateDirect3D11DeviceFromDXGIDevice failed");
            return false;
        }
        device = winrt::Windows::Foundation::IInspectable(insp.detach(), winrt::take_ownership_from_abi)
                     .as<wd3d::IDirect3DDevice>();
        return true;
    }

    bool begin(const wgc::GraphicsCaptureItem& it) {
        item = it;
        size = it.Size();
        closed = false;
        pool = wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(
            device, wdx::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, size);
        session = pool.CreateCaptureSession(item);
        try {
            session.IsCursorCaptureEnabled(false);   // the mouse pointer is noise for recognition
        } catch (...) {
        }
        frame_revoker = pool.FrameArrived(winrt::auto_revoke,
                                          [this](const auto& sender, const auto&) { on_frame(sender); });
        closed_revoker = item.Closed(winrt::auto_revoke, [this](const auto&, const auto&) { closed = true; });
        session.StartCapture();
        active = true;
        return true;
    }

    void on_frame(const wgc::Direct3D11CaptureFramePool& sender) {
        auto f = sender.TryGetNextFrame();
        if (!f) return;
        const auto content = f.ContentSize();
        const bool resized = content.Width != size.Width || content.Height != size.Height;

        winrt::com_ptr<ID3D11Texture2D> tex;
        auto access = f.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
        if (FAILED(access->GetInterface(winrt::guid_of<ID3D11Texture2D>(), tex.put_void()))) return;

        D3D11_TEXTURE2D_DESC desc{};
        tex->GetDesc(&desc);
        const int w = std::min<int>(content.Width, static_cast<int>(desc.Width));
        const int h = std::min<int>(content.Height, static_cast<int>(desc.Height));

        if (w > 0 && h > 0) {
            std::lock_guard lk(mtx);
            D3D11_TEXTURE2D_DESC sdesc{};
            if (staging) staging->GetDesc(&sdesc);
            if (!staging || sdesc.Width != desc.Width || sdesc.Height != desc.Height) {
                staging = nullptr;
                D3D11_TEXTURE2D_DESC s = desc;
                s.Usage = D3D11_USAGE_STAGING;
                s.BindFlags = 0;
                s.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                s.MiscFlags = 0;
                s.MipLevels = 1;
                s.ArraySize = 1;
                s.SampleDesc = {1, 0};
                d3d->CreateTexture2D(&s, nullptr, staging.put());
            }
            if (staging) {
                ctx->CopyResource(staging.get(), tex.get());
                D3D11_MAPPED_SUBRESOURCE map{};
                if (SUCCEEDED(ctx->Map(staging.get(), 0, D3D11_MAP_READ, 0, &map))) {
                    frame.width = w;
                    frame.height = h;
                    frame.stride = w * 4;
                    frame.bgra.resize(static_cast<size_t>(frame.stride) * h);
                    const auto* src = static_cast<const uint8_t*>(map.pData);
                    for (int y = 0; y < h; ++y)
                        std::memcpy(frame.bgra.data() + static_cast<size_t>(y) * frame.stride,
                                    src + static_cast<size_t>(y) * map.RowPitch, frame.stride);
                    ctx->Unmap(staging.get(), 0);
                    frame.id = ++count;
                }
            }
        }

        f.Close();
        if (resized && content.Width > 0 && content.Height > 0) {
            size = content;
            pool.Recreate(device, wdx::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, size);
        }
    }

    void end() {
        active = false;
        frame_revoker.revoke();
        closed_revoker.revoke();
        if (session) session.Close();
        if (pool) pool.Close();
        session = nullptr;
        pool = nullptr;
        item = nullptr;
    }
};

// ---------------------------------------------------------------------------------------------
// Capture
// ---------------------------------------------------------------------------------------------

Capture::Capture() : impl_(std::make_unique<Impl>()) {}
Capture::~Capture() { stop(); }

bool Capture::start_window(HWND hwnd) {
    stop();
    try {
        if (!wgc::GraphicsCaptureSession::IsSupported()) {
            impl_->set_error(L"Windows.Graphics.Capture is not supported on this system");
            return false;
        }
        if (!impl_->init_device()) return false;
        auto interop = winrt::get_activation_factory<wgc::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
        wgc::GraphicsCaptureItem it{nullptr};
        const winrt::guid iid = winrt::guid_of<wgc::GraphicsCaptureItem>();
        winrt::check_hresult(interop->CreateForWindow(hwnd, reinterpret_cast<const GUID&>(iid), winrt::put_abi(it)));
        impl_->set_error({});
        return impl_->begin(it);
    } catch (const winrt::hresult_error& e) {
        impl_->set_error(L"window capture failed: " + std::wstring(e.message()));
        return false;
    }
}

bool Capture::start_monitor(HMONITOR monitor) {
    stop();
    try {
        if (!wgc::GraphicsCaptureSession::IsSupported()) {
            impl_->set_error(L"Windows.Graphics.Capture is not supported on this system");
            return false;
        }
        if (!impl_->init_device()) return false;
        auto interop = winrt::get_activation_factory<wgc::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
        wgc::GraphicsCaptureItem it{nullptr};
        const winrt::guid iid = winrt::guid_of<wgc::GraphicsCaptureItem>();
        winrt::check_hresult(interop->CreateForMonitor(monitor, reinterpret_cast<const GUID&>(iid), winrt::put_abi(it)));
        impl_->set_error({});
        return impl_->begin(it);
    } catch (const winrt::hresult_error& e) {
        impl_->set_error(L"monitor capture failed: " + std::wstring(e.message()));
        return false;
    }
}

void Capture::stop() {
    if (impl_) impl_->end();
}

bool Capture::running() const { return impl_->active && !impl_->closed; }
bool Capture::source_closed() const { return impl_->closed; }
uint64_t Capture::frame_count() const { return impl_->count; }

bool Capture::latest(Frame& out, uint64_t newer_than) const {
    std::lock_guard lk(impl_->mtx);
    if (impl_->frame.id == 0 || impl_->frame.id <= newer_than) return false;
    out = impl_->frame;
    return true;
}

std::wstring Capture::error() const {
    std::lock_guard lk(impl_->mtx);
    return impl_->err;
}

// ---------------------------------------------------------------------------------------------

bool save_bmp(const Frame& frame, const std::wstring& path) {
    if (frame.width <= 0 || frame.height <= 0) return false;
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = frame.width;
    info.biHeight = -frame.height;   // top-down
    info.biPlanes = 1;
    info.biBitCount = 32;
    info.biCompression = BI_RGB;
    info.biSizeImage = static_cast<DWORD>(frame.bgra.size());
    BITMAPFILEHEADER file{};
    file.bfType = 0x4D42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + info.biSizeImage;

    std::ofstream os(path, std::ios::binary);
    if (!os) return false;
    os.write(reinterpret_cast<const char*>(&file), sizeof(file));
    os.write(reinterpret_cast<const char*>(&info), sizeof(info));
    os.write(reinterpret_cast<const char*>(frame.bgra.data()), static_cast<std::streamsize>(frame.bgra.size()));
    return static_cast<bool>(os);
}

}  // namespace co
