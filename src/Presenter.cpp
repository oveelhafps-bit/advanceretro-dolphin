// Copyright 2026 AdvanceRetro
// SPDX-License-Identifier: GPL-3.0-or-later

// Leva a imagem do OpenGL para a janela (veja AdvanceRetro.h). A ideia de passar pelo Direct3D com WGL_NV_DX_interop2 é a do xemu
// (GPL-2.0-or-later, ui/xui/win32-dxgi-present.cc). Escrito com ajuda de IA (AI-assisted).

#include "AdvanceRetro.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <SDL_syswm.h>
#include <glad/glad.h>

#ifdef _WIN32
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_5.h>
#endif

namespace AdvanceRetro {
namespace {

// o jeito comum: direto na janela
class DirectPresenter final : public Presenter {
public:
    explicit DirectPresenter(SDL_Window* window_) : window{window_} {}
    void Begin(int, int) override {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    }
    void End(bool vsync) override {
        if (vsync != last_vsync) {
            SDL_GL_SetSwapInterval(vsync ? 1 : 0);
            last_vsync = vsync;
        }
        SDL_GL_SwapWindow(window);
    }

private:
    SDL_Window* window;
    bool last_vsync = false;
};

#ifdef _WIN32
template <typename T>
void Release(T*& object) {
    if (object) {
        object->Release();
        object = nullptr;
    }
}

// a imagem passa para uma textura do Direct3D (dividida com o OpenGL dentro da placa; se ela não aceitar, copiada) e daí para a janela
class DxgiPresenter final : public Presenter {
public:
    ~DxgiPresenter() override {
        FreeImage();
        if (gl_device) {
            CloseDevice(gl_device);
        }
        Release(chain);
        Release(context);
        Release(device);
    }

    bool Open(HWND window) {
        IDXGIFactory2* factory = nullptr;
        if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory)))) {
            return false;
        }
        // a placa tem de ser a mesma do OpenGL: tenta todas até uma aceitar dividir a imagem; sem nenhuma, fica a primeira, com cópia
        const bool share = LoadInterop();
        for (UINT i = 0; share && !gl_device; i++) {
            IDXGIAdapter1* adapter = nullptr;
            if (factory->EnumAdapters1(i, &adapter) == DXGI_ERROR_NOT_FOUND) {
                break;
            }
            if (OpenDevice(adapter)) {
                gl_device = OpenGlDevice(device);
                if (gl_device && !(TryImage(64, 64) && interop)) {
                    FreeImage();
                    CloseDevice(gl_device);
                    gl_device = nullptr;
                }
                if (!gl_device) {
                    Release(context);
                    Release(device);
                }
            }
            Release(adapter);
        }
        if (!device && !OpenDevice(nullptr)) {
            Release(factory);
            return false;
        }
        IDXGIFactory5* newer = nullptr;
        BOOL allow = FALSE;
        if (SUCCEEDED(factory->QueryInterface(__uuidof(IDXGIFactory5), reinterpret_cast<void**>(&newer)))) {
            newer->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow, sizeof(allow));
            Release(newer);
        }
        tearing = allow != FALSE;
        DXGI_SWAP_CHAIN_DESC1 d{};
        d.Width = d.Height = 64;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.BufferCount = 2;
        d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        d.Flags = tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
        if (FAILED(factory->CreateSwapChainForHwnd(device, window, &d, nullptr, nullptr, &chain))) {
            d.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
            d.Flags = 0;
            tearing = false;
            factory->CreateSwapChainForHwnd(device, window, &d, nullptr, nullptr, &chain);
        }
        if (chain) {
            factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        }
        Release(factory);
        std::fprintf(stderr, "AdvanceRetro: imagem pelo Direct3D (%s)\n", gl_device ? "direto na placa" : "com copia");
        return chain != nullptr;
    }

    void Begin(int w, int h) override {
        w = std::max(w, 1);
        h = std::max(h, 1);
        if (w != width || h != height || !draw_fbo) {
            FreeImage();
            context->ClearState();
            context->Flush();
            if (FAILED(chain->ResizeBuffers(0, static_cast<UINT>(w), static_cast<UINT>(h), DXGI_FORMAT_UNKNOWN,
                                            tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0))) {
                std::fprintf(stderr, "AdvanceRetro: a janela nao mudou de tamanho no Direct3D\n");
            }
            TryImage(w, h);
        }
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, draw_fbo);
    }

    void End(bool vsync) override {
        if (!draw_fbo || !texture) {
            return;
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, draw_fbo);
        if (interop && LockObjects(gl_device, 1, &gl_object)) {
            // no Direct3D a primeira linha é a de cima
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, share_fbo);
            glBlitFramebuffer(0, 0, width, height, 0, height, width, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            UnlockObjects(gl_device, 1, &gl_object);
        } else {
            pixels.resize(static_cast<std::size_t>(width) * height);
            glPixelStorei(GL_PACK_ALIGNMENT, 4);
            glReadPixels(0, 0, width, height, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, pixels.data());
            for (int y = 0; y < height / 2; y++) {
                std::swap_ranges(pixels.begin() + static_cast<std::ptrdiff_t>(y) * width, pixels.begin() + static_cast<std::ptrdiff_t>(y + 1) * width,
                                 pixels.begin() + static_cast<std::ptrdiff_t>(height - 1 - y) * width);
            }
            context->UpdateSubresource(texture, 0, nullptr, pixels.data(), static_cast<UINT>(width) * 4, 0);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        ID3D11Texture2D* back = nullptr;
        if (SUCCEEDED(chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back)))) {
            context->CopyResource(back, texture);
            Release(back);
        }
        chain->Present(vsync ? 1 : 0, !vsync && tearing ? DXGI_PRESENT_ALLOW_TEARING : 0);
    }

