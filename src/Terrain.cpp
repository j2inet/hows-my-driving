#include "pch.h"
#include "Terrain.h"
#include "Base64.h"

void Terrain::Clear()
{
    m_chunks.clear();
    ++m_revision;
}

Terrain::Chunk* Terrain::FindChunk(int cx, int cy)
{
    auto it = m_chunks.find(Key(cx, cy));
    return it == m_chunks.end() ? nullptr : &it->second;
}

const Terrain::Chunk* Terrain::FindChunk(int cx, int cy) const
{
    auto it = m_chunks.find(Key(cx, cy));
    return it == m_chunks.end() ? nullptr : &it->second;
}

Terrain::Chunk& Terrain::GetOrCreateChunk(int cx, int cy)
{
    auto key = Key(cx, cy);
    auto it = m_chunks.find(key);
    if (it != m_chunks.end())
        return it->second;
    Chunk c;
    c.cx = cx;
    c.cy = cy;
    c.heights.assign(kChunkSize * kChunkSize, kDefaultHeight);
    return m_chunks.emplace(key, std::move(c)).first->second;
}

float Terrain::Get(int ix, int iy) const
{
    int cx = FloorDiv(ix, kChunkSize), cy = FloorDiv(iy, kChunkSize);
    const Chunk* c = FindChunk(cx, cy);
    if (!c)
        return kDefaultHeight;
    return c->heights[(iy - cy * kChunkSize) * kChunkSize + (ix - cx * kChunkSize)];
}

void Terrain::Set(int ix, int iy, float h)
{
    h = Clamp(h, kMinHeight, kMaxHeight);
    int cx = FloorDiv(ix, kChunkSize), cy = FloorDiv(iy, kChunkSize);
    Chunk* c = FindChunk(cx, cy);
    if (!c)
    {
        if (h == kDefaultHeight)
            return;
        c = &GetOrCreateChunk(cx, cy);
    }
    int lx = ix - cx * kChunkSize, ly = iy - cy * kChunkSize;
    float& slot = c->heights[ly * kChunkSize + lx];
    if (slot == h)
        return;
    slot = h;
    ++c->version;
    // Chunk meshes include the first row/column of the next chunk, so neighbours sharing this vertex must rebuild.
    if (lx == 0)
        if (Chunk* n = FindChunk(cx - 1, cy)) ++n->version;
    if (ly == 0)
        if (Chunk* n = FindChunk(cx, cy - 1)) ++n->version;
    if (lx == 0 && ly == 0)
        if (Chunk* n = FindChunk(cx - 1, cy - 1)) ++n->version;
    ++m_revision;
}

float Terrain::HeightAt(float x, float y) const
{
    if (m_chunks.empty())
        return kDefaultHeight;
    float gx = x / kSpacing, gy = y / kSpacing;
    int ix = static_cast<int>(std::floor(gx)), iy = static_cast<int>(std::floor(gy));
    float fx = gx - ix, fy = gy - iy;
    float h00 = Get(ix, iy), h10 = Get(ix + 1, iy), h01 = Get(ix, iy + 1), h11 = Get(ix + 1, iy + 1);
    // Match the triangulation used by the mesh (diagonal from (0,0) to (1,1)).
    if (fx > fy)
        return h00 + (h10 - h00) * fx + (h11 - h10) * fy;
    return h00 + (h11 - h01) * fx + (h01 - h00) * fy;
}

V3 Terrain::NormalAt(float x, float y) const
{
    const float e = kSpacing;
    float hl = HeightAt(x - e, y), hr = HeightAt(x + e, y);
    float hd = HeightAt(x, y - e), hu = HeightAt(x, y + e);
    return Normalize(V3(hl - hr, hd - hu, 2 * e));
}

