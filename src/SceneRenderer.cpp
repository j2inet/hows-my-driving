#include "pch.h"
#include "SceneRenderer.h"
#include "Graphics.h"
#include "Model.h"
#include "Shaders.h"

using namespace DirectX;

namespace
{
    constexpr float kRoadLift = 0.03f;
    constexpr float kMarkingLift = 0.05f;
    constexpr int kMaxSphereInstances = 60000;

    struct SphereInstance
    {
        XMFLOAT4 posRadius;
        XMFLOAT4 color;
    };

    ComPtr<ID3DBlob> CompileSource(const std::string& source, const char* entry, const char* target)
    {
        ComPtr<ID3DBlob> code, errors;
        UINT flags = D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3;
        HRESULT hr = D3DCompile(source.data(), source.size(), nullptr, nullptr, nullptr, entry, target, flags, 0,
            &code, &errors);
        if (FAILED(hr))
        {
            if (errors)
                OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
            return nullptr;
        }
        return code;
    }

    XMFLOAT4 Color(float r, float g, float b, float a = 1.0f) { return { r, g, b, a }; }
}

bool SceneRenderer::Compile(Graphics& gfx, const char* vsSource, const D3D11_INPUT_ELEMENT_DESC* layout, UINT count,
    ComPtr<ID3D11VertexShader>& vs, ComPtr<ID3D11InputLayout>& il)
{
    std::string src = std::string(ShaderSource::kCommon) + vsSource;
    auto blob = CompileSource(src, "MainVS", "vs_4_0");
    if (!blob)
        return false;
    if (FAILED(gfx.Device()->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &vs)))
        return false;
    return SUCCEEDED(gfx.Device()->CreateInputLayout(layout, count, blob->GetBufferPointer(), blob->GetBufferSize(), &il));
}

bool SceneRenderer::Initialize(Graphics& gfx)
{
    ID3D11Device* dev = gfx.Device();
    const D3D11_INPUT_ELEMENT_DESC staticLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    const D3D11_INPUT_ELEMENT_DESC terrainLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    const D3D11_INPUT_ELEMENT_DESC modelLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(ModelVertex, position), D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(ModelVertex, normal), D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(ModelVertex, uv), D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "BLENDINDICES", 0, DXGI_FORMAT_R16G16B16A16_UINT, 0, offsetof(ModelVertex, joints), D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "BLENDWEIGHT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(ModelVertex, weights), D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    const D3D11_INPUT_ELEMENT_DESC sphereLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "INSTPOS", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "INSTCOLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
    };
    if (!Compile(gfx, ShaderSource::kStaticVS, staticLayout, ARRAYSIZE(staticLayout), m_staticVS, m_staticIL) ||
        !Compile(gfx, ShaderSource::kTerrainVS, terrainLayout, ARRAYSIZE(terrainLayout), m_terrainVS, m_terrainIL) ||
        !Compile(gfx, ShaderSource::kModelVS, modelLayout, ARRAYSIZE(modelLayout), m_modelVS, m_modelIL) ||
        !Compile(gfx, ShaderSource::kSphereVS, sphereLayout, ARRAYSIZE(sphereLayout), m_sphereVS, m_sphereIL))
        return false;
    auto ps = CompileSource(ShaderSource::kCommon, "MainPS", "ps_4_0");
    if (!ps || FAILED(dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &m_ps)))
        return false;

    auto makeCB = [&](UINT size, ComPtr<ID3D11Buffer>& buf) {
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = (size + 15) & ~15u;
        d.Usage = D3D11_USAGE_DYNAMIC;
        d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        dev->CreateBuffer(&d, nullptr, &buf);
    };
    makeCB(sizeof(FrameCB), m_frameCB);
    makeCB(sizeof(ObjectCB), m_objectCB);
    makeCB(sizeof(XMFLOAT4X4) * GltfModel::kMaxJoints, m_skinCB);

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_ANISOTROPIC;
    sd.MaxAnisotropy = 8;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    dev->CreateSamplerState(&sd, &m_sampler);

    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    dev->CreateRasterizerState(&rd, &m_rsNoCull);
    // Roads already sit 3-5 cm above the terrain; only a tiny bias is needed. (With reversed Z a positive bias
    // moves toward the camera.) A large constant bias would push roads in front of vehicles at a distance.
    rd.DepthBias = 4;
    rd.SlopeScaledDepthBias = 0.5f;
    rd.DepthBiasClamp = 0.0f;
    dev->CreateRasterizerState(&rd, &m_rsDecal);

    D3D11_DEPTH_STENCIL_DESC dd{};
    dd.DepthEnable = TRUE;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    dd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL; // reversed Z
    dev->CreateDepthStencilState(&dd, &m_dsDefault);
    dd.StencilEnable = TRUE;
    dd.StencilReadMask = dd.StencilWriteMask = 0xff;
    dd.FrontFace = { D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS };
    dd.BackFace = dd.FrontFace;
    dev->CreateDepthStencilState(&dd, &m_dsStencilWrite);
    dd.FrontFace = { D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_COMPARISON_NOT_EQUAL };
    dd.BackFace = dd.FrontFace;
    dev->CreateDepthStencilState(&dd, &m_dsStencilTest);
    dd.StencilEnable = FALSE;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dev->CreateDepthStencilState(&dd, &m_dsNoWrite);

    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    dev->CreateBlendState(&bd, &m_bsOpaque);
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    dev->CreateBlendState(&bd, &m_bsAlpha);

    // Shared index buffer for terrain chunks: (N x N) quads where N = chunk size (mesh includes the next row/column).
    {
        const int n = Terrain::kChunkSize;
        const int stride = n + 1;
        std::vector<uint16_t> idx;
        idx.reserve(n * n * 6);
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x)
            {
                uint16_t i00 = static_cast<uint16_t>(y * stride + x), i10 = static_cast<uint16_t>(i00 + 1);
                uint16_t i01 = static_cast<uint16_t>(i00 + stride), i11 = static_cast<uint16_t>(i01 + 1);
                // Diagonal from (0,0) to (1,1) to match Terrain::HeightAt.
                idx.insert(idx.end(), { i00, i10, i11, i00, i11, i01 });
            }
        D3D11_BUFFER_DESC b{};
        b.ByteWidth = static_cast<UINT>(idx.size() * sizeof(uint16_t));
        b.Usage = D3D11_USAGE_IMMUTABLE;
        b.BindFlags = D3D11_BIND_INDEX_BUFFER;
        D3D11_SUBRESOURCE_DATA init{ idx.data() };
        dev->CreateBuffer(&b, &init, &m_chunkIB);
        m_chunkIndexCount = static_cast<UINT>(idx.size());
    }

    // Unit sphere for vertex handles.
    {
        const int rings = 6, segs = 10;
        std::vector<StaticVertex> v;
        std::vector<uint16_t> idx;
        for (int r = 0; r <= rings; ++r)
            for (int s = 0; s <= segs; ++s)
            {
                float th = kPi * r / rings, ph = 2 * kPi * s / segs;
                XMFLOAT3 p{ std::sin(th) * std::cos(ph), std::sin(th) * std::sin(ph), std::cos(th) };
                v.push_back({ p, p, Color(1, 1, 1) });
            }
        for (int r = 0; r < rings; ++r)
            for (int s = 0; s < segs; ++s)
            {
                uint16_t a = static_cast<uint16_t>(r * (segs + 1) + s), b = static_cast<uint16_t>(a + segs + 1);
                idx.insert(idx.end(), { a, b, static_cast<uint16_t>(a + 1), static_cast<uint16_t>(a + 1), b,
                                         static_cast<uint16_t>(b + 1) });
            }
        D3D11_BUFFER_DESC b{};
        b.ByteWidth = static_cast<UINT>(v.size() * sizeof(StaticVertex));
        b.Usage = D3D11_USAGE_IMMUTABLE;
        b.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA init{ v.data() };
        dev->CreateBuffer(&b, &init, &m_sphereVB);
        b.ByteWidth = static_cast<UINT>(idx.size() * sizeof(uint16_t));
        b.BindFlags = D3D11_BIND_INDEX_BUFFER;
        init.pSysMem = idx.data();
        dev->CreateBuffer(&b, &init, &m_sphereIB);
        m_sphereIndexCount = static_cast<UINT>(idx.size());
    }
    return true;
}

