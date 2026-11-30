// Height field terrain. Vertices lie on a grid spaced 0.1 m apart. Undefined areas are grass at 2 m elevation.
// Storage is sparse: only 64x64-vertex chunks that have been edited are allocated.
#pragma once
#include "pch.h"
#include "MathUtil.h"

class Terrain
{
public:
    static constexpr float kSpacing = 0.1f;
    static constexpr float kDefaultHeight = 2.0f;
    static constexpr float kMinHeight = -20.0f;
    static constexpr float kMaxHeight = 50.0f;
    static constexpr int kChunkSize = 64; // vertices per chunk side

    using VertexKey = int64_t;
    static VertexKey Key(int ix, int iy)
    {
        return (static_cast<int64_t>(ix) << 32) | static_cast<uint32_t>(iy);
    }
    static void Unkey(VertexKey k, int& ix, int& iy)
    {
        ix = static_cast<int>(k >> 32);
        iy = static_cast<int>(static_cast<uint32_t>(k & 0xffffffff));
    }
    static int FloorDiv(int a, int b) { return (a >= 0) ? a / b : -((-a + b - 1) / b); }

    struct Chunk
    {
        int cx = 0, cy = 0;
        std::vector<float> heights; // kChunkSize * kChunkSize, row major (y * size + x)
        uint32_t version = 1;
    };

    // (old height, new height) for every vertex changed by an edit.
    using ChangeSet = std::unordered_map<VertexKey, std::pair<float, float>>;

    void Clear();
    float Get(int ix, int iy) const;
    void Set(int ix, int iy, float h);

    // Interpolated surface height at a world position.
    float HeightAt(float x, float y) const;
    float HeightAt(V2 p) const { return HeightAt(p.x, p.y); }
    V3 NormalAt(float x, float y) const;
    bool Raycast(const Ray& ray, float maxDistance, V3& hit) const;

    // Raises/lowers the selection by delta, optionally cascading slope limits outward.
    void Adjust(const std::vector<VertexKey>& selection, float delta, bool sloping, float maxSlope, ChangeSet& changes);
    // Sets the selection to the default elevation.
    void Reset(const std::vector<VertexKey>& selection, bool sloping, float maxSlope, ChangeSet& changes);
    // Applies one side of a change set (used for undo/redo).
    void ApplyChanges(const ChangeSet& changes, bool useNew);
    // Fills a rectangular world area with an elevation (used by hand-authored scenarios).
    void FillRegion(float x0, float y0, float x1, float y1, float elevation, float edgeSlope);

    const std::unordered_map<int64_t, Chunk>& Chunks() const { return m_chunks; }
    uint64_t Revision() const { return m_revision; }

    json ToJson() const;
    void FromJson(const json& j);

    static V2 VertexPosition(int ix, int iy) { return { ix * kSpacing, iy * kSpacing }; }
    static int ToGrid(float v) { return static_cast<int>(std::floor(v / kSpacing + 0.5f)); }

private:
    Chunk* FindChunk(int cx, int cy);
    const Chunk* FindChunk(int cx, int cy) const;
    Chunk& GetOrCreateChunk(int cx, int cy);
    void SetTracked(int ix, int iy, float h, ChangeSet& changes);
    void CascadeSlopes(const std::vector<VertexKey>& fixed, float maxSlope, ChangeSet& changes);

    std::unordered_map<int64_t, Chunk> m_chunks;
    uint64_t m_revision = 1;
};
