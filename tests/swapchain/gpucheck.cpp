// SPDX-License-Identifier: GPL-3.0-or-later
// hk-gpucheck: the picture handed over on the GPU (runtime/host/gpupicture.h, hiraku-pc --gpu-picture)
// tried without a game, step by step, on this PC's graphics card: what the 64-bit PC loader does
// (runtime/pc64/display.c: a Direct3D 9Ex device, a shared render-target texture, a picture copied into
// it with StretchRect, an event query waited for) and what the window does (runtime/host/swapchain.cpp:
// the texture opened on a Direct3D 11 device, given to OpenGL through WGL_NV_DX_interop2 and copied
// into an OpenGL texture). The picture is four coloured quarters (top left red, top right green,
// bottom left blue, bottom right white), so a picture upside down, mirrored or with red and blue
// swapped shows in the numbers. Each step says PASS or FAIL; the same lines go to hk-gpucheck.txt
// beside the program. A machine without a real graphics card (a virtual machine's basic adapter) may
// fail steps that a real card passes.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d9.h>
#include <d3d11.h>
#include <GL/gl.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

FILE *g_out = nullptr;
int g_fails = 0;

void say(const char *fmt, ...) {
    char b[1024];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    fputs(b, stdout);
    fputs("\n", stdout);
    fflush(stdout);
    if (g_out) fprintf(g_out, "%s\r\n", b), fflush(g_out);
}
bool step(bool ok, const char *what, HRESULT hr = S_OK) {
    if (!ok) g_fails++;
    if (hr != S_OK) say("%s %s (0x%08lx)", ok ? "PASS" : "FAIL", what, (unsigned long)hr);
    else say("%s %s", ok ? "PASS" : "FAIL", what);
    return ok;
}

constexpr int W = 1920, H = 1080;
// the picture's colour at (x, y), 0x00RRGGBB
uint32_t expected(int x, int y) {
    const bool right = x >= W / 2, bottom = y >= H / 2;
    return !bottom ? (right ? 0x00ff00u : 0xff0000u) : (right ? 0xffffffu : 0x0000ffu);
}
const char *colour_name(uint32_t c) {
    switch (c & 0xffffff) {
    case 0xff0000: return "red";
    case 0x00ff00: return "green";
    case 0x0000ff: return "blue";
    case 0xffffff: return "white";
    case 0x000000: return "black";
    default: return "another colour";
    }
}
// the four quarters' middles and corners checked: 0 bad points = right; else what the picture looks like
struct Probe {
    int x, y;
};
const Probe PROBES[] = {{W / 4, H / 4}, {3 * W / 4, H / 4}, {W / 4, 3 * H / 4}, {3 * W / 4, 3 * H / 4}, {0, 0}, {W - 1, 0}, {0, H - 1}, {W - 1, H - 1}};
template <typename F> bool check_picture(const char *what, F at) {
    int bad = 0;
    for (const Probe &p : PROBES)
        if ((at(p.x, p.y) & 0xffffff) != expected(p.x, p.y)) bad++;
    const uint32_t tl = at(W / 4, H / 4) & 0xffffff, tr = at(3 * W / 4, H / 4) & 0xffffff, bl = at(W / 4, 3 * H / 4) & 0xffffff;
    char b[300];
    if (!bad) snprintf(b, sizeof b, "%s: the picture is right (top left red, top right green, bottom left blue)", what);
    else {
        const char *why = tl == 0x0000ff && bl == 0xff0000 ? "UPSIDE DOWN"
                          : tl == 0x00ff00 && tr == 0xff0000 ? "MIRRORED"
                          : tl == 0x0000ff && tr == 0x00ff00 ? "RED AND BLUE SWAPPED"
                                                             : "WRONG";
        snprintf(b, sizeof b, "%s: the picture is %s (top left %s %06x, top right %s %06x, bottom left %s %06x)", what, why, colour_name(tl),
                 (unsigned)tl, colour_name(tr), (unsigned)tr, colour_name(bl), (unsigned)bl);
    }
    return step(bad == 0, b);
}