void SceneRenderer::SetFrame(Graphics& gfx, const Camera& camera, const Lighting& lighting, bool grid, float time)
{
    float aspect = static_cast<float>(gfx.Width()) / static_cast<float>(gfx.Height());
    FrameCB f{};
    XMStoreFloat4x4(&f.viewProj, camera.View() * camera.Projection(aspect));
    f.cameraPos = { camera.position.x, camera.position.y, camera.position.z, 1 };
    float ai = lighting.ambientIntensity;
    f.ambient = { lighting.ambientColor.x * ai, lighting.ambientColor.y * ai, lighting.ambientColor.z * ai, 1 };
    f.lightPos = { lighting.lightPosition.x, lighting.lightPosition.y, lighting.lightPosition.z, lighting.lightRange };
    float li = lighting.lightIntensity;
    f.lightColor = { lighting.lightColor.x * li, lighting.lightColor.y * li, lighting.lightColor.z * li, 1 };

    // Grid density adapts to the zoom level: pick the smallest power-of-ten multiple of the 0.1 m vertex spacing
    // whose cells are at least 8 pixels wide at the centre of the view.
    float sinPitch = std::max(0.2f, -std::sin(camera.pitch));
    float dist = std::max(0.1f, (camera.position.z - Terrain::kDefaultHeight)) / sinPitch;
    float pixelsPerMeter = gfx.Height() / (2.0f * dist * std::tan(camera.fovY * 0.5f));
    float minor = Terrain::kSpacing;
    while (minor * pixelsPerMeter < 8.0f && minor < 1000.0f)
        minor *= 10.0f;
    float fade = Clamp((minor * pixelsPerMeter - 8.0f) / 16.0f, 0.0f, 1.0f);
    f.grid = { grid ? 1.0f : 0.0f, minor, minor * 10.0f, fade };
    f.misc = { time, 0, 0, 0 };

    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(gfx.Context()->Map(m_frameCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m)))
    {
        memcpy(m.pData, &f, sizeof(f));
        gfx.Context()->Unmap(m_frameCB.Get(), 0);
    }
}

void SceneRenderer::SetObject(Graphics& gfx, FXMMATRIX world, XMFLOAT4 color, float mode, bool textured, bool skinned)
{
    ObjectCB o{};
    XMStoreFloat4x4(&o.world, world);
    o.baseColor = color;
    o.flags = { mode, textured ? 1.0f : 0.0f, skinned ? 1.0f : 0.0f, 0 };
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(gfx.Context()->Map(m_objectCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m)))
    {
        memcpy(m.pData, &o, sizeof(o));
        gfx.Context()->Unmap(m_objectCB.Get(), 0);
    }
}

void SceneRenderer::DrawDynamic(Graphics& gfx, const std::vector<StaticVertex>& verts, D3D11_PRIMITIVE_TOPOLOGY topo)
{
    if (verts.empty())
        return;
    auto* ctx = gfx.Context();
    UINT needed = static_cast<UINT>(verts.size());
    if (needed > m_dynamicCapacity)
    {
        m_dynamicCapacity = std::max(needed, m_dynamicCapacity * 2u);
        m_dynamicCapacity = std::max(m_dynamicCapacity, 4096u);
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = m_dynamicCapacity * sizeof(StaticVertex);
        d.Usage = D3D11_USAGE_DYNAMIC;
        d.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        m_dynamicVB.Reset();
        if (FAILED(gfx.Device()->CreateBuffer(&d, nullptr, &m_dynamicVB)))
        {
            m_dynamicCapacity = 0;
            return;
        }
    }
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(m_dynamicVB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m)))
        return;
    memcpy(m.pData, verts.data(), verts.size() * sizeof(StaticVertex));
    ctx->Unmap(m_dynamicVB.Get(), 0);
    UINT stride = sizeof(StaticVertex), offset = 0;
    ID3D11Buffer* vb = m_dynamicVB.Get();
    ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
    ctx->IASetInputLayout(m_staticIL.Get());
    ctx->IASetPrimitiveTopology(topo);
    ctx->VSSetShader(m_staticVS.Get(), nullptr, 0);
    ctx->Draw(needed, 0);
}