private:
    bool OpenDevice(IDXGIAdapter1* adapter) {
        return SUCCEEDED(D3D11CreateDevice(adapter, adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                           nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context)) ||
               (!adapter && SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                                        D3D11_SDK_VERSION, &device, nullptr, &context)));
    }

    bool LoadInterop() {
        const char* const env = std::getenv("AR_3DS_COPIA"); // só para testes: 1 obriga a cópia
        const auto load = [](auto& function, const char* name) {
            function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(SDL_GL_GetProcAddress(name));
            return function != nullptr;
        };
        return !(env && *env == '1') && load(OpenGlDevice, "wglDXOpenDeviceNV") && load(CloseDevice, "wglDXCloseDeviceNV") &&
               load(RegisterObject, "wglDXRegisterObjectNV") && load(UnregisterObject, "wglDXUnregisterObjectNV") &&
               load(LockObjects, "wglDXLockObjectsNV") && load(UnlockObjects, "wglDXUnlockObjectsNV");
    }

    static bool Complete(GLuint& fbo, GLuint image) {
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image, 0);
        const bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return ok;
    }

    bool TryImage(int w, int h) {
        width = w;
        height = h;
        glGenTextures(1, &draw_texture);
        glBindTexture(GL_TEXTURE_2D, draw_texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindTexture(GL_TEXTURE_2D, 0);
        D3D11_TEXTURE2D_DESC d{};
        d.Width = static_cast<UINT>(w);
        d.Height = static_cast<UINT>(h);
        d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (!Complete(draw_fbo, draw_texture) || FAILED(device->CreateTexture2D(&d, nullptr, &texture))) {
            return false;
        }
        if (!gl_device) {
            return true;
        }
        glGenTextures(1, &share_texture);
        gl_object = RegisterObject(gl_device, texture, share_texture, GL_TEXTURE_2D, 0x0001 /* WGL_ACCESS_READ_WRITE_NV */);
        // a NVIDIA só aceita usar a textura dividida enquanto ela está travada
        if (gl_object && LockObjects(gl_device, 1, &gl_object)) {
            interop = Complete(share_fbo, share_texture);
            UnlockObjects(gl_device, 1, &gl_object);
        }
        return true;
    }

    void FreeImage() {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        for (GLuint* fbo : {&draw_fbo, &share_fbo}) {
            if (*fbo) {
                glDeleteFramebuffers(1, fbo);
            }
            *fbo = 0;
        }
        if (gl_object) {
            UnregisterObject(gl_device, gl_object);
        }
        gl_object = nullptr;
        for (GLuint* image : {&draw_texture, &share_texture}) {
            if (*image) {
                glDeleteTextures(1, image);
            }
            *image = 0;
        }
        Release(texture);
        interop = false;
    }

    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGISwapChain1* chain = nullptr;
    ID3D11Texture2D* texture = nullptr;
    HANDLE gl_device = nullptr, gl_object = nullptr;
    GLuint draw_texture = 0, draw_fbo = 0, share_texture = 0, share_fbo = 0;
    int width = 0, height = 0;
    bool interop = false, tearing = false;
    std::vector<std::uint32_t> pixels;
    HANDLE(WINAPI* OpenGlDevice)(void*) = nullptr;
    BOOL(WINAPI* CloseDevice)(HANDLE) = nullptr;
    HANDLE(WINAPI* RegisterObject)(HANDLE, void*, GLuint, GLenum, GLenum) = nullptr;
    BOOL(WINAPI* UnregisterObject)(HANDLE, HANDLE) = nullptr;
    BOOL(WINAPI* LockObjects)(HANDLE, GLint, HANDLE*) = nullptr;
    BOOL(WINAPI* UnlockObjects)(HANDLE, GLint, HANDLE*) = nullptr;
};
#endif

} // namespace

std::unique_ptr<Presenter> CreatePresenter(SDL_Window* window) {
#ifdef _WIN32
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    const char* const env = std::getenv("AR_3DS_DIRETO"); // só para testes: 1 usa a troca de imagem do OpenGL
    if (!(env && *env == '1') && SDL_GetWindowWMInfo(window, &info)) {
        auto dxgi = std::make_unique<DxgiPresenter>();
        if (dxgi->Open(info.info.win.window)) {
            return dxgi;
        }
        std::fprintf(stderr, "AdvanceRetro: sem o Direct3D; a imagem vai direto\n");
    }
#endif
    return std::make_unique<DirectPresenter>(window);
}

} // namespace AdvanceRetro
