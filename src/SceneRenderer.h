// Draws a scenario with Direct3D 11: terrain (with adaptive grid), water plane, roads, models, editor overlays.
#pragma once
#include "pch.h"
#include "Camera.h"
#include "Scene.h"

class Graphics;
class ModelLibrary;

struct StaticVertex
{
    DirectX::XMFLOAT3 position;
    DirectX::XMFLOAT3 normal;
    DirectX::XMFLOAT4 color;
};

struct LineSegment
{
    V3 a, b;
    DirectX::XMFLOAT4 color;
};

struct RenderOptions
{
    bool showGrid = true;
    bool simplifiedTerrain = false;        // draw the merged (coplanar-simplified) terrain mesh (play mode)
    bool showVertexSpheres = false;
    const std::unordered_set<Terrain::VertexKey>* selection = nullptr;
    std::vector<int> highlightedObjects;   // drawn with collider outlines
    bool showAllColliders = false;
    // Preview model placed at the cursor (object placement mode)
    ModelDef* ghostModel = nullptr;
    V3 ghostPosition;
    float ghostHeadingDegrees = 0;
    std::vector<LineSegment> lines;        // extra overlay lines (road previews, selection rectangles...)
    float time = 0;
    bool vertexSpheresTooMany = false;     // output: true when zoomed out too far to show every vertex
};

struct TerrainSimplifyStats
{
    size_t chunks = 0;
    size_t fullTriangles = 0;   // triangles in the editing mesh
    size_t mergedTriangles = 0; // triangles after merging coplanar cells
};

class SceneRenderer
{
public:
    // Builds (or reuses) the play-mode terrain mesh in which coplanar grid cells are merged into single polygons.
    TerrainSimplifyStats PrepareSimplifiedTerrain(Graphics& gfx, const Scenario& scene);
    bool Initialize(Graphics& gfx);
    void Render(Graphics& gfx, Scenario& scene, ModelLibrary& library, const Camera& camera, RenderOptions& options);
    // Renders a single model (used by the title screen backdrop).
    void RenderModelOnly(Graphics& gfx, ModelLibrary& library, ModelDef& def, const Camera& camera,
        DirectX::FXMMATRIX world, const Lighting& lighting, int animation, float animTime);

private:
    struct FrameCB
    {
        DirectX::XMFLOAT4X4 viewProj;
        DirectX::XMFLOAT4 cameraPos;
        DirectX::XMFLOAT4 ambient;
        DirectX::XMFLOAT4 lightPos;
        DirectX::XMFLOAT4 lightColor;
        DirectX::XMFLOAT4 grid;
        DirectX::XMFLOAT4 misc;
    };
    struct ObjectCB
    {
        DirectX::XMFLOAT4X4 world;
        DirectX::XMFLOAT4 baseColor;
        DirectX::XMFLOAT4 flags;
    };
    struct TerrainVertex
    {
        DirectX::XMFLOAT3 position;
        DirectX::XMFLOAT3 normal;
    };
    struct ChunkMesh
    {
        uint32_t version = 0;
        ComPtr<ID3D11Buffer> vb;
        bool used = false;
    };

    bool Compile(Graphics& gfx, const char* vsSource, const D3D11_INPUT_ELEMENT_DESC* layout, UINT count,
        ComPtr<ID3D11VertexShader>& vs, ComPtr<ID3D11InputLayout>& il);
    void SetFrame(Graphics& gfx, const Camera& camera, const Lighting& lighting, bool grid, float time);
    void SetObject(Graphics& gfx, DirectX::FXMMATRIX world, DirectX::XMFLOAT4 color, float mode, bool textured,
        bool skinned);
    void DrawTerrain(Graphics& gfx, Scenario& scene, const Camera& camera, bool simplified);
    static void SimplifyChunk(const Terrain& terrain, const Terrain::Chunk& chunk, std::vector<TerrainVertex>& verts,
        std::vector<uint32_t>& indices);
    void BuildRoadMesh(Graphics& gfx, Scenario& scene);
    void DrawObjects(Graphics& gfx, Scenario& scene, ModelLibrary& library, const Camera& camera);
    void DrawModel(Graphics& gfx, ModelLibrary& library, ModelDef& def, DirectX::FXMMATRIX objectWorld,
        int animation, float animTime, float alpha);
    void DrawSpheres(Graphics& gfx, Scenario& scene, const Camera& camera, RenderOptions& options);
    void DrawLines(Graphics& gfx, const std::vector<LineSegment>& lines);
    void DrawDynamic(Graphics& gfx, const std::vector<StaticVertex>& verts, D3D11_PRIMITIVE_TOPOLOGY topo);
    void AddColliderLines(const SceneObject& o, std::vector<LineSegment>& lines, DirectX::XMFLOAT4 color);

    ComPtr<ID3D11PixelShader> m_ps;
    ComPtr<ID3D11VertexShader> m_staticVS, m_terrainVS, m_modelVS, m_sphereVS;
    ComPtr<ID3D11InputLayout> m_staticIL, m_terrainIL, m_modelIL, m_sphereIL;
    ComPtr<ID3D11Buffer> m_frameCB, m_objectCB, m_skinCB;
    ComPtr<ID3D11SamplerState> m_sampler;
    ComPtr<ID3D11RasterizerState> m_rsNoCull, m_rsDecal;
    ComPtr<ID3D11DepthStencilState> m_dsDefault, m_dsStencilWrite, m_dsStencilTest, m_dsNoWrite;
    ComPtr<ID3D11BlendState> m_bsOpaque, m_bsAlpha;

    ComPtr<ID3D11Buffer> m_chunkIB;
    UINT m_chunkIndexCount = 0;
    std::unordered_map<int64_t, ChunkMesh> m_chunkMeshes;

    // Play-mode terrain: every edited chunk simplified and packed into one buffer (one draw call).
    ComPtr<ID3D11Buffer> m_simpleVB, m_simpleIB;
    UINT m_simpleIndexCount = 0;
    uint64_t m_simpleRevision = 0;
    const Terrain* m_simpleTerrain = nullptr;
    TerrainSimplifyStats m_simpleStats;

    ComPtr<ID3D11Buffer> m_roadVB;
    UINT m_roadVertexCount = 0;
    uint64_t m_roadTerrainRev = 0, m_roadRev = 0;

    ComPtr<ID3D11Buffer> m_dynamicVB;
    UINT m_dynamicCapacity = 0;

    ComPtr<ID3D11Buffer> m_sphereVB, m_sphereIB, m_instanceVB;
    UINT m_sphereIndexCount = 0, m_instanceCapacity = 0;

    std::vector<DirectX::XMFLOAT4X4> m_globals;
};