// WGL_NV_DX_interop2 and the OpenGL 3.0 calls the window uses
using ExtensionsFn = const char *(WINAPI *)(HDC);
using OpenDeviceFn = HANDLE(WINAPI *)(void *);
using CloseDeviceFn = BOOL(WINAPI *)(HANDLE);
using RegisterFn = HANDLE(WINAPI *)(HANDLE, void *, GLuint, GLenum, GLenum);
using UnregisterFn = BOOL(WINAPI *)(HANDLE, HANDLE);
using LockFn = BOOL(WINAPI *)(HANDLE, GLint, HANDLE *);
using GenFramebuffersFn = void(APIENTRY *)(GLsizei, GLuint *);
using BindFramebufferFn = void(APIENTRY *)(GLenum, GLuint);
using FramebufferTexture2DFn = void(APIENTRY *)(GLenum, GLenum, GLenum, GLuint, GLint);
using CheckFramebufferStatusFn = GLenum(APIENTRY *)(GLenum);
using BlitFramebufferFn = void(APIENTRY *)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
constexpr GLenum READ_FRAMEBUFFER = 0x8CA8, DRAW_FRAMEBUFFER = 0x8CA9, COLOR_ATTACHMENT0 = 0x8CE0, FRAMEBUFFER_COMPLETE = 0x8CD5;
constexpr GLenum BGRA = 0x80E1, UNSIGNED_INT_8_8_8_8_REV = 0x8367;
template <typename F> bool wgl_get(F &f, const char *name) {
    f = reinterpret_cast<F>(wglGetProcAddress(name));
    return f != nullptr;
}