// -------------------------------------------------------------------------------------------------
// Terrain simplification (play mode)
//
// A grid cell is planar when its four corners lie in one plane. Planar cells that share the same plane are merged
// greedily into rectangles, and each rectangle becomes a single polygon. The polygon keeps every grid point along
// its border, so it shares exactly the same edge vertices as its neighbours (merged or not): no T-junctions, so no
// cracks. The polygon is triangulated as a fan around a vertex at the rectangle's centre (on the plane), so every
// border segment is a triangle edge and nothing is degenerate. Rectangles smaller than kMinMergeCells stay as ordinary
// smooth-shaded cells so curved ground does not become faceted.
// -------------------------------------------------------------------------------------------------
void SceneRenderer::SimplifyChunk(const Terrain& t, const Terrain::Chunk& chunk, std::vector<TerrainVertex>& verts,
    std::vector<uint32_t>& indices)
{
    constexpr int n = Terrain::kChunkSize;
    constexpr int stride = n + 1;
    constexpr float kEps = 1e-4f; // 0.1 mm
    constexpr int kMinMergeCells = 4;
    const float s = Terrain::kSpacing;
    const int ox = chunk.cx * n, oy = chunk.cy * n;

    // Heights of the (n+1)^2 grid points this chunk draws (the last row/column belongs to the next chunk).
    std::vector<float> h(stride * stride);
    bool allDefault = true;
    for (int y = 0; y <= n; ++y)
        for (int x = 0; x <= n; ++x)
        {
            float v = t.Get(ox + x, oy + y);
            h[y * stride + x] = v;
            allDefault &= v == Terrain::kDefaultHeight;
        }
    if (allDefault)
        return; // identical to the default ground plane, which is drawn anyway
    auto H = [&](int x, int y) { return h[y * stride + x]; };

    // Plane of each planar cell: gradient per grid step (gx, gy).
    std::vector<uint8_t> planar(n * n), done(n * n, 0);
    std::vector<float> gx(n * n), gy(n * n);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x)
        {
            float h00 = H(x, y), h10 = H(x + 1, y), h01 = H(x, y + 1), h11 = H(x + 1, y + 1);
            planar[y * n + x] = std::fabs((h00 + h11) - (h10 + h01)) < kEps;
            gx[y * n + x] = h10 - h00;
            gy[y * n + x] = h01 - h00;
        }
    auto samePlane = [&](int x, int y, int bx, int by) {
        int c = y * n + x, b = by * n + bx;
        if (!planar[c] || done[c])
            return false;
        if (std::fabs(gx[c] - gx[b]) > kEps || std::fabs(gy[c] - gy[b]) > kEps)
            return false;
        float predicted = H(bx, by) + gx[b] * (x - bx) + gy[b] * (y - by);
        return std::fabs(H(x, y) - predicted) < kEps;
    };

    // Shared smooth-shaded vertices for ordinary cells (created on demand).
    std::vector<int32_t> smoothIndex(stride * stride, -1);
    auto smoothVertex = [&](int x, int y) -> uint32_t {
        int32_t& slot = smoothIndex[y * stride + x];
        if (slot < 0)
        {
            int ix = ox + x, iy = oy + y;
            V3 nrm = Normalize(V3(t.Get(ix - 1, iy) - t.Get(ix + 1, iy), t.Get(ix, iy - 1) - t.Get(ix, iy + 1), 2 * s));
            slot = static_cast<int32_t>(verts.size());
            verts.push_back({ { ix * s, iy * s, H(x, y) }, { nrm.x, nrm.y, nrm.z } });
        }
        return static_cast<uint32_t>(slot);
    };
    auto emitCell = [&](int x, int y) {
        uint32_t i00 = smoothVertex(x, y), i10 = smoothVertex(x + 1, y);
        uint32_t i01 = smoothVertex(x, y + 1), i11 = smoothVertex(x + 1, y + 1);
        indices.insert(indices.end(), { i00, i10, i11, i00, i11, i01 }); // same diagonal as Terrain::HeightAt
    };

    std::vector<std::pair<int, int>> ring;
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x)
        {
            const int c = y * n + x;
            if (done[c])
                continue;
            if (!planar[c])
            {
                done[c] = 1;
                emitCell(x, y);
                continue;
            }
            // Grow a rectangle of cells on this cell's plane: first along the row, then whole rows upward.
            int w = 1;
            while (x + w < n && samePlane(x + w, y, x, y))
                ++w;
            int hgt = 1;
            for (;;)
            {
                if (y + hgt >= n)
                    break;
                bool rowOk = true;
                for (int i = 0; i < w && rowOk; ++i)
                    rowOk = samePlane(x + i, y + hgt, x, y);
                if (!rowOk)
                    break;
                ++hgt;
            }
            for (int j = 0; j < hgt; ++j)
                for (int i = 0; i < w; ++i)
                    done[(y + j) * n + x + i] = 1;
            if (w * hgt < kMinMergeCells)
            {
                for (int j = 0; j < hgt; ++j)
                    for (int i = 0; i < w; ++i)
                        emitCell(x + i, y + j);
                continue;
            }

            // One polygon for the whole rectangle: its border in counter-clockwise order, every grid point included.
            ring.clear();
            for (int i = 0; i < w; ++i) ring.emplace_back(x + i, y);              // bottom edge
            for (int j = 0; j < hgt; ++j) ring.emplace_back(x + w, y + j);        // right edge
            for (int i = w; i > 0; --i) ring.emplace_back(x + i, y + hgt);        // top edge
            for (int j = hgt; j > 0; --j) ring.emplace_back(x, y + j);            // left edge
            V3 nrm = Normalize(V3(-gx[c], -gy[c], s));
            const uint32_t base = static_cast<uint32_t>(verts.size());
            for (auto [px, py] : ring)
                verts.push_back({ { (ox + px) * s, (oy + py) * s, H(px, py) }, { nrm.x, nrm.y, nrm.z } });
            // Fan around the centre of the rectangle. (A fan from a corner would merge the collinear border
            // points next to that corner into one long edge and reintroduce T-junctions on two sides.)
            const uint32_t centre = static_cast<uint32_t>(verts.size());
            float cz = H(x, y) + gx[c] * (w * 0.5f) + gy[c] * (hgt * 0.5f);
            verts.push_back({ { (ox + x + w * 0.5f) * s, (oy + y + hgt * 0.5f) * s, cz }, { nrm.x, nrm.y, nrm.z } });
            const uint32_t count = static_cast<uint32_t>(ring.size());
            for (uint32_t k = 0; k < count; ++k)
                indices.insert(indices.end(), { centre, base + k, base + (k + 1) % count });
        }
}

