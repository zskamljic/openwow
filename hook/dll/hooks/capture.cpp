// Frame capture: saves the original client's back buffer on request, so agents can see
// the game (desktop screenshots are impossible on the GNOME/Wayland dev machine).
//
// A request is the file `ow-capture.req` in the working directory (the overlay dir); its
// content is the output path (binary PPM). It is consumed on the next IDirect3DDevice9::
// Present, which is detoured through the vtable of a throwaway device: all D3D9 devices
// share one vtable per implementation (here DXVK or wined3d), so the address is stable.
// tools/orig-capture.sh writes the request and waits for the image.

#include "hooks.hpp"
#include "log.hpp"

#include <d3d9.h>
#include <windows.h>

#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace owhook {
namespace {

constexpr const char* kRequestFile = "ow-capture.req";
constexpr int kPresentIndex = 17; // IDirect3DDevice9 vtable slot of Present

template <typename T> struct ComRelease {
    void operator()(T* p) const {
        if (p) p->Release();
    }
};
template <typename T> using ComPtr = std::unique_ptr<T, ComRelease<T>>;

struct WindowDestroyer {
    void operator()(HWND h) const { DestroyWindow(h); }
};

using PresentFn = HRESULT(WINAPI*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
PresentFn s_present = nullptr;
DWORD s_lastPoll = 0;

bool saveBackBuffer(IDirect3DDevice9* device, const std::string& path) {
    IDirect3DSurface9* raw = nullptr;
    if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &raw))) return false;
    ComPtr<IDirect3DSurface9> backBuffer(raw);
    D3DSURFACE_DESC desc{};
    backBuffer->GetDesc(&desc);
    if (desc.Format != D3DFMT_X8R8G8B8 && desc.Format != D3DFMT_A8R8G8B8) {
        log::print("capture: unsupported back buffer format {}", static_cast<int>(desc.Format));
        return false;
    }

    // Multisampled back buffers must be resolved before they can be read back.
    ComPtr<IDirect3DSurface9> resolved;
    IDirect3DSurface9* source = backBuffer.get();
    if (desc.MultiSampleType != D3DMULTISAMPLE_NONE) {
        if (FAILED(device->CreateRenderTarget(desc.Width, desc.Height, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &raw,
                                              nullptr)))
            return false;
        resolved.reset(raw);
        if (FAILED(device->StretchRect(backBuffer.get(), nullptr, resolved.get(), nullptr, D3DTEXF_NONE))) return false;
        source = resolved.get();
    }

    if (FAILED(device->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &raw,
                                                   nullptr)))
        return false;
    ComPtr<IDirect3DSurface9> sysmem(raw);
    if (FAILED(device->GetRenderTargetData(source, sysmem.get()))) return false;

    D3DLOCKED_RECT locked{};
    if (FAILED(sysmem->LockRect(&locked, nullptr, D3DLOCK_READONLY))) return false;
    std::ofstream out(path, std::ios::binary);
    out << "P6\n" << desc.Width << " " << desc.Height << "\n255\n";
    std::vector<char> row(desc.Width * 3);
    for (UINT y = 0; y < desc.Height; ++y) {
        const auto* src = static_cast<const std::uint8_t*>(locked.pBits) + y * locked.Pitch;
        for (UINT x = 0; x < desc.Width; ++x) { // BGRA → RGB
            row[x * 3 + 0] = static_cast<char>(src[x * 4 + 2]);
            row[x * 3 + 1] = static_cast<char>(src[x * 4 + 1]);
            row[x * 3 + 2] = static_cast<char>(src[x * 4 + 0]);
        }
        out.write(row.data(), static_cast<std::streamsize>(row.size()));
    }
    sysmem->UnlockRect();
    log::print("capture: {}x{} frame written to {}", desc.Width, desc.Height, path);
    return true;
}

HRESULT WINAPI present(IDirect3DDevice9* device, const RECT* src, const RECT* dst, HWND window, const RGNDATA* dirty) {
    const DWORD now = GetTickCount();
    if (now - s_lastPoll >= 100) {
        s_lastPoll = now;
        std::ifstream req(kRequestFile);
        if (req) {
            std::string path((std::istreambuf_iterator<char>(req)), std::istreambuf_iterator<char>());
            req.close();
            while (!path.empty() && (path.back() == '\n' || path.back() == '\r')) path.pop_back();
            if (path.empty()) path = "capture.ppm";
            if (!saveBackBuffer(device, path)) log::print("capture: failed to save {}", path);
            std::remove(kRequestFile);
        }
    }
    return s_present(device, src, dst, window, dirty);
}

} // namespace

bool installCaptureHooks() {
    std::remove(kRequestFile);
    HMODULE d3d9 = LoadLibraryW(L"d3d9.dll"); // imported by Wow.exe anyway; stays loaded
    auto create =
        reinterpret_cast<IDirect3D9*(WINAPI*)(UINT)>(reinterpret_cast<void*>(GetProcAddress(d3d9, "Direct3DCreate9")));
    if (!create) {
        log::print("capture: Direct3DCreate9 not found");
        return false;
    }
    ComPtr<IDirect3D9> d3d(create(D3D_SDK_VERSION));
    if (!d3d) return false;

    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"openwow-hook-dummy";
    RegisterClassW(&wc);
    std::unique_ptr<std::remove_pointer_t<HWND>, WindowDestroyer> window(CreateWindowW(
        wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr));

    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = window.get();
    pp.BackBufferFormat = D3DFMT_UNKNOWN;
    IDirect3DDevice9* raw = nullptr;
    if (FAILED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window.get(),
                                 D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_DISABLE_DRIVER_MANAGEMENT, &pp,
                                 &raw))) {
        log::print("capture: dummy device creation failed");
        return false;
    }
    ComPtr<IDirect3DDevice9> device(raw);
    void* presentAddr = (*reinterpret_cast<void***>(device.get()))[kPresentIndex];
    return hooks::attachRaw("IDirect3DDevice9::Present", presentAddr, reinterpret_cast<void*>(&present),
                            reinterpret_cast<void**>(&s_present));
}

} // namespace owhook
