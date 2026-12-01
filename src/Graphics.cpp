#include "pch.h"
#include "Graphics.h"

bool Graphics::Initialize(HWND hwnd, UINT width, UINT height)
{
    m_hwnd = hwnd;
    m_width = std::max(1u, width);
    m_height = std::max(1u, height);

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
#ifdef _DEBUG
    flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
    D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                   D3D_FEATURE_LEVEL_10_0 };
    D3D_FEATURE_LEVEL obtained{};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, ARRAYSIZE(levels),
        D3D11_SDK_VERSION, &m_device, &obtained, &m_context);
#ifdef _DEBUG
    if (FAILED(hr))
    {
        flags &= ~D3D11_CREATE_DEVICE_DEBUG; // debug layer not installed
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, ARRAYSIZE(levels),
            D3D11_SDK_VERSION, &m_device, &obtained, &m_context);
    }
#endif
    if (FAILED(hr))
    {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, ARRAYSIZE(levels),
            D3D11_SDK_VERSION, &m_device, &obtained, &m_context);
        if (FAILED(hr))
            return false;
    }

    ComPtr<IDXGIDevice> dxgiDevice;
    m_device.As(&dxgiDevice);
    ComPtr<IDXGIAdapter> adapter;
    dxgiDevice->GetAdapter(&adapter);
    ComPtr<IDXGIFactory2> factory;
    adapter->GetParent(IID_PPV_ARGS(&factory));

    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = m_width;
    sd.Height = m_height;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sd.Scaling = DXGI_SCALING_STRETCH;
    sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    hr = factory->CreateSwapChainForHwnd(m_device.Get(), hwnd, &sd, nullptr, nullptr, &m_swapChain);
    if (FAILED(hr))
    {
        sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD; // older systems
        sd.BufferCount = 1;
        hr = factory->CreateSwapChainForHwnd(m_device.Get(), hwnd, &sd, nullptr, nullptr, &m_swapChain);
        if (FAILED(hr))
            return false;
    }
    factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);

    D2D1_FACTORY_OPTIONS opts{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &opts,
            reinterpret_cast<void**>(m_d2dFactory.GetAddressOf()))))
        return false;
    if (FAILED(m_d2dFactory->CreateDevice(dxgiDevice.Get(), &m_d2dDevice)))
        return false;
    if (FAILED(m_d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &m_d2dContext)))
        return false;
    m_d2dContext->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(m_dwriteFactory.GetAddressOf()))))
        return false;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_wicFactory))))
        return false;

    CreateSizeDependentResources();
    return true;
}

void Graphics::ReleaseSizeDependentResources()
{
    if (m_d2dContext)
        m_d2dContext->SetTarget(nullptr);
    m_d2dTarget.Reset();
    if (m_context)
    {
        m_context->OMSetRenderTargets(0, nullptr, nullptr);
        m_context->Flush();
    }
    m_rtv.Reset();
    m_dsv.Reset();
    m_depth.Reset();
    m_staging.Reset();
}

void Graphics::CreateSizeDependentResources()
{
    ComPtr<ID3D11Texture2D> back;
    m_swapChain->GetBuffer(0, IID_PPV_ARGS(&back));
    m_device->CreateRenderTargetView(back.Get(), nullptr, &m_rtv);

    D3D11_TEXTURE2D_DESC dd{};
    dd.Width = m_width;
    dd.Height = m_height;
    dd.MipLevels = 1;
    dd.ArraySize = 1;
    // 32-bit float depth used with reversed Z (near = 1, far = 0) for even precision at every distance.
    dd.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    dd.SampleDesc.Count = 1;
    dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    m_device->CreateTexture2D(&dd, nullptr, &m_depth);
    m_device->CreateDepthStencilView(m_depth.Get(), nullptr, &m_dsv);

    ComPtr<IDXGISurface> surface;
    m_swapChain->GetBuffer(0, IID_PPV_ARGS(&surface));
    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
    m_d2dContext->CreateBitmapFromDxgiSurface(surface.Get(), &bp, &m_d2dTarget);
    m_d2dContext->SetTarget(m_d2dTarget.Get());
}

void Graphics::Resize(UINT width, UINT height)
{
    width = std::max(1u, width);
    height = std::max(1u, height);
    if (!m_swapChain || (width == m_width && height == m_height))
        return;
    m_width = width;
    m_height = height;
    ReleaseSizeDependentResources();
    m_swapChain->ResizeBuffers(0, m_width, m_height, DXGI_FORMAT_UNKNOWN, 0);
    CreateSizeDependentResources();
}

void Graphics::Shutdown()
{
    ReleaseSizeDependentResources();
    m_swapChain.Reset();
    m_d2dContext.Reset();
    m_d2dDevice.Reset();
    m_d2dFactory.Reset();
    m_context.Reset();
    m_device.Reset();
}

void Graphics::BeginScene(const float clearColor[4])
{
    ID3D11RenderTargetView* rtvs[] = { m_rtv.Get() };
    m_context->OMSetRenderTargets(1, rtvs, m_dsv.Get());
    m_context->ClearRenderTargetView(m_rtv.Get(), clearColor);
    m_context->ClearDepthStencilView(m_dsv.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.0f, 0); // reversed Z
    D3D11_VIEWPORT vp{ 0, 0, static_cast<float>(m_width), static_cast<float>(m_height), 0, 1 };
    m_context->RSSetViewports(1, &vp);
}