TerrainSimplifyStats SceneRenderer::PrepareSimplifiedTerrain(Graphics& gfx, const Scenario& scene)
{
    const Terrain& terrain = scene.terrain;
    if (m_simpleTerrain == &terrain && m_simpleRevision == terrain.Revision())
        return m_simpleStats; // terrain unchanged since the last play session
    std::vector<TerrainVertex> verts;
    std::vector<uint32_t> indices;
    TerrainSimplifyStats stats;
    for (const auto& [key, chunk] : terrain.Chunks())
    {
        SimplifyChunk(terrain, chunk, verts, indices);
        ++stats.chunks;
    }
    stats.fullTriangles = stats.chunks * Terrain::kChunkSize * Terrain::kChunkSize * 2;
    stats.mergedTriangles = indices.size() / 3;

    m_simpleVB.Reset();
    m_simpleIB.Reset();
    m_simpleIndexCount = 0;
    if (!indices.empty())
    {
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = static_cast<UINT>(verts.size() * sizeof(TerrainVertex));
        d.Usage = D3D11_USAGE_IMMUTABLE;
        d.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA init{ verts.data() };
        HRESULT hr = gfx.Device()->CreateBuffer(&d, &init, &m_simpleVB);
        d.ByteWidth = static_cast<UINT>(indices.size() * sizeof(uint32_t));
        d.BindFlags = D3D11_BIND_INDEX_BUFFER;
        init.pSysMem = indices.data();
        if (SUCCEEDED(hr) && SUCCEEDED(gfx.Device()->CreateBuffer(&d, &init, &m_simpleIB)))
            m_simpleIndexCount = static_cast<UINT>(indices.size());
    }
    m_simpleTerrain = &terrain;
    m_simpleRevision = terrain.Revision();
    m_simpleStats = stats;
    return stats;
}