// One format's whole way: made, filled, copied as the loader copies, opened, read on the CPU and in OpenGL
void try_format(IDirect3DDevice9Ex *dev, D3DFORMAT fmt, const char *fname, HDC dc) {
    say("");
    say("--- shared texture %s (%dx%d)", fname, W, H);
    char b[200];
    HANDLE shared = nullptr;
    IDirect3DTexture9 *tex = nullptr;
    HRESULT hr = dev->CreateTexture(W, H, 1, D3DUSAGE_RENDERTARGET, fmt, D3DPOOL_DEFAULT, &tex, &shared);
    snprintf(b, sizeof b, "Direct3D 9Ex: a shared render-target texture (handle %p)", shared);
    if (!step(SUCCEEDED(hr) && shared, b, hr)) {
        if (tex) tex->Release();
        return;
    }
    IDirect3DSurface9 *dst = nullptr, *src = nullptr;
    tex->GetSurfaceLevel(0, &dst);
    // the game's back buffer stands in: an X8R8G8B8 render target filled with the quarters, then copied
    hr = dev->CreateRenderTarget(W, H, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &src, nullptr);
    if (step(SUCCEEDED(hr), "Direct3D 9Ex: a render target standing in for the game's back buffer", hr)) {
        bool filled = true;
        for (int q = 0; q < 4; q++) {
            const RECT r = {(q & 1) * W / 2, (q >> 1) * H / 2, (q & 1) * W / 2 + W / 2, (q >> 1) * H / 2 + H / 2};
            const uint32_t c = expected(r.left, r.top);
            filled = filled && SUCCEEDED(dev->ColorFill(src, &r, D3DCOLOR_XRGB((c >> 16) & 255, (c >> 8) & 255, c & 255)));
        }
        step(filled, "Direct3D 9Ex: the four quarters drawn (ColorFill)");
        hr = dev->StretchRect(src, nullptr, dst, nullptr, D3DTEXF_NONE);
        step(SUCCEEDED(hr), "Direct3D 9Ex: StretchRect from it to the shared texture (as the loader copies)", hr);
    }
    IDirect3DQuery9 *q = nullptr;
    hr = dev->CreateQuery(D3DQUERYTYPE_EVENT, &q);
    if (step(SUCCEEDED(hr), "Direct3D 9Ex: an event query", hr)) {
        q->Issue(D3DISSUE_END);
        const DWORD t0 = GetTickCount();
        LARGE_INTEGER f, a, z;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        while ((hr = q->GetData(nullptr, 0, D3DGETDATA_FLUSH)) == S_FALSE && GetTickCount() - t0 < 1000) SwitchToThread();
        QueryPerformanceCounter(&z);
        snprintf(b, sizeof b, "Direct3D 9Ex: the query says the copy is done (%.3f ms)", (double)(z.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart);
        step(hr == S_OK, b, hr);
        q->Release();
    }

    // the window's side: Direct3D 11 on the same card
    ID3D11Device *d11 = nullptr;
    ID3D11DeviceContext *ctx = nullptr;
    hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &d11,
                           nullptr, &ctx);
    if (!step(SUCCEEDED(hr), "Direct3D 11: a device", hr)) goto done9;
    {
        ID3D11Texture2D *t11 = nullptr;
        hr = d11->OpenSharedResource(shared, __uuidof(ID3D11Texture2D), (void **)&t11);
        if (!step(SUCCEEDED(hr) && t11, "Direct3D 11: OpenSharedResource of the loader's handle", hr)) goto done11;
        D3D11_TEXTURE2D_DESC d{};
        t11->GetDesc(&d);
        snprintf(b, sizeof b, "Direct3D 11: it is %ux%u, DXGI format %u (87 = B8G8R8A8, 88 = B8G8R8X8)", d.Width, d.Height, (unsigned)d.Format);
        step((int)d.Width == W && (int)d.Height == H, b);
        // read on the CPU through a staging copy
        D3D11_TEXTURE2D_DESC sd = d;
        sd.Usage = D3D11_USAGE_STAGING, sd.BindFlags = 0, sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ, sd.MiscFlags = 0;
        ID3D11Texture2D *stage = nullptr;
        hr = d11->CreateTexture2D(&sd, nullptr, &stage);
        if (step(SUCCEEDED(hr), "Direct3D 11: a staging texture", hr)) {
            ctx->CopyResource(stage, t11);
            D3D11_MAPPED_SUBRESOURCE m{};
            hr = ctx->Map(stage, 0, D3D11_MAP_READ, 0, &m);
            if (step(SUCCEEDED(hr), "Direct3D 11: the copy mapped", hr)) {
                check_picture("Direct3D 11 reads it", [&](int x, int y) {
                    return ((const uint32_t *)((const uint8_t *)m.pData + (size_t)y * m.RowPitch))[x];
                });
                ctx->Unmap(stage, 0);
            }
            stage->Release();
        }
        // OpenGL, as the window takes it
        ExtensionsFn extensions = nullptr;
        OpenDeviceFn open_dev = nullptr;
        CloseDeviceFn close_dev = nullptr;
        RegisterFn reg = nullptr;
        UnregisterFn unreg = nullptr;
        LockFn lock = nullptr, unlock = nullptr;
        GenFramebuffersFn gen_fb = nullptr;
        BindFramebufferFn bind_fb = nullptr;
        FramebufferTexture2DFn fb_tex = nullptr;
        CheckFramebufferStatusFn fb_status = nullptr;
        BlitFramebufferFn blit = nullptr;
        wgl_get(extensions, "wglGetExtensionsStringARB");
        const char *ext = extensions ? extensions(dc) : nullptr;
        if (!step(dc && ext && strstr(ext, "WGL_NV_DX_interop2"), "OpenGL: the driver has WGL_NV_DX_interop2")) goto done_t11;
        if (!step(wgl_get(open_dev, "wglDXOpenDeviceNV") && wgl_get(close_dev, "wglDXCloseDeviceNV") && wgl_get(reg, "wglDXRegisterObjectNV") &&
                      wgl_get(unreg, "wglDXUnregisterObjectNV") && wgl_get(lock, "wglDXLockObjectsNV") &&
                      wgl_get(unlock, "wglDXUnlockObjectsNV") && wgl_get(gen_fb, "glGenFramebuffers") && wgl_get(bind_fb, "glBindFramebuffer") &&
                      wgl_get(fb_tex, "glFramebufferTexture2D") && wgl_get(fb_status, "glCheckFramebufferStatus") &&
                      wgl_get(blit, "glBlitFramebuffer"),
                  "OpenGL: the calls the window uses"))
            goto done_t11;
        {
            HANDLE interop = open_dev(d11);
            if (!step(interop != nullptr, "OpenGL: wglDXOpenDeviceNV on the Direct3D 11 device")) goto done_t11;
            GLuint gtex = 0, out = 0, fb[2] = {0, 0};
            glGenTextures(1, &gtex);
            HANDLE obj = reg(interop, t11, gtex, GL_TEXTURE_2D, 0 /* WGL_ACCESS_READ_ONLY_NV */);
            snprintf(b, sizeof b, "OpenGL: the texture registered to read (wglDXRegisterObjectNV, error 0x%08lx)", obj ? 0ul : (unsigned long)GetLastError());
            if (step(obj != nullptr, b)) {
                // the window's own picture: an RGBA8 texture the picture's size, as picture.cpp makes it
                glGenTextures(1, &out);
                glBindTexture(GL_TEXTURE_2D, out);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, H, 0, BGRA, UNSIGNED_INT_8_8_8_8_REV, nullptr);
                gen_fb(2, fb);
                const BOOL locked = lock(interop, 1, &obj);
                step(locked, "OpenGL: the texture locked (wglDXLockObjectsNV)");
                bind_fb(READ_FRAMEBUFFER, fb[0]);
                fb_tex(READ_FRAMEBUFFER, COLOR_ATTACHMENT0, GL_TEXTURE_2D, gtex, 0);
                bind_fb(DRAW_FRAMEBUFFER, fb[1]);
                fb_tex(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT0, GL_TEXTURE_2D, out, 0);
                const GLenum rs = fb_status(READ_FRAMEBUFFER), ds = fb_status(DRAW_FRAMEBUFFER);
                snprintf(b, sizeof b, "OpenGL: framebuffers to copy with (read 0x%04x, draw 0x%04x)", (unsigned)rs, (unsigned)ds);
                if (step(rs == FRAMEBUFFER_COMPLETE && ds == FRAMEBUFFER_COMPLETE, b)) {
                    blit(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                    fb_tex(READ_FRAMEBUFFER, COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
                    fb_tex(DRAW_FRAMEBUFFER, COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
                    if (locked) unlock(interop, 1, &obj);
                    step(glGetError() == GL_NO_ERROR, "OpenGL: the copy (glBlitFramebuffer, row for row as the window copies)");
                    // read back as the window's pixels go up: its first row is the picture's top
                    std::string px((size_t)W * H * 4, '\0');
                    glBindTexture(GL_TEXTURE_2D, out);
                    glGetTexImage(GL_TEXTURE_2D, 0, BGRA, UNSIGNED_INT_8_8_8_8_REV, px.data());
                    check_picture("OpenGL's copy, its first row taken as the picture's top (as HIRAKU uploads pixels)", [&](int x, int y) {
                        return ((const uint32_t *)px.data())[(size_t)y * W + x];
                    });
                } else if (locked) {
                    unlock(interop, 1, &obj);
                }
                bind_fb(READ_FRAMEBUFFER, 0);
                bind_fb(DRAW_FRAMEBUFFER, 0);
                unreg(interop, obj);
            }
            close_dev(interop);
        }
    done_t11:
        t11->Release();
    }
done11:
    if (ctx) ctx->Release();
    if (d11) d11->Release();
done9:
    if (src) src->Release();
    if (dst) dst->Release();
    tex->Release();
}

}  // namespace

int main() {
    char path[MAX_PATH];
    const DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
    std::string dir(path, n);
    dir = dir.substr(0, dir.find_last_of("\\/") + 1);
    g_out = fopen((dir + "hk-gpucheck.txt").c_str(), "wb");
    const bool beside = g_out != nullptr;
    if (!g_out) g_out = fopen("hk-gpucheck.txt", "wb");
    say("hk-gpucheck: the picture handed over on the GPU (hiraku-pc --gpu-picture), tried without a game");
    say("");

    WNDCLASSA wc{};
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "hk-gpucheck";
    wc.style = CS_OWNDC;
    RegisterClassA(&wc);
    HWND win = CreateWindowA("hk-gpucheck", "hk-gpucheck", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
    step(win != nullptr, "a hidden window");
    // OpenGL's context on it (the window's side needs one current)
    HDC dc = win ? GetDC(win) : nullptr;
    HGLRC rc = nullptr;
    if (dc) {
        PIXELFORMATDESCRIPTOR pfd{};
        pfd.nSize = sizeof pfd, pfd.nVersion = 1, pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
        pfd.iPixelType = PFD_TYPE_RGBA, pfd.cColorBits = 32;
        const int pf = ChoosePixelFormat(dc, &pfd);
        if (pf && SetPixelFormat(dc, pf, &pfd)) rc = wglCreateContext(dc);
        if (rc) wglMakeCurrent(dc, rc);
    }
    char b[300];
    if (step(rc != nullptr, "OpenGL: a context")) {
        snprintf(b, sizeof b, "OpenGL: %s, %s, %s", (const char *)glGetString(GL_VENDOR), (const char *)glGetString(GL_RENDERER),
                 (const char *)glGetString(GL_VERSION));
        say("     %s", b);
    }

    IDirect3D9Ex *d3d = nullptr;
    HRESULT hr = Direct3DCreate9Ex(D3D_SDK_VERSION, &d3d);
    if (step(SUCCEEDED(hr) && d3d, "Direct3D 9Ex", hr)) {
        D3DADAPTER_IDENTIFIER9 id{};
        if (SUCCEEDED(d3d->GetAdapterIdentifier(D3DADAPTER_DEFAULT, 0, &id)))
            say("     the adapter: %s (driver %s, %u.%u.%u.%u)", id.Description, id.Driver, HIWORD(id.DriverVersion.HighPart),
                LOWORD(id.DriverVersion.HighPart), HIWORD(id.DriverVersion.LowPart), LOWORD(id.DriverVersion.LowPart));
        D3DPRESENT_PARAMETERS pp{};
        pp.Windowed = TRUE, pp.SwapEffect = D3DSWAPEFFECT_DISCARD, pp.hDeviceWindow = win, pp.BackBufferFormat = D3DFMT_X8R8G8B8;
        pp.BackBufferWidth = 64, pp.BackBufferHeight = 64;
        IDirect3DDevice9Ex *dev = nullptr;
        hr = d3d->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, win, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED, &pp,
                                 nullptr, &dev);
        if (FAILED(hr))
            hr = d3d->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, win, D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED, &pp,
                                     nullptr, &dev);
        if (step(SUCCEEDED(hr) && dev, "Direct3D 9Ex: a device (CreateDeviceEx)", hr)) {
            try_format(dev, D3DFMT_A8R8G8B8, "A8R8G8B8 (the loader's, by default)", dc);
            try_format(dev, D3DFMT_X8R8G8B8, "X8R8G8B8 (HK_PC64_GPU_FORMAT=same: the back buffer's)", dc);
            dev->Release();
        }
        d3d->Release();
    }
    if (rc) wglMakeCurrent(nullptr, nullptr), wglDeleteContext(rc);
    if (dc) ReleaseDC(win, dc);
    if (win) DestroyWindow(win);
    say("");
    say(g_fails ? "hk-gpucheck: %d step(s) FAILED" : "hk-gpucheck: every step PASSED", g_fails);
    say(!g_out ? "(hk-gpucheck.txt couldn't be written)"
        : beside ? "(the same lines are in hk-gpucheck.txt beside this program)"
                 : "(the same lines are in hk-gpucheck.txt in the folder it was started from)");
    if (g_out) fclose(g_out);
    // double-clicked (its console its own): kept open until Enter, so the lines can be read
    DWORD procs[4];
    if (GetConsoleProcessList(procs, 4) == 1) {
        fputs("\nPress Enter to close this window.\n", stdout);
        fflush(stdout);
        getchar();
    }
    return g_fails ? 1 : 0;
}
