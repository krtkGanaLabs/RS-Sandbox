#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#  define NOMINMAX
#endif

#include <windows.h>
#include <d3d11.h>
#include <pybind11/embed.h>
#include <filesystem>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

#include "RedSquirrelBridge.h"
#include "GUI_RedSquirrelFonts.h"
#include "GUI_RedSquirrelMainWindow.h"
#include "CairnStyle.h"

static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static IDXGISwapChain* g_swap = nullptr;
static ID3D11RenderTargetView* g_rtv = nullptr;
static UINT g_w = 0, g_h = 0;

static void MakeRT() {
    ID3D11Texture2D* bb = nullptr;
    g_swap->GetBuffer(0, IID_PPV_ARGS(&bb));
    if (bb) { g_dev->CreateRenderTargetView(bb, nullptr, &g_rtv); bb->Release(); }
}
static void KillRT() { if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; } }
static bool MakeD3D(HWND h) {
    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 2; sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.OutputWindow = h;
    sd.SampleDesc.Count = 1; sd.Windowed = TRUE; sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    D3D_FEATURE_LEVEL fl;
    const D3D_FEATURE_LEVEL lv[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    return D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, lv, 2,
                                         D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &fl, &g_ctx) == S_OK;
}
static void KillD3D() { KillRT(); if (g_swap) g_swap->Release(); if (g_ctx) g_ctx->Release(); if (g_dev) g_dev->Release(); }

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);
static LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam)) return true;
    if (msg == WM_SIZE && wParam != SIZE_MINIMIZED) { g_w = LOWORD(lParam); g_h = HIWORD(lParam); return 0; }
    if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

static void AddPythonPath() {
    try {
        // REDSQUIRREL_SRC overrides the source tree CMake points at.
        wchar_t custom[1024] = {};
        const DWORD length = ::GetEnvironmentVariableW(L"REDSQUIRREL_SRC", custom, 1024);
        const std::filesystem::path src = (length > 0 && length < 1024) ? std::filesystem::path(custom)
                                                                        : std::filesystem::path(REDSQUIRREL_PYTHON_SRC);
        pybind11::module_::import("sys").attr("path").attr("insert")(0, src.string());
    } catch (...) {
    }
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    pybind11::scoped_interpreter py;
    AddPythonPath();
    WNDCLASSEXW wc = {sizeof(wc), CS_CLASSDC, WndProc, 0, 0, hInst, nullptr, nullptr, nullptr, nullptr, L"CairnStub", nullptr};
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"Host stub (APACE-like)", WS_OVERLAPPEDWINDOW, 100, 100, 1400, 900, nullptr, nullptr, hInst, nullptr);
    if (!MakeD3D(hwnd)) return 1;
    MakeRT(); ShowWindow(hwnd, SW_SHOWDEFAULT); UpdateWindow(hwnd);
    IMGUI_CHECKVERSION(); ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO(); io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    const redsquirrel::RedSquirrelFonts fonts = redsquirrel::LoadRedSquirrelFonts(io, 16.0f, 15.0f); ImGui::StyleColorsLight();
    ImGui_ImplWin32_Init(hwnd); ImGui_ImplDX11_Init(g_dev, g_ctx);
    // Acts like APACE: the host owns the menu bar and dockspace, RedSquirrel adds its menu and windows.
    redsquirrel::RedSquirrelBridge bridge; redsquirrel::GUI_RedSquirrelMainWindow app(bridge);
    app.Start(); app.SetCodeFont(fonts.mono);
    bool done = false;
    while (!done) {
        MSG msg; while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); if (msg.message == WM_QUIT) done = true; }
        if (done) break;
        if (g_w && g_h) { KillRT(); g_swap->ResizeBuffers(0, g_w, g_h, DXGI_FORMAT_UNKNOWN, 0); g_w = g_h = 0; MakeRT(); }
        ImGui_ImplDX11_NewFrame(); ImGui_ImplWin32_NewFrame(); ImGui::NewFrame();
        if (ImGui::BeginMainMenuBar()) {
            if (ImGui::BeginMenu("File")) { if (ImGui::MenuItem("Exit")) done = true; ImGui::EndMenu(); }
            if (ImGui::BeginMenu("RedSquirrel")) { app.DrawMenuContents(); ImGui::EndMenu(); }
            ImGui::EndMainMenuBar();
        }
        ImGui::DockSpaceOverViewport();
        app.DrawWindows();
        ImGui::Render();
        const ImVec4 c = ImGui::GetStyle().Colors[ImGuiCol_WindowBg]; const float cc[4] = {c.x, c.y, c.z, 1.0f};
        g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr); g_ctx->ClearRenderTargetView(g_rtv, cc);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_swap->Present(1, 0);
    }
    ImGui_ImplDX11_Shutdown(); ImGui_ImplWin32_Shutdown(); ImGui::DestroyContext();
    KillD3D(); DestroyWindow(hwnd); UnregisterClassW(wc.lpszClassName, hInst); return 0;
}