bool Terrain::Raycast(const Ray& ray, float maxDistance, V3& hit) const
{
    const V3 d = Normalize(ray.dir);
    if (m_chunks.empty())
    {
        if (std::fabs(d.z) < 1e-6f)
            return false;
        float t = (kDefaultHeight - ray.origin.z) / d.z;
        if (t < 0 || t > maxDistance)
            return false;
        hit = ray.origin + d * t;
        return true;
    }
    // Clip the ray against the slab that can contain terrain.
    float t0 = 0, t1 = maxDistance;
    if (std::fabs(d.z) > 1e-6f)
    {
        float a = (kMaxHeight + 0.5f - ray.origin.z) / d.z;
        float b = (kMinHeight - 0.5f - ray.origin.z) / d.z;
        if (a > b) std::swap(a, b);
        t0 = std::max(t0, a);
        t1 = std::min(t1, b);
    }
    else if (ray.origin.z > kMaxHeight || ray.origin.z < kMinHeight)
        return false;
    if (t0 > t1)
        return false;

    auto above = [&](float t) {
        V3 p = ray.origin + d * t;
        return p.z > HeightAt(p.x, p.y);
    };
    float prev = t0;
    if (!above(prev))
    {
        hit = ray.origin + d * prev;
        return true;
    }
    float t = t0;
    while (t < t1)
    {
        float step = std::max(0.03f, t * 0.004f);
        t = std::min(t + step, t1);
        if (!above(t))
        {
            float lo = prev, hi = t;
            for (int i = 0; i < 20; ++i)
            {
                float mid = (lo + hi) * 0.5f;
                if (above(mid)) lo = mid; else hi = mid;
            }
            hit = ray.origin + d * hi;
            return true;
        }
        prev = t;
    }
    return false;
}

void Terrain::SetTracked(int ix, int iy, float h, ChangeSet& changes)
{
    h = Clamp(h, kMinHeight, kMaxHeight);
    float old = Get(ix, iy);
    if (old == h)
        return;
    auto key = Key(ix, iy);
    auto it = changes.find(key);
    if (it == changes.end())
        changes.emplace(key, std::make_pair(old, h));
    else
        it->second.second = h;
    Set(ix, iy, h);
}

void Terrain::CascadeSlopes(const std::vector<VertexKey>& fixedList, float maxSlope, ChangeSet& changes)
{
    // Breadth-first relaxation: every vertex outside the selection is moved by the minimum amount needed to keep
    // the slope to each processed neighbour within maxSlope (rise / run). The adjustment propagates outward.
    std::unordered_set<VertexKey> fixed(fixedList.begin(), fixedList.end());
    std::deque<VertexKey> queue(fixedList.begin(), fixedList.end());
    const int dx[8] = { 1, -1, 0, 0, 1, 1, -1, -1 };
    const int dy[8] = { 0, 0, 1, -1, 1, -1, 1, -1 };
    const float run[8] = { 1, 1, 1, 1, 1.41421356f, 1.41421356f, 1.41421356f, 1.41421356f };
    size_t guard = 0;
    const size_t kMaxIterations = 40'000'000;
    while (!queue.empty() && guard++ < kMaxIterations)
    {
        VertexKey k = queue.front();
        queue.pop_front();
        int ix, iy;
        Unkey(k, ix, iy);
        float h = Get(ix, iy);
        for (int i = 0; i < 8; ++i)
        {
            int nx = ix + dx[i], ny = iy + dy[i];
            VertexKey nk = Key(nx, ny);
            if (fixed.count(nk))
                continue;
            float limit = maxSlope * kSpacing * run[i];
            float hn = Get(nx, ny);
            float target = hn;
            if (hn > h + limit)
                target = h + limit;
            else if (hn < h - limit)
                target = h - limit;
            if (std::fabs(target - hn) > 1e-5f)
            {
                SetTracked(nx, ny, target, changes);
                queue.push_back(nk);
            }
        }
    }
}

void Terrain::Adjust(const std::vector<VertexKey>& selection, float delta, bool sloping, float maxSlope,
    ChangeSet& changes)
{
    for (auto k : selection)
    {
        int ix, iy;
        Unkey(k, ix, iy);
        SetTracked(ix, iy, Get(ix, iy) + delta, changes);
    }
    if (sloping && maxSlope > 0)
        CascadeSlopes(selection, maxSlope, changes);
}