void SceneRenderer::DrawTerrain(Graphics& gfx, Scenario& scene, const Camera& camera, bool simplified)
{
    auto* ctx = gfx.Context();
    const auto& chunks = scene.terrain.Chunks();
    const float range = std::min(camera.farZ, std::max(300.0f, (camera.position.z - Terrain::kMinHeight) * 25.0f));
    const float chunkWorld = Terrain::kChunkSize * Terrain::kSpacing;

    if (simplified)
    {
        // Play mode: the merged mesh for all edited chunks in a single draw call.
        PrepareSimplifiedTerrain(gfx, scene);
        ctx->IASetInputLayout(m_terrainIL.Get());
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(m_terrainVS.Get(), nullptr, 0);
        ctx->OMSetDepthStencilState(m_dsStencilWrite.Get(), 1);
        SetObject(gfx, XMMatrixIdentity(), Color(1, 1, 1), 1.0f, false, false);
        if (m_simpleIndexCount)
        {
            UINT stride = sizeof(TerrainVertex), offset = 0;
            ID3D11Buffer* vb = m_simpleVB.Get();
            ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
            ctx->IASetIndexBuffer(m_simpleIB.Get(), DXGI_FORMAT_R32_UINT, 0);
            ctx->DrawIndexed(m_simpleIndexCount, 0, 0);
        }
    }

    for (auto& [k, mesh] : m_chunkMeshes)
        mesh.used = simplified; // keep the editing meshes cached while playing

    ctx->IASetInputLayout(m_terrainIL.Get());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->IASetIndexBuffer(m_chunkIB.Get(), DXGI_FORMAT_R16_UINT, 0);
    ctx->VSSetShader(m_terrainVS.Get(), nullptr, 0);
    ctx->OMSetDepthStencilState(m_dsStencilWrite.Get(), 1);
    SetObject(gfx, XMMatrixIdentity(), Color(1, 1, 1), 1.0f, false, false);

    const int n = Terrain::kChunkSize;
    std::vector<TerrainVertex> verts;
    for (const auto& [key, chunk] : chunks)
    {
        if (simplified)
            break; // the merged mesh was drawn above
        auto& mesh = m_chunkMeshes[key];
        mesh.used = true;
        float cxw = (chunk.cx * n + n * 0.5f) * Terrain::kSpacing;
        float cyw = (chunk.cy * n + n * 0.5f) * Terrain::kSpacing;
        if (std::fabs(cxw - camera.position.x) > range + chunkWorld || std::fabs(cyw - camera.position.y) > range + chunkWorld)
            continue;
        if (!mesh.vb || mesh.version != chunk.version)
        {
            verts.resize((n + 1) * (n + 1));
            const Terrain& t = scene.terrain;
            for (int y = 0; y <= n; ++y)
                for (int x = 0; x <= n; ++x)
                {
                    int ix = chunk.cx * n + x, iy = chunk.cy * n + y;
                    float h = t.Get(ix, iy);
                    float hl = t.Get(ix - 1, iy), hr = t.Get(ix + 1, iy), hd = t.Get(ix, iy - 1), hu = t.Get(ix, iy + 1);
                    V3 nrm = Normalize(V3(hl - hr, hd - hu, 2 * Terrain::kSpacing));
                    verts[y * (n + 1) + x] = { { ix * Terrain::kSpacing, iy * Terrain::kSpacing, h }, { nrm.x, nrm.y, nrm.z } };
                }
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = static_cast<UINT>(verts.size() * sizeof(TerrainVertex));
            d.Usage = D3D11_USAGE_IMMUTABLE;
            d.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            D3D11_SUBRESOURCE_DATA init{ verts.data() };
            mesh.vb.Reset();
            gfx.Device()->CreateBuffer(&d, &init, &mesh.vb);
            mesh.version = chunk.version;
        }
        if (!mesh.vb)
            continue;
        UINT stride = sizeof(TerrainVertex), offset = 0;
        ID3D11Buffer* vb = mesh.vb.Get();
        ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
        ctx->DrawIndexed(m_chunkIndexCount, 0, 0);
    }
    for (auto it = m_chunkMeshes.begin(); it != m_chunkMeshes.end();)
    {
        if (!it->second.used)
            it = m_chunkMeshes.erase(it);
        else
            ++it;
    }

    // Everything that has never been edited: one large flat quad at the default elevation, drawn only where no
    // chunk mesh wrote the stencil buffer.
    ctx->OMSetDepthStencilState(m_dsStencilTest.Get(), 1);
    const float e = camera.farZ;
    const float z = Terrain::kDefaultHeight;
    const float cx = camera.position.x, cy = camera.position.y;
    XMFLOAT3 up{ 0, 0, 1 };
    XMFLOAT4 white = Color(1, 1, 1);
    std::vector<StaticVertex> quad = {
        { { cx - e, cy - e, z }, up, white }, { { cx + e, cy - e, z }, up, white }, { { cx + e, cy + e, z }, up, white },
        { { cx - e, cy - e, z }, up, white }, { { cx + e, cy + e, z }, up, white }, { { cx - e, cy + e, z }, up, white },
    };
    DrawDynamic(gfx, quad, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->OMSetDepthStencilState(m_dsDefault.Get(), 0);
}

void SceneRenderer::BuildRoadMesh(Graphics& gfx, Scenario& scene)
{
    if (m_roadRev == scene.roads.Revision() && m_roadTerrainRev == scene.terrain.Revision())
        return;
    m_roadRev = scene.roads.Revision();
    m_roadTerrainRev = scene.terrain.Revision();
    const Terrain& terrain = scene.terrain;
    std::vector<StaticVertex> v;

    auto vert = [&](V2 p, float lift, XMFLOAT4 c) {
        V3 n = terrain.NormalAt(p.x, p.y);
        return StaticVertex{ { p.x, p.y, terrain.HeightAt(p) + lift }, { n.x, n.y, n.z }, c };
    };

    for (const auto& road : scene.roads.Roads())
    {
        if (road.points.size() < 2)
            continue;
        // Resample the centre line about every metre so the surface follows the terrain.
        std::vector<V2> pts;
        std::vector<float> dist;
        float acc = 0;
        for (size_t i = 0; i + 1 < road.points.size(); ++i)
        {
            V2 a = road.points[i], b = road.points[i + 1];
            float len = Length(b - a);
            int steps = std::max(1, static_cast<int>(std::ceil(len / 1.0f)));
            for (int s = 0; s < steps; ++s)
            {
                pts.push_back(a + (b - a) * (static_cast<float>(s) / steps));
                dist.push_back(acc + len * s / steps);
            }
            acc += len;
        }
        pts.push_back(road.points.back());
        dist.push_back(acc);
        const size_t count = pts.size();
        std::vector<V2> left(count);
        for (size_t k = 0; k < count; ++k)
        {
            V2 t = Normalize(pts[std::min(k + 1, count - 1)] - pts[k > 0 ? k - 1 : 0]);
            left[k] = Perp(t);
            // Mitre: keep the full width at corners by lengthening the offset vector.
            if (k > 0)
            {
                V2 segLeft = Perp(Normalize(pts[k] - pts[k - 1]));
                left[k] = left[k] * (1.0f / std::max(0.35f, Dot(left[k], segLeft)));
            }
        }

        const float width = road.Width();
        const bool walk = road.IsWalkway();
        XMFLOAT4 surface = walk ? Color(0.74f, 0.70f, 0.62f) : Color(0.12f, 0.12f, 0.13f);
        int cols = std::max(2, static_cast<int>(std::ceil(width / 0.6f)) + 1);
        for (size_t k = 0; k + 1 < count; ++k)
        {
            for (int c = 0; c + 1 < cols; ++c)
            {
                float o0 = -width * 0.5f + width * c / (cols - 1);
                float o1 = -width * 0.5f + width * (c + 1) / (cols - 1);
                StaticVertex a = vert(pts[k] + left[k] * o0, kRoadLift, surface);
                StaticVertex b = vert(pts[k] + left[k] * o1, kRoadLift, surface);
                StaticVertex cc = vert(pts[k + 1] + left[k + 1] * o1, kRoadLift, surface);
                StaticVertex d = vert(pts[k + 1] + left[k + 1] * o0, kRoadLift, surface);
                v.insert(v.end(), { a, b, cc, a, cc, d });
            }
        }
        if (walk)
            continue;

        // Painted markings.
        auto strip = [&](float offset, float w, XMFLOAT4 color, bool dashed) {
            for (size_t k = 0; k + 1 < count; ++k)
            {
                if (dashed)
                {
                    float mid = (dist[k] + dist[k + 1]) * 0.5f;
                    if (std::fmod(mid, 9.0f) > 3.0f)
                        continue; // 3 m dash, 6 m gap
                }
                StaticVertex a = vert(pts[k] + left[k] * (offset - w * 0.5f), kMarkingLift, color);
                StaticVertex b = vert(pts[k] + left[k] * (offset + w * 0.5f), kMarkingLift, color);
                StaticVertex c = vert(pts[k + 1] + left[k + 1] * (offset + w * 0.5f), kMarkingLift, color);
                StaticVertex d = vert(pts[k + 1] + left[k + 1] * (offset - w * 0.5f), kMarkingLift, color);
                v.insert(v.end(), { a, b, c, a, c, d });
            }
        };
        const XMFLOAT4 white = Color(0.95f, 0.95f, 0.95f), yellow = Color(0.98f, 0.8f, 0.1f);
        const float lw = Road::kLaneWidth;
        strip(width * 0.5f - 0.2f, 0.12f, white, false);   // edge lines
        strip(-width * 0.5f + 0.2f, 0.12f, white, false);
        if (road.type == RoadType::TwoWay)
        {
            // Double solid line between opposing directions.
            strip(0.11f, 0.1f, yellow, false);
            strip(-0.11f, 0.1f, yellow, false);
            for (int i = 1; i < road.lanesForward; ++i)
                strip(-i * lw, 0.12f, white, true);
            for (int i = 1; i < road.lanesBackward; ++i)
                strip(i * lw, 0.12f, white, true);
        }
        else
        {
            for (int i = 1; i < std::max(1, road.lanesForward); ++i)
                strip(-width * 0.5f + i * lw, 0.12f, white, true);
        }
    }

    m_roadVB.Reset();
    m_roadVertexCount = static_cast<UINT>(v.size());
    if (v.empty())
        return;
    D3D11_BUFFER_DESC d{};
    d.ByteWidth = static_cast<UINT>(v.size() * sizeof(StaticVertex));
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA init{ v.data() };
    if (FAILED(gfx.Device()->CreateBuffer(&d, &init, &m_roadVB)))
        m_roadVertexCount = 0;
}

void SceneRenderer::DrawModel(Graphics& gfx, ModelLibrary& library, ModelDef& def, FXMMATRIX objectWorld,
    int animation, float animTime, float alpha)
{
    GltfModel* vis = library.GetVisual(gfx, def);
    if (!vis)
        return;
    auto* ctx = gfx.Context();
    vis->Evaluate(animation, animTime, m_globals);
    XMMATRIX base = def.ModelToObject() * objectWorld;
    const auto& nodes = vis->Nodes();
    const auto& meshes = vis->Meshes();
    const auto& materials = vis->Materials();

    ctx->IASetInputLayout(m_modelIL.Get());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(m_modelVS.Get(), nullptr, 0);

    for (int pass = 0; pass < 2; ++pass)
    {
        bool blendPass = pass == 1;
        for (int idx : vis->NodeOrder())
        {
            const auto& node = nodes[idx];
            if (node.mesh < 0)
                continue;
            bool skinned = node.skin >= 0 && node.skin < static_cast<int>(vis->Skins().size());
            XMMATRIX world = skinned ? base : XMLoadFloat4x4(&m_globals[idx]) * base;
            if (skinned)
            {
                const auto& skin = vis->Skins()[node.skin];
                D3D11_MAPPED_SUBRESOURCE m{};
                if (SUCCEEDED(ctx->Map(m_skinCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m)))
                {
                    auto* dst = static_cast<XMFLOAT4X4*>(m.pData);
                    for (size_t j = 0; j < skin.joints.size(); ++j)
                        XMStoreFloat4x4(&dst[j], XMLoadFloat4x4(&skin.inverseBind[j]) * XMLoadFloat4x4(&m_globals[skin.joints[j]]));
                    ctx->Unmap(m_skinCB.Get(), 0);
                }
            }
            for (const auto& prim : meshes[node.mesh].primitives)
            {
                const GltfModel::Material* mat = prim.material >= 0 ? &materials[prim.material] : nullptr;
                bool isBlend = (mat && mat->blend) || alpha < 1.0f;
                if (isBlend != blendPass)
                    continue;
                XMFLOAT4 color = mat ? mat->baseColor : Color(0.8f, 0.8f, 0.8f);
                color.w *= alpha;
                bool textured = mat && mat->texture;
                SetObject(gfx, world, color, 0.0f, textured, skinned && prim.skinned);
                if (textured)
                {
                    ID3D11ShaderResourceView* srv = mat->texture.Get();
                    ctx->PSSetShaderResources(0, 1, &srv);
                }
                ctx->OMSetBlendState(blendPass ? m_bsAlpha.Get() : m_bsOpaque.Get(), nullptr, 0xffffffff);
                UINT stride = sizeof(ModelVertex), offset = 0;
                ID3D11Buffer* vb = prim.vb.Get();
                ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
                ctx->IASetIndexBuffer(prim.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
                ctx->DrawIndexed(prim.indexCount, 0, 0);
            }
        }
    }
    ctx->OMSetBlendState(m_bsOpaque.Get(), nullptr, 0xffffffff);
}

// Object space is Z-up with +X forward and +Y left. Pitch raises the nose (rotation about -Y), roll raises the
// left side (rotation about +X); both are applied before the heading.
static XMMATRIX ObjectWorld(V3 position, float headingRadians, float pitch = 0, float roll = 0)
{
    return XMMatrixRotationY(-pitch) * XMMatrixRotationX(roll) * XMMatrixRotationZ(headingRadians) *
           XMMatrixTranslation(position.x, position.y, position.z);
}

void SceneRenderer::DrawObjects(Graphics& gfx, Scenario& scene, ModelLibrary& library, const Camera& camera)
{
    for (auto& o : scene.objects)
    {
        if (!o.def)
            continue;
        V3 d = o.position - camera.position;
        if (Length(d) > camera.farZ + o.def->boundingRadius)
            continue;
        DrawModel(gfx, library, *o.def, ObjectWorld(o.position, o.heading, o.pitch, o.roll), o.animation, o.animationTime, 1.0f);
    }
}

void SceneRenderer::AddColliderLines(const SceneObject& o, std::vector<LineSegment>& lines, XMFLOAT4 color)
{
    if (!o.def)
        return;
    V2 f = FromAngle(o.heading), l = Perp(f);
    for (const auto& c : o.def->colliders)
    {
        float a = o.heading + c.yawDegrees * kDegToRad;
        V2 ax = FromAngle(a) * (c.size.x * 0.5f), ay = Perp(FromAngle(a)) * (c.size.y * 0.5f);
        V2 center = o.position.xy() + f * c.center.x + l * c.center.y;
        float z0 = o.position.z + c.center.z - c.size.z * 0.5f, z1 = z0 + c.size.z;
        V2 corners[4] = { center - ax - ay, center + ax - ay, center + ax + ay, center - ax + ay };
        for (int i = 0; i < 4; ++i)
        {
            V2 p = corners[i], q = corners[(i + 1) % 4];
            lines.push_back({ V3(p, z0), V3(q, z0), color });
            lines.push_back({ V3(p, z1), V3(q, z1), color });
            lines.push_back({ V3(p, z0), V3(p, z1), color });
        }
    }
}

void SceneRenderer::DrawLines(Graphics& gfx, const std::vector<LineSegment>& lines)
{
    if (lines.empty())
        return;
    std::vector<StaticVertex> v;
    v.reserve(lines.size() * 2);
    for (const auto& ln : lines)
    {
        v.push_back({ ToXM(ln.a), { 0, 0, 1 }, ln.color });
        v.push_back({ ToXM(ln.b), { 0, 0, 1 }, ln.color });
    }
    SetObject(gfx, XMMatrixIdentity(), Color(1, 1, 1), 2.0f, false, false);
    gfx.Context()->OMSetBlendState(m_bsAlpha.Get(), nullptr, 0xffffffff);
    DrawDynamic(gfx, v, D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
    gfx.Context()->OMSetBlendState(m_bsOpaque.Get(), nullptr, 0xffffffff);
}

void SceneRenderer::DrawSpheres(Graphics& gfx, Scenario& scene, const Camera& camera, RenderOptions& options)
{
    auto* ctx = gfx.Context();
    const float w = static_cast<float>(gfx.Width()), h = static_cast<float>(gfx.Height());
    const Terrain& terrain = scene.terrain;
    const float radius = 0.018f;

    // Visible area: intersect the screen corner rays with the default ground plane.
    float minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
    bool ok = true;
    const float cornersX[4] = { 0, w, w, 0 }, cornersY[4] = { 0, 0, h, h };
    for (int i = 0; i < 4; ++i)
    {
        Ray r = camera.ScreenRay(cornersX[i], cornersY[i], w, h);
        if (r.dir.z > -0.05f)
        {
            ok = false;
            break;
        }
        float t = (Terrain::kDefaultHeight - r.origin.z) / r.dir.z;
        V3 p = r.origin + r.dir * t;
        minX = std::min(minX, p.x); maxX = std::max(maxX, p.x);
        minY = std::min(minY, p.y); maxY = std::max(maxY, p.y);
    }
    if (!ok)
    {
        minX = camera.position.x - 30; maxX = camera.position.x + 30;
        minY = camera.position.y - 30; maxY = camera.position.y + 30;
    }
    int ix0 = static_cast<int>(std::floor(minX / Terrain::kSpacing)) - 1, ix1 = static_cast<int>(std::ceil(maxX / Terrain::kSpacing)) + 1;
    int iy0 = static_cast<int>(std::floor(minY / Terrain::kSpacing)) - 1, iy1 = static_cast<int>(std::ceil(maxY / Terrain::kSpacing)) + 1;
    int64_t total = static_cast<int64_t>(ix1 - ix0 + 1) * (iy1 - iy0 + 1);

    std::vector<SphereInstance> inst;
    const XMFLOAT4 normal = Color(1, 1, 1, 0.45f), selected = Color(1.0f, 0.85f, 0.1f, 0.95f);
    options.vertexSpheresTooMany = total > kMaxSphereInstances;
    if (!options.vertexSpheresTooMany)
    {
        inst.reserve(static_cast<size_t>(total));
        for (int iy = iy0; iy <= iy1; ++iy)
            for (int ix = ix0; ix <= ix1; ++ix)
            {
                bool sel = options.selection && options.selection->count(Terrain::Key(ix, iy));
                inst.push_back({ { ix * Terrain::kSpacing, iy * Terrain::kSpacing, terrain.Get(ix, iy), radius },
                    sel ? selected : normal });
            }
    }
    else if (options.selection)
    {
        // Too many to draw: show only the selected vertices (enlarged so they remain visible).
        float r = std::max(radius, (camera.position.z - Terrain::kDefaultHeight) * 0.002f);
        for (auto k : *options.selection)
        {
            if (inst.size() >= kMaxSphereInstances)
                break;
            int ix, iy;
            Terrain::Unkey(k, ix, iy);
            inst.push_back({ { ix * Terrain::kSpacing, iy * Terrain::kSpacing, terrain.Get(ix, iy), r }, selected });
        }
    }
    if (inst.empty())
        return;

    if (inst.size() > m_instanceCapacity)
    {
        m_instanceCapacity = static_cast<UINT>(std::max<size_t>(inst.size(), 4096));
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = m_instanceCapacity * sizeof(SphereInstance);
        d.Usage = D3D11_USAGE_DYNAMIC;
        d.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        m_instanceVB.Reset();
        if (FAILED(gfx.Device()->CreateBuffer(&d, nullptr, &m_instanceVB)))
        {
            m_instanceCapacity = 0;
            return;
        }
    }
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(m_instanceVB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m)))
        return;
    memcpy(m.pData, inst.data(), inst.size() * sizeof(SphereInstance));
    ctx->Unmap(m_instanceVB.Get(), 0);

    SetObject(gfx, XMMatrixIdentity(), Color(1, 1, 1), 0.0f, false, false);
    ID3D11Buffer* vbs[2] = { m_sphereVB.Get(), m_instanceVB.Get() };
    UINT strides[2] = { sizeof(StaticVertex), sizeof(SphereInstance) };
    UINT offsets[2] = { 0, 0 };
    ctx->IASetVertexBuffers(0, 2, vbs, strides, offsets);
    ctx->IASetIndexBuffer(m_sphereIB.Get(), DXGI_FORMAT_R16_UINT, 0);
    ctx->IASetInputLayout(m_sphereIL.Get());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(m_sphereVS.Get(), nullptr, 0);
    ctx->OMSetBlendState(m_bsAlpha.Get(), nullptr, 0xffffffff);
    ctx->DrawIndexedInstanced(m_sphereIndexCount, static_cast<UINT>(inst.size()), 0, 0, 0);
    ctx->OMSetBlendState(m_bsOpaque.Get(), nullptr, 0xffffffff);
}

void SceneRenderer::Render(Graphics& gfx, Scenario& scene, ModelLibrary& library, const Camera& camera,
    RenderOptions& options)
{
    auto* ctx = gfx.Context();
    SetFrame(gfx, camera, scene.lighting, options.showGrid, options.time);
    ID3D11Buffer* cbs[3] = { m_frameCB.Get(), m_objectCB.Get(), m_skinCB.Get() };
    ctx->VSSetConstantBuffers(0, 3, cbs);
    ctx->PSSetConstantBuffers(0, 3, cbs);
    ctx->PSSetShader(m_ps.Get(), nullptr, 0);
    ID3D11SamplerState* samp = m_sampler.Get();
    ctx->PSSetSamplers(0, 1, &samp);
    ctx->RSSetState(m_rsNoCull.Get());
    ctx->OMSetBlendState(m_bsOpaque.Get(), nullptr, 0xffffffff);
    ctx->OMSetDepthStencilState(m_dsDefault.Get(), 0);

    DrawTerrain(gfx, scene, camera, options.simplifiedTerrain);

    // Roads and paths (decal depth bias keeps them above the terrain).
    BuildRoadMesh(gfx, scene);
    if (m_roadVB && m_roadVertexCount)
    {
        ctx->RSSetState(m_rsDecal.Get());
        SetObject(gfx, XMMatrixIdentity(), Color(1, 1, 1), 0.0f, false, false);
        UINT stride = sizeof(StaticVertex), offset = 0;
        ID3D11Buffer* vb = m_roadVB.Get();
        ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
        ctx->IASetInputLayout(m_staticIL.Get());
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(m_staticVS.Get(), nullptr, 0);
        ctx->Draw(m_roadVertexCount, 0);
        ctx->RSSetState(m_rsNoCull.Get());
    }

    DrawObjects(gfx, scene, library, camera);

    if (options.ghostModel)
        DrawModel(gfx, library, *options.ghostModel,
            ObjectWorld(options.ghostPosition, options.ghostHeadingDegrees * kDegToRad), -1, 0, 0.55f);

    if (options.showVertexSpheres)
    {
        ctx->OMSetDepthStencilState(m_dsNoWrite.Get(), 0);
        DrawSpheres(gfx, scene, camera, options);
        ctx->OMSetDepthStencilState(m_dsDefault.Get(), 0);
    }

    // Transparent water plane at elevation 0.
    {
        ctx->OMSetDepthStencilState(m_dsNoWrite.Get(), 0);
        ctx->OMSetBlendState(m_bsAlpha.Get(), nullptr, 0xffffffff);
        SetObject(gfx, XMMatrixIdentity(), Color(1, 1, 1), 0.0f, false, false);
        const float e = camera.farZ, cx = camera.position.x, cy = camera.position.y;
        XMFLOAT3 up{ 0, 0, 1 };
        XMFLOAT4 water = Color(0.16f, 0.42f, 0.85f, 0.45f);
        std::vector<StaticVertex> quad = {
            { { cx - e, cy - e, 0 }, up, water }, { { cx + e, cy - e, 0 }, up, water }, { { cx + e, cy + e, 0 }, up, water },
            { { cx - e, cy - e, 0 }, up, water }, { { cx + e, cy + e, 0 }, up, water }, { { cx - e, cy + e, 0 }, up, water },
        };
        DrawDynamic(gfx, quad, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->OMSetBlendState(m_bsOpaque.Get(), nullptr, 0xffffffff);
        ctx->OMSetDepthStencilState(m_dsDefault.Get(), 0);
    }

    // Overlay lines (collider outlines, road previews).
    std::vector<LineSegment> lines = options.lines;
    for (size_t i = 0; i < scene.objects.size(); ++i)
    {
        bool highlighted = std::find(options.highlightedObjects.begin(), options.highlightedObjects.end(),
                               static_cast<int>(i)) != options.highlightedObjects.end();
        if (highlighted)
            AddColliderLines(scene.objects[i], lines, Color(1.0f, 0.85f, 0.1f, 1.0f));
        else if (options.showAllColliders && scene.objects[i].settings.collider)
            AddColliderLines(scene.objects[i], lines, Color(0.3f, 1.0f, 0.4f, 0.6f));
    }
    ctx->OMSetDepthStencilState(m_dsNoWrite.Get(), 0);
    DrawLines(gfx, lines);
    ctx->OMSetDepthStencilState(m_dsDefault.Get(), 0);

    ID3D11ShaderResourceView* nullSrv = nullptr;
    ctx->PSSetShaderResources(0, 1, &nullSrv);
}

void SceneRenderer::RenderModelOnly(Graphics& gfx, ModelLibrary& library, ModelDef& def, const Camera& camera,
    FXMMATRIX world, const Lighting& lighting, int animation, float animTime)
{
    auto* ctx = gfx.Context();
    SetFrame(gfx, camera, lighting, false, animTime);
    ID3D11Buffer* cbs[3] = { m_frameCB.Get(), m_objectCB.Get(), m_skinCB.Get() };
    ctx->VSSetConstantBuffers(0, 3, cbs);
    ctx->PSSetConstantBuffers(0, 3, cbs);
    ctx->PSSetShader(m_ps.Get(), nullptr, 0);
    ID3D11SamplerState* samp = m_sampler.Get();
    ctx->PSSetSamplers(0, 1, &samp);
    ctx->RSSetState(m_rsNoCull.Get());
    ctx->OMSetDepthStencilState(m_dsDefault.Get(), 0);
    DrawModel(gfx, library, def, world, animation, animTime, 1.0f);
}
