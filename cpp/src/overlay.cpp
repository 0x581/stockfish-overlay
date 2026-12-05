#include "overlay.h"

#include <d2d1.h>
#include <dwrite.h>
#include <winrt/base.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>

namespace co {
namespace {

constexpr UINT WM_OVERLAY_REDRAW = WM_APP + 1;
constexpr UINT_PTR kTopmostTimer = 1;
constexpr wchar_t kClassName[] = L"ChessOverlayCpp.Overlay";

D2D1_COLOR_F to_d2d(const Color& c) { return D2D1::ColorF(c.r, c.g, c.b, c.a); }

// Port of OverlayWindow._arrow: shaft + head polygon, slightly inset at both ends.
std::vector<D2D1_POINT_2F> arrow_polygon(PointF a, PointF b, float width) {
    const float dx = b.x - a.x, dy = b.y - a.y;
    const float length = std::hypot(dx, dy);
    if (length < 1.0f) return {};
    const float ux = dx / length, uy = dy / length;
    const float nx = -uy, ny = ux;
    const float head_len = std::min(width * 2.6f, length * 0.6f);
    const float head_w = width * 2.0f;
    const D2D1_POINT_2F a2{a.x + ux * width * 0.6f, a.y + uy * width * 0.6f};
    const D2D1_POINT_2F tip{b.x - ux * width * 0.4f, b.y - uy * width * 0.4f};
    const D2D1_POINT_2F base{tip.x - ux * head_len, tip.y - uy * head_len};
    const float hw = width / 2.0f;
    return {
        {a2.x + nx * hw, a2.y + ny * hw},
        {base.x + nx * hw, base.y + ny * hw},
        {base.x + nx * head_w, base.y + ny * head_w},
        tip,
        {base.x - nx * head_w, base.y - ny * head_w},
        {base.x - nx * hw, base.y - ny * hw},
        {a2.x - nx * hw, a2.y - ny * hw},
    };
}

}  // namespace

struct Overlay::Impl {
    HWND hwnd = nullptr;
    RECT bounds{};
    bool shown = false;
    bool want_visible = true;

    // GDI surface for UpdateLayeredWindow
    HDC mem_dc = nullptr;
    HBITMAP dib = nullptr;
    HGDIOBJ old_bmp = nullptr;
    int dib_w = 0, dib_h = 0;

    winrt::com_ptr<ID2D1Factory> d2d;
    winrt::com_ptr<IDWriteFactory> dwrite;
    winrt::com_ptr<ID2D1DCRenderTarget> rt;
    std::map<int, winrt::com_ptr<IDWriteTextFormat>> fonts;

    mutable std::mutex mtx;   // guards scene, err
    Scene scene;
    std::wstring err;

    static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        switch (msg) {
            case WM_NCCREATE: {
                auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
                SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
                break;
            }
            case WM_OVERLAY_REDRAW:
                if (self) self->render();
                return 0;
            case WM_TIMER:   // keep_topmost(): other topmost windows may cover us
                if (self && wp == kTopmostTimer && self->shown)
                    SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                return 0;
            case WM_MOUSEACTIVATE:
                return MA_NOACTIVATE;
            case WM_NCHITTEST:
                return HTTRANSPARENT;
            default:
                break;
        }
        return DefWindowProcW(h, msg, wp, lp);
    }

    void release_surface() {
        if (mem_dc) {
            if (old_bmp) SelectObject(mem_dc, old_bmp);
            DeleteDC(mem_dc);
        }
        if (dib) DeleteObject(dib);
        mem_dc = nullptr;
        dib = nullptr;
        old_bmp = nullptr;
        dib_w = dib_h = 0;
    }

    bool ensure_surface(int w, int h) {
        if (mem_dc && dib_w == w && dib_h == h) return true;
        release_surface();
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HDC screen = GetDC(nullptr);
        mem_dc = CreateCompatibleDC(screen);
        dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        ReleaseDC(nullptr, screen);
        if (!mem_dc || !dib) {
            release_surface();
            return false;
        }
        old_bmp = SelectObject(mem_dc, dib);
        dib_w = w;
        dib_h = h;
        return true;
    }

    bool ensure_target() {
        if (rt) return true;
        const auto props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        return SUCCEEDED(d2d->CreateDCRenderTarget(&props, rt.put()));
    }