void Terrain::Reset(const std::vector<VertexKey>& selection, bool sloping, float maxSlope, ChangeSet& changes)
{
    for (auto k : selection)
    {
        int ix, iy;
        Unkey(k, ix, iy);
        SetTracked(ix, iy, kDefaultHeight, changes);
    }
    if (sloping && maxSlope > 0)
        CascadeSlopes(selection, maxSlope, changes);
}

void Terrain::ApplyChanges(const ChangeSet& changes, bool useNew)
{
    for (const auto& [k, v] : changes)
    {
        int ix, iy;
        Unkey(k, ix, iy);
        Set(ix, iy, useNew ? v.second : v.first);
    }
}

void Terrain::FillRegion(float x0, float y0, float x1, float y1, float elevation, float edgeSlope)
{
    if (x0 > x1) std::swap(x0, x1);
    if (y0 > y1) std::swap(y0, y1);
    std::vector<VertexKey> sel;
    for (int iy = ToGrid(y0); iy <= ToGrid(y1); ++iy)
        for (int ix = ToGrid(x0); ix <= ToGrid(x1); ++ix)
            sel.push_back(Key(ix, iy));
    ChangeSet changes;
    for (auto k : sel)
    {
        int ix, iy;
        Unkey(k, ix, iy);
        SetTracked(ix, iy, elevation, changes);
    }
    if (edgeSlope > 0)
        CascadeSlopes(sel, edgeSlope, changes);
}

json Terrain::ToJson() const
{
    json j;
    j["spacing"] = kSpacing;
    j["defaultElevation"] = kDefaultHeight;
    json chunks = json::array();
    for (const auto& [key, c] : m_chunks)
    {
        bool allDefault = std::all_of(c.heights.begin(), c.heights.end(), [](float h) { return h == kDefaultHeight; });
        if (allDefault)
            continue;
        json cj;
        cj["cx"] = c.cx;
        cj["cy"] = c.cy;
        cj["size"] = kChunkSize;
        cj["heights"] = Base64::Encode(reinterpret_cast<const uint8_t*>(c.heights.data()), c.heights.size() * sizeof(float));
        chunks.push_back(cj);
    }
    j["chunks"] = chunks;
    return j;
}

void Terrain::FromJson(const json& j)
{
    Clear();
    if (!j.is_object())
        return;
    // Hand-authored rectangular regions: { "x0", "y0", "x1", "y1", "elevation", "edgeSlope" }
    if (j.contains("regions"))
    {
        for (const auto& r : j["regions"])
            FillRegion(r.value("x0", 0.0f), r.value("y0", 0.0f), r.value("x1", 0.0f), r.value("y1", 0.0f),
                r.value("elevation", kDefaultHeight), r.value("edgeSlope", 0.0f));
    }
    // Packed chunks written by the editor (little-endian float32, base64).
    if (j.contains("chunks"))
    {
        for (const auto& cj : j["chunks"])
        {
            if (cj.value("size", kChunkSize) != kChunkSize)
                continue;
            std::vector<uint8_t> bytes = Base64::Decode(cj.value("heights", std::string()));
            if (bytes.size() != kChunkSize * kChunkSize * sizeof(float))
                continue;
            Chunk& c = GetOrCreateChunk(cj.value("cx", 0), cj.value("cy", 0));
            memcpy(c.heights.data(), bytes.data(), bytes.size());
            for (auto& h : c.heights)
                h = std::isfinite(h) ? Clamp(h, kMinHeight, kMaxHeight) : kDefaultHeight;
            ++c.version;
        }
    }
    // Individual vertices: [ix, iy, height]
    if (j.contains("vertices"))
    {
        for (const auto& v : j["vertices"])
            if (v.is_array() && v.size() >= 3)
                Set(v[0].get<int>(), v[1].get<int>(), v[2].get<float>());
    }
    ++m_revision;
}