void Graphics::Begin2D()
{
    m_d2dContext->BeginDraw();
    m_d2dContext->SetTransform(D2D1::Matrix3x2F::Identity());
}

void Graphics::End2D()
{
    HRESULT hr = m_d2dContext->EndDraw();
    if (hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET))
    {
        ReleaseSizeDependentResources();
        CreateSizeDependentResources();
    }
}

void Graphics::Present(bool vsync)
{
    m_swapChain->Present(vsync ? 1 : 0, 0);
}

bool Graphics::CaptureBackBuffer(std::vector<uint8_t>& bgra, UINT& width, UINT& height)
{
    ComPtr<ID3D11Texture2D> back;
    if (FAILED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(&back))))
        return false;
    if (!m_staging)
    {
        D3D11_TEXTURE2D_DESC d{};
        back->GetDesc(&d);
        d.Usage = D3D11_USAGE_STAGING;
        d.BindFlags = 0;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        d.MiscFlags = 0;
        if (FAILED(m_device->CreateTexture2D(&d, nullptr, &m_staging)))
            return false;
    }
    m_context->CopyResource(m_staging.Get(), back.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(m_context->Map(m_staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
        return false;
    width = m_width;
    height = m_height;
    bgra.resize(static_cast<size_t>(width) * height * 4);
    for (UINT y = 0; y < height; ++y)
        memcpy(bgra.data() + static_cast<size_t>(y) * width * 4,
            static_cast<uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch, width * 4);
    m_context->Unmap(m_staging.Get(), 0);
    return true;
}

bool Graphics::DecodeImageRGBA(const uint8_t* data, size_t size, std::vector<uint8_t>& rgba, UINT& w, UINT& h)
{
    ComPtr<IWICStream> stream;
    if (FAILED(m_wicFactory->CreateStream(&stream)))
        return false;
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(data), static_cast<DWORD>(size))))
        return false;
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(m_wicFactory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)))
        return false;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)))
        return false;
    ComPtr<IWICFormatConverter> conv;
    m_wicFactory->CreateFormatConverter(&conv);
    if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0,
            WICBitmapPaletteTypeCustom)))
        return false;
    conv->GetSize(&w, &h);
    rgba.resize(static_cast<size_t>(w) * h * 4);
    return SUCCEEDED(conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(rgba.size()), rgba.data()));
}

ComPtr<ID3D11ShaderResourceView> Graphics::CreateTextureRGBA(const uint8_t* rgba, UINT w, UINT h, bool mips)
{
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w;
    d.Height = h;
    d.MipLevels = mips ? 0 : 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | (mips ? D3D11_BIND_RENDER_TARGET : 0);
    d.MiscFlags = mips ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
    ComPtr<ID3D11Texture2D> tex;
    ComPtr<ID3D11ShaderResourceView> srv;
    if (mips)
    {
        if (FAILED(m_device->CreateTexture2D(&d, nullptr, &tex)))
            return nullptr;
        m_context->UpdateSubresource(tex.Get(), 0, nullptr, rgba, w * 4, 0);
        m_device->CreateShaderResourceView(tex.Get(), nullptr, &srv);
        if (srv)
            m_context->GenerateMips(srv.Get());
    }
    else
    {
        D3D11_SUBRESOURCE_DATA init{ rgba, w * 4, 0 };
        if (FAILED(m_device->CreateTexture2D(&d, &init, &tex)))
            return nullptr;
        m_device->CreateShaderResourceView(tex.Get(), nullptr, &srv);
    }
    return srv;
}

ComPtr<ID2D1Bitmap> Graphics::LoadBitmap2D(const fs::path& path)
{
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(m_wicFactory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
            WICDecodeMetadataCacheOnLoad, &decoder)))
        return nullptr;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)))
        return nullptr;
    ComPtr<IWICFormatConverter> conv;
    m_wicFactory->CreateFormatConverter(&conv);
    if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
            WICBitmapPaletteTypeCustom)))
        return nullptr;
    ComPtr<ID2D1Bitmap> bmp;
    m_d2dContext->CreateBitmapFromWicBitmap(conv.Get(), nullptr, &bmp);
    return bmp;
}

std::vector<std::pair<UINT, UINT>> Graphics::EnumerateResolutions() const
{
    std::vector<std::pair<UINT, UINT>> result;
    ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(m_device.As(&dxgiDevice)))
        return result;
    ComPtr<IDXGIAdapter> adapter;
    dxgiDevice->GetAdapter(&adapter);
    ComPtr<IDXGIOutput> output;
    if (SUCCEEDED(adapter->EnumOutputs(0, &output)))
    {
        UINT count = 0;
        output->GetDisplayModeList(DXGI_FORMAT_B8G8R8A8_UNORM, 0, &count, nullptr);
        std::vector<DXGI_MODE_DESC> modes(count);
        if (count && SUCCEEDED(output->GetDisplayModeList(DXGI_FORMAT_B8G8R8A8_UNORM, 0, &count, modes.data())))
        {
            for (auto& m : modes)
                if (m.Width >= 800 && m.Height >= 600)
                    result.emplace_back(m.Width, m.Height);
        }
    }
    if (result.empty())
        result = { { 1280, 720 }, { 1600, 900 }, { 1920, 1080 }, { 2560, 1440 } };
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}