    IDWriteTextFormat* font(float px) {
        const int key = std::max(6, static_cast<int>(std::lround(px)));
        auto& f = fonts[key];
        if (!f) {
            dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                     DWRITE_FONT_STRETCH_NORMAL, static_cast<float>(key), L"", f.put());
        }
        return f.get();
    }

    void fill_polygon(const std::vector<D2D1_POINT_2F>& pts, ID2D1Brush* brush) {
        if (pts.size() < 3) return;
        winrt::com_ptr<ID2D1PathGeometry> geo;
        if (FAILED(d2d->CreatePathGeometry(geo.put()))) return;
        winrt::com_ptr<ID2D1GeometrySink> sink;
        if (FAILED(geo->Open(sink.put()))) return;
        sink->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLines(pts.data() + 1, static_cast<UINT32>(pts.size() - 1));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
        rt->FillGeometry(geo.get(), brush);
    }

    void draw(const Scene& s) {
        winrt::com_ptr<ID2D1SolidColorBrush> brush;
        rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0), brush.put());
        auto with_opacity = [&](Color c) {
            c.a *= s.opacity;
            return to_d2d(c);
        };

        for (const auto& p : s.polys) {
            std::vector<D2D1_POINT_2F> pts;
            pts.reserve(p.pts.size());
            for (const auto& q : p.pts) pts.push_back({q.x, q.y});
            brush->SetColor(with_opacity(p.fill));
            fill_polygon(pts, brush.get());
        }
        for (const auto& a : s.arrows) {
            brush->SetColor(with_opacity(a.color));
            fill_polygon(arrow_polygon(a.from, a.to, a.width), brush.get());
        }
        for (const auto& t : s.texts) {
            IDWriteTextFormat* fmt = font(t.size);
            if (!fmt || t.text.empty()) continue;
            winrt::com_ptr<IDWriteTextLayout> layout;
            if (FAILED(dwrite->CreateTextLayout(t.text.c_str(), static_cast<UINT32>(t.text.size()), fmt,
                                                4096.0f, 4096.0f, layout.put())))
                continue;
            DWRITE_TEXT_METRICS m{};
            layout->GetMetrics(&m);
            const float pad = 4.0f;
            if (t.background.a > 0) {
                brush->SetColor(with_opacity(t.background));
                const D2D1_RECT_F r{t.pos.x, t.pos.y, t.pos.x + m.width + 2 * pad, t.pos.y + m.height + pad};
                rt->FillRoundedRectangle(D2D1::RoundedRect(r, 4.0f, 4.0f), brush.get());
            }
            brush->SetColor(with_opacity(t.color));
            rt->DrawTextLayout({t.pos.x + pad, t.pos.y + pad / 2}, layout.get(), brush.get());
        }
    }

    void render() {
        if (!hwnd) return;
        const int w = bounds.right - bounds.left, h = bounds.bottom - bounds.top;
        if (!want_visible || w <= 0 || h <= 0) {
            if (shown) ShowWindow(hwnd, SW_HIDE);
            shown = false;
            return;
        }
        if (!ensure_surface(w, h) || !ensure_target()) return;

        Scene s;
        {
            std::lock_guard lk(mtx);
            s = scene;
        }
        const RECT rc{0, 0, w, h};
        rt->BindDC(mem_dc, &rc);
        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(0, 0, 0, 0));
        draw(s);
        if (rt->EndDraw() == D2DERR_RECREATE_TARGET) rt = nullptr;

        POINT dst{bounds.left, bounds.top};
        SIZE size{w, h};
        POINT src{0, 0};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UpdateLayeredWindow(hwnd, nullptr, &dst, &size, mem_dc, &src, 0, &blend, ULW_ALPHA);
        if (!shown) {
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            shown = true;
        }
    }
};

Overlay::Overlay() : impl_(std::make_unique<Impl>()) {}

Overlay::~Overlay() {
    if (impl_->hwnd) DestroyWindow(impl_->hwnd);
    impl_->release_surface();
}

bool Overlay::create(HINSTANCE instance) {
    auto& d = *impl_;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d.d2d.put())) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(d.dwrite.put())))) {
        d.err = L"Direct2D/DirectWrite init failed";
        return false;
    }
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = &Impl::wndproc;
    wc.hInstance = instance;
    wc.lpszClassName = kClassName;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);   // fails harmlessly if already registered

    constexpr DWORD ex = WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
    d.hwnd = CreateWindowExW(ex, kClassName, L"Chess Overlay", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, &d);
    if (!d.hwnd) {
        d.err = L"CreateWindowEx failed";
        return false;
    }
    SetTimer(d.hwnd, kTopmostTimer, 1500, nullptr);
    return true;
}

void Overlay::set_bounds(const RECT& r) {
    auto& d = *impl_;
    if (EqualRect(&r, &d.bounds)) return;
    d.bounds = r;
    d.render();
}

void Overlay::set_scene(Scene scene) {
    {
        std::lock_guard lk(impl_->mtx);
        impl_->scene = std::move(scene);
    }
    if (impl_->hwnd) PostMessageW(impl_->hwnd, WM_OVERLAY_REDRAW, 0, 0);   // our own window only
}

void Overlay::set_visible(bool visible) {
    impl_->want_visible = visible;
    impl_->render();
}

bool Overlay::visible() const { return impl_->want_visible; }
HWND Overlay::hwnd() const { return impl_->hwnd; }

std::wstring Overlay::error() const {
    std::lock_guard lk(impl_->mtx);
    return impl_->err;
}

}  // namespace co
