// Settings / control window built with Dear ImGui (DirectX 11 + Win32 backends).
// Full C++ port of gui.py: capture source, board detection/calibration, local UCI engine, overlay toggles.
#include "settings_window.h"

#include <commdlg.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <winrt/base.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace co
{

    std::string to_utf8(const std::wstring &w)
    {
        if (w.empty())
            return {};
        const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
        std::string s(static_cast<size_t>(n), '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
        return s;
    }

    std::wstring from_utf8(const std::string &s)
    {
        if (s.empty())
            return {};
        const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        std::wstring w(static_cast<size_t>(n), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
        return w;
    }

    namespace
    {
        constexpr wchar_t kClassName[] = L"ChessOverlayCpp.Settings";

        // ---- Palette -------------------------------------------------------------------------
        constexpr ImVec4 kBg{0.067f, 0.075f, 0.090f, 1.0f};
        constexpr ImVec4 kPanel{0.106f, 0.118f, 0.141f, 1.0f};
        constexpr ImVec4 kPanelHi{0.145f, 0.161f, 0.192f, 1.0f};
        constexpr ImVec4 kBorder{0.200f, 0.220f, 0.260f, 1.0f};
        constexpr ImVec4 kText{0.910f, 0.925f, 0.945f, 1.0f};
        constexpr ImVec4 kTextDim{0.560f, 0.590f, 0.640f, 1.0f};
        constexpr ImVec4 kUiGreen{0.298f, 0.784f, 0.427f, 1.0f}; // green, matches best-move arrow
        constexpr ImVec4 kUiBlue{0.290f, 0.565f, 0.886f, 1.0f};
        constexpr ImVec4 kUiRed{0.906f, 0.333f, 0.333f, 1.0f};
        constexpr ImVec4 kUiAmber{0.980f, 0.745f, 0.275f, 1.0f};

        ImVec4 scaled(ImVec4 c, float f)
        {
            return {std::min(1.0f, c.x * f), std::min(1.0f, c.y * f), std::min(1.0f, c.z * f), c.w};
        }
        ImVec4 alpha(ImVec4 c, float a) { return {c.x, c.y, c.z, a}; }

        void apply_theme(float scale)
        {
            ImGuiStyle &st = ImGui::GetStyle();
            st = ImGuiStyle();
            st.WindowPadding = {16, 14};
            st.FramePadding = {10, 6};
            st.ItemSpacing = {8, 8};
            st.ItemInnerSpacing = {6, 6};
            st.CellPadding = {6, 4};
            st.ScrollbarSize = 12;
            st.GrabMinSize = 12;
            st.WindowRounding = 0;
            st.ChildRounding = 8;
            st.FrameRounding = 6;
            st.PopupRounding = 6;
            st.GrabRounding = 6;
            st.TabRounding = 6;
            st.ScrollbarRounding = 6;
            st.WindowBorderSize = 0;
            st.ChildBorderSize = 1;
            st.FrameBorderSize = 0;
            st.TabBarBorderSize = 1;
            st.SeparatorTextBorderSize = 1;
            st.SeparatorTextPadding = {0, 4};

            ImVec4 *c = st.Colors;
            c[ImGuiCol_Text] = kText;
            c[ImGuiCol_TextDisabled] = kTextDim;
            c[ImGuiCol_WindowBg] = kBg;
            c[ImGuiCol_ChildBg] = kPanel;
            c[ImGuiCol_PopupBg] = kPanel;
            c[ImGuiCol_Border] = kBorder;
            c[ImGuiCol_BorderShadow] = {0, 0, 0, 0};
            c[ImGuiCol_FrameBg] = kPanelHi;
            c[ImGuiCol_FrameBgHovered] = scaled(kPanelHi, 1.25f);
            c[ImGuiCol_FrameBgActive] = scaled(kPanelHi, 1.45f);
            c[ImGuiCol_TitleBg] = kBg;
            c[ImGuiCol_TitleBgActive] = kBg;
            c[ImGuiCol_ScrollbarBg] = {0, 0, 0, 0};
            c[ImGuiCol_ScrollbarGrab] = kBorder;
            c[ImGuiCol_ScrollbarGrabHovered] = scaled(kBorder, 1.3f);
            c[ImGuiCol_ScrollbarGrabActive] = scaled(kBorder, 1.5f);
            c[ImGuiCol_CheckMark] = kUiGreen;
            c[ImGuiCol_SliderGrab] = kUiGreen;
            c[ImGuiCol_SliderGrabActive] = scaled(kUiGreen, 1.15f);
            c[ImGuiCol_Button] = kPanelHi;
            c[ImGuiCol_ButtonHovered] = scaled(kPanelHi, 1.3f);
            c[ImGuiCol_ButtonActive] = scaled(kPanelHi, 1.55f);
            c[ImGuiCol_Header] = alpha(kUiGreen, 0.22f);
            c[ImGuiCol_HeaderHovered] = alpha(kUiGreen, 0.32f);
            c[ImGuiCol_HeaderActive] = alpha(kUiGreen, 0.42f);
            c[ImGuiCol_Separator] = kBorder;
            c[ImGuiCol_Tab] = kPanel;
            c[ImGuiCol_TabHovered] = kPanelHi;
            c[ImGuiCol_TabSelected] = kPanelHi;
            c[ImGuiCol_TabSelectedOverline] = kUiGreen;
            c[ImGuiCol_TabDimmed] = kPanel;
            c[ImGuiCol_TabDimmedSelected] = kPanelHi;
            c[ImGuiCol_TextSelectedBg] = alpha(kUiGreen, 0.35f);
            c[ImGuiCol_NavCursor] = kUiGreen;

            st.ScaleAllSizes(scale);
            st.FontScaleDpi = scale;
        }

        // ---- Small widgets -------------------------------------------------------------------
        bool colored_button(const char *label, ImVec4 col, ImVec2 size = {0, 0})
        {
            ImGui::PushStyleColor(ImGuiCol_Button, col);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, scaled(col, 1.12f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, scaled(col, 0.88f));
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.04f, 0.06f, 0.05f, 1.0f});
            const bool r = ImGui::Button(label, size);
            ImGui::PopStyleColor(4);
            return r;
        }

        // Rounded "● Label" chip, used for the status row in the header.
        void status_chip(const char *label, ImVec4 dot)
        {
            ImDrawList *dl = ImGui::GetWindowDrawList();
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float h = ImGui::GetFrameHeight();
            const ImVec2 ts = ImGui::CalcTextSize(label);
            const float pad = h * 0.42f, r = h * 0.16f;
            const float w = pad + r * 2 + pad * 0.6f + ts.x + pad;
            dl->AddRectFilled(p, {p.x + w, p.y + h}, ImGui::GetColorU32(kPanelHi), h * 0.5f);
            dl->AddCircleFilled({p.x + pad + r, p.y + h * 0.5f}, r, ImGui::GetColorU32(dot));
            dl->AddText({p.x + pad + r * 2 + pad * 0.6f, p.y + (h - ts.y) * 0.5f}, ImGui::GetColorU32(kText), label);
            ImGui::Dummy({w, h});
        }

        // Checkbox preceded by a small colour swatch (arrow colours).
        void swatch_checkbox(const char *label, bool *v, ImVec4 col)
        {
            const float h = ImGui::GetFrameHeight();
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddRectFilled({p.x, p.y + h * 0.3f}, {p.x + h * 0.4f, p.y + h * 0.7f},
                                                      ImGui::GetColorU32(col), h * 0.1f);
            ImGui::Dummy({h * 0.4f, h});
            ImGui::SameLine();
            ImGui::Checkbox(label, v);
        }

        void field_label(const char *text)
        {
            ImGui::TextColored(kTextDim, "%s", text);
        }

        // Horizontal White/Black evaluation bar (White grows from the left).
        void eval_bar(const UiState &ui, float height)
        {
            float frac = 0.5f;
            if (ui.eval_valid)
            {
                if (ui.eval_mate != 0)
                    frac = ui.eval_mate > 0 ? 1.0f : 0.0f;
                else
                    frac = 0.5f + 0.5f * std::tanh(ui.eval_pawns / 4.0f);
            }
            frac = std::clamp(frac, 0.03f, 0.97f);

            ImDrawList *dl = ImGui::GetWindowDrawList();
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            const float rnd = height * 0.5f;
            dl->AddRectFilled(p, {p.x + w, p.y + height}, IM_COL32(38, 40, 46, 255), rnd);
            dl->AddRectFilled(p, {p.x + w * frac, p.y + height}, IM_COL32(236, 238, 242, 255), rnd,
                              ImDrawFlags_RoundCornersLeft);
            const float mid = p.x + w * 0.5f;
            dl->AddLine({mid, p.y - 2}, {mid, p.y + height + 2}, ImGui::GetColorU32(alpha(kUiAmber, 0.8f)), 1.5f);
            ImGui::Dummy({w, height});
        }

        bool browse_for_engine(char *out, size_t out_size, HWND owner)
        {
            wchar_t file[MAX_PATH]{};
            const std::wstring cur = from_utf8(out);
            if (cur.size() < MAX_PATH)
                std::copy(cur.begin(), cur.end(), file);
            OPENFILENAMEW ofn{sizeof(ofn)};
            ofn.hwndOwner = owner;
            ofn.lpstrFilter = L"UCI engine (*.exe)\0*.exe\0All files\0*.*\0";
            ofn.lpstrFile = file;
            ofn.nMaxFile = MAX_PATH;
            ofn.lpstrTitle = L"Choose a UCI engine";
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (!GetOpenFileNameW(&ofn))
                return false;
            std::snprintf(out, out_size, "%s", to_utf8(file).c_str());
            return true;
        }

        std::string lower_ascii(std::string s)
        {
            for (char &c : s)
                if (c >= 'A' && c <= 'Z')
                    c = static_cast<char>(c - 'A' + 'a');
            return s;
        }

        // Asks for a file name and writes the PGN there. Returns a status line.
        std::string save_pgn(const std::string &pgn, HWND owner)
        {
            wchar_t file[MAX_PATH] = L"game.pgn";
            OPENFILENAMEW ofn{sizeof(ofn)};
            ofn.hwndOwner = owner;
            ofn.lpstrFilter = L"PGN file (*.pgn)\0*.pgn\0All files\0*.*\0";
            ofn.lpstrFile = file;
            ofn.nMaxFile = MAX_PATH;
            ofn.lpstrDefExt = L"pgn";
            ofn.lpstrTitle = L"Save game as PGN";
            ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (!GetSaveFileNameW(&ofn))
                return "Save cancelled.";
            FILE *f = nullptr;
            if (_wfopen_s(&f, file, L"wb") != 0 || !f)
                return "Could not write " + to_utf8(file);
            const bool ok = std::fwrite(pgn.data(), 1, pgn.size(), f) == pgn.size();
            std::fclose(f);
            return ok ? "Game saved: " + to_utf8(file) : "Could not write " + to_utf8(file);
        }

        const char *file_name_of(const char *path)
        {
            const char *a = std::strrchr(path, '\\');
            const char *b = std::strrchr(path, '/');
            const char *s = std::max(a, b);
            return s ? s + 1 : path;
        }
    } // namespace

    struct SettingsWindow::Impl
    {
        HWND hwnd = nullptr;
        bool alive = false;
        bool imgui_ready = false;
        UINT resize_w = 0, resize_h = 0;
        std::wstring err;
        ImFont *font_bold = nullptr;

        winrt::com_ptr<ID3D11Device> device;
        winrt::com_ptr<ID3D11DeviceContext> ctx;
        winrt::com_ptr<IDXGISwapChain> swap;
        winrt::com_ptr<ID3D11RenderTargetView> rtv;

        static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
        {
            if (ImGui_ImplWin32_WndProcHandler(h, msg, wp, lp))
                return TRUE;
            auto *self = reinterpret_cast<Impl *>(GetWindowLongPtrW(h, GWLP_USERDATA));
            switch (msg)
            {
            case WM_NCCREATE:
            {
                auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
                SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
                break;
            }
            case WM_SIZE:
                if (self && wp != SIZE_MINIMIZED)
                {
                    self->resize_w = LOWORD(lp);
                    self->resize_h = HIWORD(lp);
                }
                return 0;
            case WM_GETMINMAXINFO:
            {
                auto *mm = reinterpret_cast<MINMAXINFO *>(lp);
                const UINT dpi = GetDpiForWindow(h);
                mm->ptMinTrackSize.x = MulDiv(440, dpi ? dpi : 96, 96);
                mm->ptMinTrackSize.y = MulDiv(520, dpi ? dpi : 96, 96);
                return 0;
            }
            case WM_SYSCOMMAND:
                if ((wp & 0xfff0) == SC_KEYMENU)
                    return 0; // no ALT menu
                break;
            case WM_DESTROY:
                if (self)
                    self->alive = false;
                return 0;
            default:
                break;
            }
            return DefWindowProcW(h, msg, wp, lp);
        }

        bool create_device()
        {
            DXGI_SWAP_CHAIN_DESC sd{};
            sd.BufferCount = 2;
            sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            sd.OutputWindow = hwnd;
            sd.SampleDesc.Count = 1;
            sd.Windowed = TRUE;
            sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
            HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2,
                                                       D3D11_SDK_VERSION, &sd, swap.put(), device.put(), nullptr,
                                                       ctx.put());
            if (hr == DXGI_ERROR_UNSUPPORTED)
                hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2,
                                                   D3D11_SDK_VERSION, &sd, swap.put(), device.put(), nullptr,
                                                   ctx.put());
            if (FAILED(hr))
                return false;
            create_rtv();
            return true;
        }

        void create_rtv()
        {
            winrt::com_ptr<ID3D11Texture2D> back;
            swap->GetBuffer(0, IID_PPV_ARGS(back.put()));
            device->CreateRenderTargetView(back.get(), nullptr, rtv.put());
        }

        // ---- Layout sections ---------------------------------------------------------------
        size_t last_move_count = 0;
        bool applied_topmost = false;
        bool focus_filter = false;

        void draw_header(const UiState &ui)
        {
            ImGui::PushFont(font_bold, ImGui::GetStyle().FontSizeBase * 1.35f);
            ImGui::TextUnformatted("Chess Overlay");
            ImGui::PopFont();
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(kTextDim, "Local analyzer");

            status_chip(ui.capture_running ? "Capturing" : "Not capturing", ui.capture_running ? kUiGreen : kTextDim);
            ImGui::SameLine();
            if (ui.tracking_lost)
                status_chip("Tracking lost", kUiRed);
            else if (ui.board_calibrated)
                status_chip("Board ready", kUiGreen);
            else
                status_chip(ui.board_detected ? "Calibrating" : "No board", ui.board_detected ? kUiAmber : kTextDim);
            ImGui::SameLine();
            if (ui.engine_running && ui.analysis_paused)
                status_chip("Engine paused", kUiAmber);
            else
                status_chip(ui.engine_running ? "Engine on" : "Engine off", ui.engine_running ? kUiGreen : kUiRed);
        }

        void draw_eval_card(const UiState &ui)
        {
            const ImGuiStyle &st = ImGui::GetStyle();
            const float big = st.FontSizeBase * 2.1f;
            const float card_h = big * st.FontScaleDpi + st.ItemSpacing.y * 2 + 8.0f * st.FontScaleDpi +
                                 st.WindowPadding.y * 2;
            ImGui::BeginChild("##eval", {0, card_h}, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);

            const bool show = ui.eval_valid && !ui.analysis_paused;

            // Left: evaluation number
            ImGui::PushFont(font_bold, big);
            if (show)
                ImGui::TextColored(ui.eval_mate != 0 ? kUiAmber : kText, "%s", ui.eval_text.c_str());
            else
                ImGui::TextColored(kTextDim, "--");
            ImGui::PopFont();

            // Right: best move / threat
            ImGui::SameLine(0, 18.0f * st.FontScaleDpi);
            ImGui::BeginGroup();
            if (show && !ui.best_move_text.empty())
            {
                ImGui::TextColored(kTextDim, ui.my_turn ? "Best move" : "Opponent's threat");
                ImGui::PushFont(font_bold, st.FontSizeBase * 1.25f);
                ImGui::TextColored(ui.my_turn ? kUiGreen : kUiRed, "%s", ui.best_move_text.c_str());
                ImGui::PopFont();
            }
            else
            {
                ImGui::TextColored(kTextDim, "Best move");
                const char *why = !ui.engine_running   ? "engine not running"
                                  : ui.analysis_paused ? "analysis paused (Ctrl+Shift+P)"
                                                       : "waiting for a position ...";
                ImGui::TextColored(kTextDim, "%s", why);
            }
            ImGui::EndGroup();

            if (show)
            {
                char right[64];
                std::snprintf(right, sizeof(right), "%s to move  |  depth %d", ui.white_to_move ? "White" : "Black",
                              ui.eval_depth);
                const float tw = ImGui::CalcTextSize(right).x;
                ImGui::SameLine(ImGui::GetContentRegionMax().x - tw);
                ImGui::TextColored(kTextDim, "%s", right);
            }

            eval_bar(ui, 8.0f * st.FontScaleDpi);
            ImGui::EndChild();
        }

        void tab_capture(UiState &ui)
        {
            const ImGuiStyle &st = ImGui::GetStyle();
            field_label("Source window (captured read-only)");
            const bool has_sel = ui.selected >= 0 && ui.selected < static_cast<int>(ui.windows.size());
            const std::string sel_title = has_sel ? to_utf8(ui.windows[static_cast<size_t>(ui.selected)].title)
                                                  : std::string("Choose a window ...");
            const float reload_w = ImGui::CalcTextSize("Refresh").x + st.FramePadding.x * 2;
            ImGui::SetNextItemWidth(-(reload_w + st.ItemSpacing.x));
            if (ImGui::BeginCombo("##window", sel_title.c_str(), ImGuiComboFlags_HeightLarge))
            {
                if (focus_filter)
                {
                    ImGui::SetKeyboardFocusHere();
                    focus_filter = false;
                }
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::InputTextWithHint("##filter", "Type to filter ...", ui.window_filter, sizeof(ui.window_filter));
                const std::string needle = lower_ascii(ui.window_filter);
                int shown = 0;
                for (int i = 0; i < static_cast<int>(ui.windows.size()); ++i)
                {
                    const std::string t = to_utf8(ui.windows[static_cast<size_t>(i)].title);
                    if (!needle.empty() && lower_ascii(t).find(needle) == std::string::npos)
                        continue;
                    ++shown;
                    ImGui::PushID(i);
                    if (ImGui::Selectable(t.c_str(), i == ui.selected))
                        ui.selected = i;
                    ImGui::PopID();
                }
                if (shown == 0)
                    ImGui::TextColored(kTextDim, "No matching window.");
                ImGui::EndCombo();
            }
            else
            {
                focus_filter = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Refresh"))
                ui.req_refresh = true;

            ImGui::Spacing();
            const ImVec2 big_btn{(ImGui::GetContentRegionAvail().x - st.ItemSpacing.x) * 0.5f,
                                 ImGui::GetFrameHeight() * 1.3f};
            if (!ui.capture_running)
            {
                ImGui::BeginDisabled(!has_sel);
                if (colored_button("Start capture", kUiGreen, big_btn))
                    ui.req_start = true;
                ImGui::EndDisabled();
            }
            else if (colored_button("Stop capture", kUiRed, big_btn))
            {
                ui.req_stop = true;
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(ui.frames == 0);
            if (ImGui::Button("Save snapshot", {-FLT_MIN, big_btn.y}))
                ui.req_snapshot = true;
            ImGui::EndDisabled();

            ImGui::Checkbox("Resume this window on next launch", &ui.resume_capture);
            ImGui::SetItemTooltip("Remembers the captured window by its title and starts capturing it\n"
                                  "automatically when Chess Overlay starts.");

            ImGui::Spacing();
            if (ui.capture_running)
                ImGui::TextColored(kTextDim, "%d x %d   |   %.0f fps   |   %llu frames", ui.frame_w, ui.frame_h, ui.fps,
                                   static_cast<unsigned long long>(ui.frames));
            else
                ImGui::TextColored(kTextDim, "Capture stopped.");
            if (ImGui::SmallButton("Open snapshot folder"))
                ui.req_open_snapshots = true;
        }

        void tab_board(UiState &ui)
        {
            ImGui::Checkbox("Find the board automatically", &ui.auto_detect);
            if (ImGui::Checkbox("Detect my colour automatically", &ui.auto_color) && ui.auto_color)
                ui.req_reset_game = true; // re-detect from the starting position
            ImGui::SetItemTooltip("From the starting position: the colour at the bottom of the screen is yours.\n"
                                  "White's pieces are recognised as the brighter ones.");
            ImGui::SameLine();
            if (ui.board_calibrated && ui.auto_color)
                ImGui::TextColored(kUiGreen, "-> you play %s", ui.play_as_black ? "Black" : "White");
            else if (ui.auto_color)
                ImGui::TextColored(kTextDim, "(waiting for the starting position)");
            else
                ImGui::NewLine();

            // Manual choice: switches automatic detection off.
            if (ImGui::Checkbox("I play Black", &ui.play_as_black))
            {
                ui.auto_color = false;
                ui.board_flipped = ui.play_as_black;
                ui.req_reset_game = true;
            }
            ImGui::SameLine();
            if (ImGui::Checkbox("Board flipped", &ui.board_flipped))
            {
                ui.auto_color = false;
                ui.req_reset_game = true;
            }

            ImGui::Spacing();
            const float w3 = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2) / 3.0f;
            if (ImGui::Button("New game", {w3, 0}))
                ui.req_reset_game = true;
            ImGui::SetItemTooltip("Back to the starting position (Ctrl+Shift+R)");
            ImGui::SameLine();
            if (ImGui::Button("Find board again", {w3, 0}))
                ui.req_recalibrate_board = true;
            ImGui::SameLine();
            if (ImGui::Button("Click 4 corners", {w3, 0}))
                ui.req_start_manual_calib = true;
            ImGui::SetItemTooltip("Manual calibration: click the 4 outer corners of the board one after another");

            ImGui::Spacing();
            if (ui.calibrating_corners)
            {
                static constexpr const char *kCornerNames[4] = {"top-left", "top-right", "bottom-right", "bottom-left"};
                ImGui::TextColored(kUiAmber, "Calibration %d/4: click the %s corner  (Esc = cancel)", ui.calib_step + 1,
                                   kCornerNames[std::clamp(ui.calib_step, 0, 3)]);
            }
            else if (ui.board_calibrated)
            {
                ImGui::TextColored(kUiGreen, "Board found and calibrated.");
            }
            else if (ui.board_detected)
            {
                ImGui::TextColored(kUiAmber, "Board found - please show the starting position.");
                if (!ui.calib_issue.empty())
                    ImGui::TextColored(kTextDim, "%s", ui.calib_issue.c_str());
            }
            else
            {
                ImGui::TextColored(kTextDim, "Looking for an 8x8 board ...");
            }

            if (!ui.current_fen.empty())
            {
                ImGui::Spacing();
                field_label("Current position (FEN)");
                const float copy_w = ImGui::CalcTextSize("Copy").x + ImGui::GetStyle().FramePadding.x * 2;
                ImGui::SetNextItemWidth(-(copy_w + ImGui::GetStyle().ItemSpacing.x));
                ImGui::InputText("##fen", ui.current_fen.data(), ui.current_fen.size() + 1,
                                 ImGuiInputTextFlags_ReadOnly);
                ImGui::SameLine();
                if (ImGui::Button("Copy##fen"))
                {
                    ImGui::SetClipboardText(ui.current_fen.c_str());
                    ui.status = "FEN copied to the clipboard.";
                }
            }
        }

        void tab_moves(UiState &ui)
        {
            const ImGuiStyle &st = ImGui::GetStyle();
            const float w3 = (ImGui::GetContentRegionAvail().x - st.ItemSpacing.x * 2) / 3.0f;
            ImGui::BeginDisabled(ui.san_moves.empty());
            if (ImGui::Button("Copy PGN", {w3, 0}))
            {
                ImGui::SetClipboardText(ui.pgn.c_str());
                ui.status = "PGN copied to the clipboard.";
            }
            ImGui::SameLine();
            if (ImGui::Button("Copy moves", {w3, 0}))
            {
                ImGui::SetClipboardText(ui.movetext.c_str());
                ui.status = "Move list copied to the clipboard.";
            }
            ImGui::SameLine();
            if (ImGui::Button("Save PGN ...", {w3, 0}))
                ui.status = save_pgn(ui.pgn, hwnd);
            ImGui::EndDisabled();

            ImGui::Spacing();
            if (ui.san_moves.empty())
            {
                ImGui::TextColored(kTextDim, "No moves yet. Moves appear here as they are recognised.");
                return;
            }

            const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
                                          ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchSame;
            if (ImGui::BeginTable("##moves", 3, flags, {0, ImGui::GetContentRegionAvail().y}))
            {
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("000.").x);
                ImGui::TableSetupColumn("White");
                ImGui::TableSetupColumn("Black");
                ImGui::TableHeadersRow();

                // Pair plies into rows; a record that starts with Black leaves the first White cell empty.
                const int offset = ui.record_starts_black ? 1 : 0;
                const int total = static_cast<int>(ui.san_moves.size()) + offset;
                const int rows = (total + 1) / 2;
                for (int r = 0; r < rows; ++r)
                {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextColored(kTextDim, "%d.", ui.first_move_number + r);
                    for (int c = 0; c < 2; ++c)
                    {
                        ImGui::TableNextColumn();
                        const int ply = r * 2 + c - offset;
                        if (ply < 0 || ply >= static_cast<int>(ui.san_moves.size()))
                            continue;
                        const bool last = ply == static_cast<int>(ui.san_moves.size()) - 1;
                        if (last)
                            ImGui::TextColored(kUiGreen, "%s", ui.san_moves[static_cast<size_t>(ply)].c_str());
                        else
                            ImGui::TextUnformatted(ui.san_moves[static_cast<size_t>(ply)].c_str());
                    }
                }
                if (ui.san_moves.size() != last_move_count)
                {
                    last_move_count = ui.san_moves.size();
                    ImGui::SetScrollHereY(1.0f); // follow the newest move
                }
                ImGui::EndTable();
            }
        }

        void tab_engine(UiState &ui)
        {
            field_label("Engine file");
            const ImGuiStyle &st = ImGui::GetStyle();
            const float b1 = ImGui::CalcTextSize("...").x + st.FramePadding.x * 2;
            const float b2 = ImGui::CalcTextSize("Auto").x + st.FramePadding.x * 2;
            ImGui::SetNextItemWidth(-(b1 + b2 + st.ItemSpacing.x * 2));
            if (ImGui::InputText("##engine", ui.engine_path, sizeof(ui.engine_path)))
                ui.engine_auto_found = false;
            ImGui::SameLine();
            if (ImGui::Button("..."))
            {
                if (browse_for_engine(ui.engine_path, sizeof(ui.engine_path), hwnd))
                    ui.engine_auto_found = false;
            }
            ImGui::SetItemTooltip("Choose an engine file");
            ImGui::SameLine();
            if (ImGui::Button("Auto"))
                ui.req_engine_find = true;
            ImGui::SetItemTooltip("Look for Stockfish next to this program, in its subfolders and in PATH");
            if (ui.engine_auto_found)
                ImGui::TextColored(kUiGreen, "Found automatically: %s", file_name_of(ui.engine_path));

            ImGui::Spacing();
            field_label("Strength");
            const char *modes[] = {"Skill Level (from Elo)", "Fixed search depth", "UCI_Elo (Stockfish)"};
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::Combo("##mode", &ui.strength_mode, modes, 3);
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ui.strength_mode == 1)
            {
                ImGui::SliderInt("##depth", &ui.depth, 1, 28, "Depth %d");
            }
            else
            {
                ImGui::SliderInt("##elo", &ui.elo, 800, 2850, "%d Elo");
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::SliderInt("##movetime", &ui.movetime_ms, 50, 3000, "Think time %d ms");
            }

            ImGui::Spacing();
            field_label("Resources");
            const float half = (ImGui::GetContentRegionAvail().x - st.ItemSpacing.x) * 0.5f;
            ImGui::SetNextItemWidth(half);
            ImGui::SliderInt("##threads", &ui.threads, 1, 16, "%d threads");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::SliderInt("##hash", &ui.hash_mb, 16, 1024, "Hash %d MB", ImGuiSliderFlags_Logarithmic);

            ImGui::Spacing();
            const float w3 = (ImGui::GetContentRegionAvail().x - st.ItemSpacing.x * 2) / 3.0f;
            const ImVec2 btn{w3, ImGui::GetFrameHeight() * 1.3f};
            if (!ui.engine_running)
            {
                if (colored_button("Start engine", kUiGreen, btn))
                    ui.req_engine_start = true;
            }
            else
            {
                if (colored_button("Stop engine", kUiRed, btn))
                    ui.req_engine_stop = true;
                ImGui::SameLine();
                if (ImGui::Button("Apply options", btn))
                    ui.req_engine_apply = true;
                ImGui::SameLine();
                if (ImGui::Button(ui.analysis_paused ? "Resume analysis" : "Pause analysis", btn))
                    ui.analysis_paused = !ui.analysis_paused;
                ImGui::SetItemTooltip("Ctrl+Shift+P");
                ImGui::TextColored(kUiGreen, "Running: %s", ui.engine_name.empty() ? "UCI engine" : ui.engine_name.c_str());
            }
            if (ui.engine_crashed)
                ImGui::TextColored(kUiRed, "The engine stopped unexpectedly. Click \"Start engine\" to restart it.");
        }

        void tab_overlay(UiState &ui)
        {
            ImGui::Checkbox("Show overlay", &ui.overlay_visible);
            ImGui::SameLine();
            ImGui::TextColored(kTextDim, "(Ctrl+Shift+O)");
            ImGui::Checkbox("Show evaluation above the board", &ui.show_eval_badge);
            ImGui::Checkbox("Show alignment grid", &ui.show_board_grid);

            ImGui::Spacing();
            field_label("Arrows");
            swatch_checkbox("Best move", &ui.show_best_arrow, kUiGreen);
            swatch_checkbox("Second-best move", &ui.show_second_arrow, kUiBlue);
            swatch_checkbox("Opponent's threat", &ui.show_threat_arrow, kUiRed);

            ImGui::Spacing();
            field_label("Opacity");
            ImGui::SetNextItemWidth(-FLT_MIN);
            int pct = static_cast<int>(std::lround(ui.overlay_opacity * 100.0f));
            if (ImGui::SliderInt("##opacity", &pct, 15, 100, "%d %%"))
                ui.overlay_opacity = pct / 100.0f;
        }

        void tab_app(UiState &ui)
        {
            ImGui::Checkbox("Keep this window on top", &ui.always_on_top);
            ImGui::Checkbox("Resume the last captured window on launch", &ui.resume_capture);

            ImGui::Spacing();
            field_label("Settings");
            ImGui::TextColored(kTextDim, "Saved automatically when you close the program.");
            const float w3 = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2) / 3.0f;
            if (ImGui::Button("Save now", {w3, 0}))
                ui.req_save_settings = true;
            ImGui::SameLine();
            if (ImGui::Button("Reset to defaults", {w3, 0}))
                ImGui::OpenPopup("Reset settings?");
            ImGui::SameLine();
            if (ImGui::Button("Open folder", {w3, 0}))
                ui.req_open_app_folder = true;

            if (ImGui::BeginPopupModal("Reset settings?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
            {
                ImGui::TextUnformatted("Reset all settings to their defaults?");
                if (colored_button("Reset", kUiRed, {120 * ImGui::GetStyle().FontScaleDpi, 0}))
                {
                    ui.req_reset_settings = true;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (ImGui::Button("Cancel", {120 * ImGui::GetStyle().FontScaleDpi, 0}))
                    ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }

            ImGui::Spacing();
            field_label("Keyboard shortcuts (global)");
            if (ImGui::BeginTable("##keys", 2, ImGuiTableFlags_SizingFixedFit))
            {
                const char *keys[][2] = {{"Ctrl+Shift+O", "Show / hide overlay"},
                                         {"Ctrl+Shift+P", "Pause / resume analysis"},
                                         {"Ctrl+Shift+R", "New game"},
                                         {"Ctrl+Shift+Q", "Quit"}};
                for (const auto &k : keys)
                {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(k[0]);
                    ImGui::TableNextColumn();
                    ImGui::TextColored(kTextDim, "%s", k[1]);
                }
                ImGui::EndTable();
            }
            if (!ui.hotkeys_ok)
                ImGui::TextColored(kUiAmber, "Some shortcuts are already used by another program.");

            ImGui::Spacing();
            ImGui::TextColored(kTextDim, "Read-only: Chess Overlay only looks at the screen and never\n"
                                         "clicks or types into other programs.");
        }

        void draw_ui(UiState &ui)
        {
            const ImGuiViewport *vp = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(vp->WorkPos);
            ImGui::SetNextWindowSize(vp->WorkSize);
            ImGui::Begin("##root", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoBringToFrontOnFocus);

            draw_header(ui);
            ImGui::Spacing();
            draw_eval_card(ui);
            ImGui::Spacing();

            const ImGuiStyle &st = ImGui::GetStyle();
            const float footer_h = ImGui::GetTextLineHeightWithSpacing() * 2 + st.ItemSpacing.y * 2 + st.WindowPadding.y;
            ImGui::BeginChild("##body", {0, -footer_h}, ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
            if (ImGui::BeginTabBar("##tabs", ImGuiTabBarFlags_FittingPolicyShrink))
            {
                auto panel = [&](const char *name, auto &&fn) {
                    if (ImGui::BeginTabItem(name))
                    {
                        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {14 * st.FontScaleDpi, 12 * st.FontScaleDpi});
                        ImGui::BeginChild("##panel", {0, 0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
                        ImGui::PopStyleVar();
                        fn();
                        ImGui::EndChild();
                        ImGui::EndTabItem();
                    }
                };
                panel("Capture", [&] { tab_capture(ui); });
                panel("Board", [&] { tab_board(ui); });
                char moves_label[48];
                std::snprintf(moves_label, sizeof(moves_label), "Moves (%zu)###moves", ui.san_moves.size());
                panel(moves_label, [&] { tab_moves(ui); });
                panel("Engine", [&] { tab_engine(ui); });
                panel("Overlay", [&] { tab_overlay(ui); });
                panel("App", [&] { tab_app(ui); });
                ImGui::EndTabBar();
            }
            ImGui::EndChild();

            // Footer: status line
            ImGui::Separator();
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(kTextDim, "%s", ui.status.c_str());
            ImGui::PopTextWrapPos();
            ImGui::End();
        }
    };

    SettingsWindow::SettingsWindow() : impl_(std::make_unique<Impl>()) {}

    SettingsWindow::~SettingsWindow()
    {
        if (impl_->imgui_ready)
        {
            ImGui_ImplDX11_Shutdown();
            ImGui_ImplWin32_Shutdown();
            ImGui::DestroyContext();
        }
        if (impl_->hwnd && IsWindow(impl_->hwnd))
            DestroyWindow(impl_->hwnd);
    }

    bool SettingsWindow::create(HINSTANCE instance)
    {
        auto &d = *impl_;
        WNDCLASSEXW wc{sizeof(wc)};
        wc.style = CS_CLASSDC;
        wc.lpfnWndProc = &Impl::wndproc;
        wc.hInstance = instance;
        wc.lpszClassName = kClassName;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
        if (!wc.hIcon)
            wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        wc.hbrBackground = CreateSolidBrush(RGB(17, 19, 23));
        RegisterClassExW(&wc);

        const float scale = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY));
        d.hwnd = CreateWindowExW(0, kClassName, L"Chess Overlay", WS_OVERLAPPEDWINDOW, 80, 80,
                                 static_cast<int>(560 * scale), static_cast<int>(700 * scale), nullptr, nullptr,
                                 instance, &d);
        if (!d.hwnd || !d.create_device())
        {
            d.err = L"Could not create the settings window (Direct3D 11 initialisation failed).";
            return false;
        }

        // Dark title bar + rounded corners (Windows 11; ignored on older systems).
        const BOOL dark = TRUE;
        DwmSetWindowAttribute(d.hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
        const COLORREF caption = RGB(17, 19, 23);
        DwmSetWindowAttribute(d.hwnd, 35 /*DWMWA_CAPTION_COLOR*/, &caption, sizeof(caption));

        ShowWindow(d.hwnd, SW_SHOWDEFAULT);
        UpdateWindow(d.hwnd);
        d.alive = true;

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO &io = ImGui::GetIO();
        io.IniFilename = nullptr;
        apply_theme(scale);

        ImFont *regular = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 17.0f);
        if (!regular)
            io.Fonts->AddFontDefault();
        d.font_bold = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\seguisb.ttf", 17.0f);
        if (!d.font_bold)
            d.font_bold = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeuib.ttf", 17.0f);
        ImGui::GetStyle().FontSizeBase = 17.0f;

        ImGui_ImplWin32_Init(d.hwnd);
        ImGui_ImplDX11_Init(d.device.get(), d.ctx.get());
        d.imgui_ready = true;
        return true;
    }

    bool SettingsWindow::alive() const { return impl_->alive; }
    HWND SettingsWindow::hwnd() const { return impl_->hwnd; }
    std::wstring SettingsWindow::error() const { return impl_->err; }

    void SettingsWindow::render(UiState &ui)
    {
        auto &d = *impl_;
        if (!d.alive || !d.imgui_ready)
            return;
        if (d.resize_w && d.resize_h)
        {
            d.rtv = nullptr;
            d.swap->ResizeBuffers(0, d.resize_w, d.resize_h, DXGI_FORMAT_UNKNOWN, 0);
            d.resize_w = d.resize_h = 0;
            d.create_rtv();
        }
        if (ui.always_on_top != d.applied_topmost)
        {
            d.applied_topmost = ui.always_on_top;
            SetWindowPos(d.hwnd, ui.always_on_top ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        d.draw_ui(ui);
        ImGui::Render();

        const float clear[4] = {kBg.x, kBg.y, kBg.z, 1.0f};
        ID3D11RenderTargetView *rtv = d.rtv.get();
        d.ctx->OMSetRenderTargets(1, &rtv, nullptr);
        d.ctx->ClearRenderTargetView(rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        if (d.swap->Present(1, 0) == DXGI_STATUS_OCCLUDED)
            Sleep(10); // minimized: don't spin
    }

} // namespace co
