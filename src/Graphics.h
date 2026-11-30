// Direct3D 11 device + swap chain with a Direct2D/DirectWrite overlay that draws onto the same back buffer.
#pragma once
#include "pch.h"

class Graphics
{
public:
    bool Initialize(HWND hwnd, UINT width, UINT height);
    void Resize(UINT width, UINT height);
    void Shutdown();

    // Binds the back buffer + depth buffer and clears them.
    void BeginScene(const float clearColor[4]);
    // Begins/ends Direct2D drawing onto the back buffer (after 3D rendering).
    void Begin2D();
    void End2D();
    void Present(bool vsync);

    // Copies the current back buffer into CPU memory as tightly packed BGRA rows (top-down).
    bool CaptureBackBuffer(std::vector<uint8_t>& bgra, UINT& width, UINT& height);

    // Creates a D2D bitmap / D3D texture from an image file or memory using WIC.
    ComPtr<ID2D1Bitmap> LoadBitmap2D(const fs::path& path);
    bool DecodeImageRGBA(const uint8_t* data, size_t size, std::vector<uint8_t>& rgba, UINT& w, UINT& h);
    ComPtr<ID3D11ShaderResourceView> CreateTextureRGBA(const uint8_t* rgba, UINT w, UINT h, bool mips);

    // Display modes supported by the primary output (unique width x height).
    std::vector<std::pair<UINT, UINT>> EnumerateResolutions() const;

    ID3D11Device* Device() const { return m_device.Get(); }
    ID3D11DeviceContext* Context() const { return m_context.Get(); }
    ID2D1DeviceContext* D2D() const { return m_d2dContext.Get(); }
    ID2D1Factory1* D2DFactory() const { return m_d2dFactory.Get(); }
    IDWriteFactory* DWrite() const { return m_dwriteFactory.Get(); }
    IWICImagingFactory* WIC() const { return m_wicFactory.Get(); }
    UINT Width() const { return m_width; }
    UINT Height() const { return m_height; }
    HWND Hwnd() const { return m_hwnd; }

private:
    void CreateSizeDependentResources();
    void ReleaseSizeDependentResources();

    HWND m_hwnd = nullptr;
    UINT m_width = 0, m_height = 0;

    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11DeviceContext> m_context;
    ComPtr<IDXGISwapChain1> m_swapChain;
    ComPtr<ID3D11RenderTargetView> m_rtv;
    ComPtr<ID3D11Texture2D> m_depth;
    ComPtr<ID3D11DepthStencilView> m_dsv;
    ComPtr<ID3D11Texture2D> m_staging;

    ComPtr<ID2D1Factory1> m_d2dFactory;
    ComPtr<ID2D1Device> m_d2dDevice;
    ComPtr<ID2D1DeviceContext> m_d2dContext;
    ComPtr<ID2D1Bitmap1> m_d2dTarget;
    ComPtr<IDWriteFactory> m_dwriteFactory;
    ComPtr<IWICImagingFactory> m_wicFactory;
};
