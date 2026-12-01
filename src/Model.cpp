#include "pch.h"
#include "Model.h"
#include "Graphics.h"
#include "Localization.h"
#include "Paths.h"
#include "../third_party/cgltf/cgltf.h"

using namespace DirectX;

// ------------------------------------------------------------------------------------------------
// ObjectSettings
// ------------------------------------------------------------------------------------------------
json ObjectSettings::ToJson() const
{
    return json{ { "mass", mass }, { "maxForce", maxForce }, { "maxTurnRate", maxTurnRate },
        { "lateralGrip", lateralGrip }, { "behavior", behavior }, { "collider", collider },
        { "physicsInteractive", physicsInteractive }, { "userControllable", userControllable },
        { "sinkable", sinkable } };
}

void ObjectSettings::FromJson(const json& j)
{
    if (!j.is_object())
        return;
    mass = std::max(0.1f, j.value("mass", mass));
    maxForce = std::max(0.0f, j.value("maxForce", maxForce));
    maxTurnRate = std::max(0.0f, j.value("maxTurnRate", maxTurnRate));
    lateralGrip = std::max(0.0f, j.value("lateralGrip", lateralGrip));
    behavior = j.value("behavior", j.value("behaviour", behavior));
    collider = j.value("collider", collider);
    physicsInteractive = j.value("physicsInteractive", physicsInteractive);
    userControllable = j.value("userControllable", userControllable);
    sinkable = j.value("sinkable", sinkable);
}

// ------------------------------------------------------------------------------------------------
// glTF loading
// ------------------------------------------------------------------------------------------------
namespace
{
    cgltf_result ReadFileUtf8(const cgltf_memory_options*, const cgltf_file_options*, const char* path, cgltf_size* size,
        void** data)
    {
        std::vector<uint8_t> bytes;
        if (!Paths::ReadFileBytes(fs::path(Paths::ToWide(path)), bytes))
            return cgltf_result_file_not_found;
        void* mem = malloc(bytes.size() ? bytes.size() : 1);
        if (!mem)
            return cgltf_result_out_of_memory;
        if (!bytes.empty())
            memcpy(mem, bytes.data(), bytes.size());
        *size = bytes.size();
        *data = mem;
        return cgltf_result_success;
    }

    void ReleaseFile(const cgltf_memory_options*, const cgltf_file_options*, void* data) { free(data); }

    XMMATRIX NodeLocal(const XMFLOAT3& t, const XMFLOAT4& r, const XMFLOAT3& s)
    {
        return XMMatrixScaling(s.x, s.y, s.z) * XMMatrixRotationQuaternion(XMLoadFloat4(&r)) *
               XMMatrixTranslation(t.x, t.y, t.z);
    }

    // glTF matrices are column major with column vectors; DirectXMath uses row vectors, so the same 16 floats
    // read in order form the correct row-vector matrix.
    XMFLOAT4X4 FromGltfMatrix(const float* m)
    {
        XMFLOAT4X4 out;
        memcpy(&out, m, sizeof(float) * 16);
        return out;
    }
}

int GltfModel::FindAnimation(const std::string& name) const
{
    if (name.empty())
        return -1;
    for (size_t i = 0; i < m_animations.size(); ++i)
        if (m_animations[i].name == name)
            return static_cast<int>(i);
    for (size_t i = 0; i < m_animations.size(); ++i)
        if (_stricmp(m_animations[i].name.c_str(), name.c_str()) == 0)
            return static_cast<int>(i);
    return -1;
}

bool GltfModel::Load(Graphics& gfx, const fs::path& path)
{
    cgltf_options options{};
    options.file.read = ReadFileUtf8;
    options.file.release = ReleaseFile;
    cgltf_data* data = nullptr;
    std::string utf8 = Paths::ToUtf8(path.wstring());
    if (cgltf_parse_file(&options, utf8.c_str(), &data) != cgltf_result_success)
        return false;
    std::unique_ptr<cgltf_data, decltype(&cgltf_free)> guard(data, &cgltf_free);
    if (cgltf_load_buffers(&options, data, utf8.c_str()) != cgltf_result_success)
        return false;

    ID3D11Device* device = gfx.Device();
    const fs::path folder = path.parent_path();

    // Textures (decoded once per image).
    std::vector<ComPtr<ID3D11ShaderResourceView>> images(data->images_count);
    for (cgltf_size i = 0; i < data->images_count; ++i)
    {
        const cgltf_image& img = data->images[i];
        std::vector<uint8_t> encoded;
        if (img.buffer_view && img.buffer_view->buffer->data)
        {
            const uint8_t* p = static_cast<const uint8_t*>(img.buffer_view->buffer->data) + img.buffer_view->offset;
            encoded.assign(p, p + img.buffer_view->size);
        }
        else if (img.uri)
        {
            std::string uri = img.uri;
            if (uri.rfind("data:", 0) == 0)
            {
                size_t comma = uri.find(',');
                if (comma != std::string::npos)
                {
                    size_t chars = uri.size() - comma - 1;
                    size_t padding = 0;
                    while (padding < 2 && chars > padding && uri[uri.size() - 1 - padding] == '=')
                        ++padding;
                    size_t len = chars * 3 / 4 - padding;
                    void* out = nullptr;
                    if (len > 0 && cgltf_load_buffer_base64(&options, len, uri.c_str() + comma + 1, &out) ==
                                       cgltf_result_success && out)
                    {
                        encoded.assign(static_cast<uint8_t*>(out), static_cast<uint8_t*>(out) + len);
                        free(out);
                    }
                }
            }
            else
            {
                std::vector<char> buf(uri.begin(), uri.end());
                buf.push_back(0);
                cgltf_decode_uri(buf.data());
                Paths::ReadFileBytes(folder / fs::path(Paths::ToWide(buf.data())), encoded);
            }
        }
        if (!encoded.empty())
        {
            std::vector<uint8_t> rgba;
            UINT w = 0, h = 0;
            if (gfx.DecodeImageRGBA(encoded.data(), encoded.size(), rgba, w, h))
                images[i] = gfx.CreateTextureRGBA(rgba.data(), w, h, true);
        }
    }

    // Materials.
    m_materials.resize(data->materials_count);
    for (cgltf_size i = 0; i < data->materials_count; ++i)
    {
        const cgltf_material& m = data->materials[i];
        Material& out = m_materials[i];
        if (m.has_pbr_metallic_roughness)
        {
            const auto& pbr = m.pbr_metallic_roughness;
            out.baseColor = { pbr.base_color_factor[0], pbr.base_color_factor[1], pbr.base_color_factor[2],
                pbr.base_color_factor[3] };
            if (pbr.base_color_texture.texture && pbr.base_color_texture.texture->image)
                out.texture = images[pbr.base_color_texture.texture->image - data->images];
        }
        else if (m.has_pbr_specular_glossiness)
        {
            const auto& sg = m.pbr_specular_glossiness;
            out.baseColor = { sg.diffuse_factor[0], sg.diffuse_factor[1], sg.diffuse_factor[2], sg.diffuse_factor[3] };
            if (sg.diffuse_texture.texture && sg.diffuse_texture.texture->image)
                out.texture = images[sg.diffuse_texture.texture->image - data->images];
        }
        out.blend = m.alpha_mode == cgltf_alpha_mode_blend;
    }

    // Meshes.
    m_meshes.resize(data->meshes_count);
    for (cgltf_size mi = 0; mi < data->meshes_count; ++mi)
    {
        const cgltf_mesh& mesh = data->meshes[mi];
        for (cgltf_size pi = 0; pi < mesh.primitives_count; ++pi)
        {
            const cgltf_primitive& prim = mesh.primitives[pi];
            if (prim.type != cgltf_primitive_type_triangles)
                continue;
            const cgltf_accessor *pos = nullptr, *nrm = nullptr, *uv = nullptr, *jnt = nullptr, *wgt = nullptr;
            for (cgltf_size a = 0; a < prim.attributes_count; ++a)
            {
                const auto& attr = prim.attributes[a];
                switch (attr.type)
                {
                case cgltf_attribute_type_position: pos = attr.data; break;
                case cgltf_attribute_type_normal: nrm = attr.data; break;
                case cgltf_attribute_type_texcoord: if (attr.index == 0) uv = attr.data; break;
                case cgltf_attribute_type_joints: if (attr.index == 0) jnt = attr.data; break;
                case cgltf_attribute_type_weights: if (attr.index == 0) wgt = attr.data; break;
                default: break;
                }
            }
            if (!pos || pos->count == 0)
                continue;
            std::vector<ModelVertex> verts(pos->count);
            for (cgltf_size v = 0; v < pos->count; ++v)
            {
                ModelVertex& mv = verts[v];
                cgltf_accessor_read_float(pos, v, &mv.position.x, 3);
                mv.normal = { 0, 1, 0 };
                if (nrm)
                    cgltf_accessor_read_float(nrm, v, &mv.normal.x, 3);
                mv.uv = { 0, 0 };
                if (uv)
                    cgltf_accessor_read_float(uv, v, &mv.uv.x, 2);
                cgltf_uint j[4] = { 0, 0, 0, 0 };
                if (jnt)
                    cgltf_accessor_read_uint(jnt, v, j, 4);
                for (int k = 0; k < 4; ++k)
                    mv.joints[k] = static_cast<uint16_t>(std::min<cgltf_uint>(j[k], kMaxJoints - 1));
                mv.weights = { 1, 0, 0, 0 };
                if (wgt)
                {
                    cgltf_accessor_read_float(wgt, v, &mv.weights.x, 4);
                    float sum = mv.weights.x + mv.weights.y + mv.weights.z + mv.weights.w;
                    if (sum > 1e-6f)
                    {
                        mv.weights.x /= sum; mv.weights.y /= sum; mv.weights.z /= sum; mv.weights.w /= sum;
                    }
                    else
                        mv.weights = { 1, 0, 0, 0 };
                }
            }
            std::vector<uint32_t> indices;
            if (prim.indices)
            {
                indices.resize(prim.indices->count);
                for (cgltf_size k = 0; k < prim.indices->count; ++k)
                    indices[k] = static_cast<uint32_t>(cgltf_accessor_read_index(prim.indices, k));
            }
            else
            {
                indices.resize(pos->count);
                for (cgltf_size k = 0; k < pos->count; ++k)
                    indices[k] = static_cast<uint32_t>(k);
            }
            if (!nrm)
            {
                // Compute flat-ish normals when the file has none.
                for (auto& vtx : verts)
                    vtx.normal = { 0, 0, 0 };
                for (size_t k = 0; k + 2 < indices.size(); k += 3)
                {
                    XMVECTOR a = XMLoadFloat3(&verts[indices[k]].position);
                    XMVECTOR b = XMLoadFloat3(&verts[indices[k + 1]].position);
                    XMVECTOR c = XMLoadFloat3(&verts[indices[k + 2]].position);
                    XMVECTOR n = XMVector3Cross(b - a, c - a);
                    for (int q = 0; q < 3; ++q)
                    {
                        XMVECTOR cur = XMLoadFloat3(&verts[indices[k + q]].normal);
                        XMStoreFloat3(&verts[indices[k + q]].normal, cur + n);
                    }
                }
                for (auto& vtx : verts)
                    XMStoreFloat3(&vtx.normal, XMVector3Normalize(XMLoadFloat3(&vtx.normal)));
            }

            Primitive p;
            D3D11_BUFFER_DESC bd{};
            bd.ByteWidth = static_cast<UINT>(verts.size() * sizeof(ModelVertex));
            bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            bd.Usage = D3D11_USAGE_IMMUTABLE;
            D3D11_SUBRESOURCE_DATA init{ verts.data() };
            if (FAILED(device->CreateBuffer(&bd, &init, &p.vb)))
                continue;
            bd.ByteWidth = static_cast<UINT>(indices.size() * sizeof(uint32_t));
            bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
            init.pSysMem = indices.data();
            if (FAILED(device->CreateBuffer(&bd, &init, &p.ib)))
                continue;
            p.indexCount = static_cast<UINT>(indices.size());
            p.material = prim.material ? static_cast<int>(prim.material - data->materials) : -1;
            p.skinned = jnt != nullptr && wgt != nullptr;
            m_meshes[mi].primitives.push_back(std::move(p));
        }
    }

    // Nodes.
    m_nodes.resize(data->nodes_count);
    for (cgltf_size i = 0; i < data->nodes_count; ++i)
    {
        const cgltf_node& n = data->nodes[i];
        Node& out = m_nodes[i];
        out.parent = n.parent ? static_cast<int>(n.parent - data->nodes) : -1;
        out.mesh = n.mesh ? static_cast<int>(n.mesh - data->meshes) : -1;
        out.skin = n.skin ? static_cast<int>(n.skin - data->skins) : -1;
        if (n.has_translation)
            out.t = { n.translation[0], n.translation[1], n.translation[2] };
        if (n.has_rotation)
            out.r = { n.rotation[0], n.rotation[1], n.rotation[2], n.rotation[3] };
        if (n.has_scale)
            out.s = { n.scale[0], n.scale[1], n.scale[2] };
        if (n.has_matrix)
        {
            out.hasMatrix = true;
            out.matrix = FromGltfMatrix(n.matrix);
        }
    }
    // Topological order (parents first).
    m_order.clear();
    std::function<void(int)> visit = [&](int idx) {
        m_order.push_back(idx);
        const cgltf_node& n = data->nodes[idx];
        for (cgltf_size c = 0; c < n.children_count; ++c)
            visit(static_cast<int>(n.children[c] - data->nodes));
    };
    for (cgltf_size i = 0; i < data->nodes_count; ++i)
        if (!data->nodes[i].parent)
            visit(static_cast<int>(i));

    // Skins.
    m_skins.resize(data->skins_count);
    for (cgltf_size i = 0; i < data->skins_count; ++i)
    {
        const cgltf_skin& s = data->skins[i];
        Skin& out = m_skins[i];
        for (cgltf_size j = 0; j < s.joints_count && j < kMaxJoints; ++j)
        {
            out.joints.push_back(static_cast<int>(s.joints[j] - data->nodes));
            XMFLOAT4X4 ib;
            XMStoreFloat4x4(&ib, XMMatrixIdentity());
            if (s.inverse_bind_matrices)
            {
                float m[16];
                cgltf_accessor_read_float(s.inverse_bind_matrices, j, m, 16);
                ib = FromGltfMatrix(m);
            }
            out.inverseBind.push_back(ib);
        }
    }

    // Animations.
    for (cgltf_size i = 0; i < data->animations_count; ++i)
    {
        const cgltf_animation& a = data->animations[i];
        Animation anim;
        anim.name = a.name ? a.name : ("animation" + std::to_string(i));
        for (cgltf_size c = 0; c < a.channels_count; ++c)
        {
            const cgltf_animation_channel& ch = a.channels[c];
            if (!ch.target_node || !ch.sampler)
                continue;
            Channel out;
            out.node = static_cast<int>(ch.target_node - data->nodes);
            int comps = 3;
            switch (ch.target_path)
            {
            case cgltf_animation_path_type_translation: out.path = 0; break;
            case cgltf_animation_path_type_rotation: out.path = 1; comps = 4; break;
            case cgltf_animation_path_type_scale: out.path = 2; break;
            default: continue; // morph weights are not supported
            }
            const cgltf_animation_sampler* s = ch.sampler;
            out.step = s->interpolation == cgltf_interpolation_type_step;
            bool cubic = s->interpolation == cgltf_interpolation_type_cubic_spline;
            out.times.resize(s->input->count);
            for (cgltf_size k = 0; k < s->input->count; ++k)
                cgltf_accessor_read_float(s->input, k, &out.times[k], 1);
            out.values.resize(s->input->count * comps);
            for (cgltf_size k = 0; k < s->input->count; ++k)
            {
                // Cubic spline outputs are (in-tangent, value, out-tangent); use the value (linear approximation).
                cgltf_size src = cubic ? k * 3 + 1 : k;
                cgltf_accessor_read_float(s->output, src, &out.values[k * comps], comps);
            }
            if (!out.times.empty())
                anim.duration = std::max(anim.duration, out.times.back());
            anim.channels.push_back(std::move(out));
        }
        m_animations.push_back(std::move(anim));
    }

    // Rest pose bounds.
    std::vector<XMFLOAT4X4> globals;
    Evaluate(-1, 0, globals);
    XMVECTOR bmin = XMVectorReplicate(1e30f), bmax = XMVectorReplicate(-1e30f);
    bool any = false;
    for (cgltf_size i = 0; i < data->nodes_count; ++i)
    {
        const cgltf_node& n = data->nodes[i];
        if (!n.mesh)
            continue;
        XMMATRIX g = n.skin ? XMMatrixIdentity() : XMLoadFloat4x4(&globals[i]);
        for (cgltf_size p = 0; p < n.mesh->primitives_count; ++p)
        {
            for (cgltf_size a = 0; a < n.mesh->primitives[p].attributes_count; ++a)
            {
                const auto& attr = n.mesh->primitives[p].attributes[a];
                if (attr.type != cgltf_attribute_type_position || !attr.data->has_min || !attr.data->has_max)
                    continue;
                for (int c = 0; c < 8; ++c)
                {
                    XMVECTOR corner = XMVectorSet(c & 1 ? attr.data->max[0] : attr.data->min[0],
                        c & 2 ? attr.data->max[1] : attr.data->min[1], c & 4 ? attr.data->max[2] : attr.data->min[2], 1);
                    XMVECTOR w = XMVector3TransformCoord(corner, g);
                    bmin = XMVectorMin(bmin, w);
                    bmax = XMVectorMax(bmax, w);
                    any = true;
                }
            }
        }
    }
    if (any)
    {
        XMStoreFloat3(&m_boundsMin, bmin);
        XMStoreFloat3(&m_boundsMax, bmax);
    }
    return true;
}

void GltfModel::Evaluate(int animation, float time, std::vector<XMFLOAT4X4>& globals) const
{
    const size_t n = m_nodes.size();
    std::vector<XMFLOAT3> t(n), s(n);
    std::vector<XMFLOAT4> r(n);
    for (size_t i = 0; i < n; ++i)
    {
        t[i] = m_nodes[i].t;
        r[i] = m_nodes[i].r;
        s[i] = m_nodes[i].s;
    }
    if (animation >= 0 && animation < AnimationCount())
    {
        const Animation& anim = m_animations[animation];
        float tt = anim.duration > 0 ? std::fmod(std::max(0.0f, time), anim.duration) : 0.0f;
        for (const Channel& ch : anim.channels)
        {
            if (ch.times.empty() || ch.node < 0 || ch.node >= static_cast<int>(n))
                continue;
            const int comps = ch.path == 1 ? 4 : 3;
            size_t k1 = std::upper_bound(ch.times.begin(), ch.times.end(), tt) - ch.times.begin();
            size_t k0 = k1 == 0 ? 0 : k1 - 1;
            k1 = std::min(k1, ch.times.size() - 1);
            float f = 0;
            if (k1 != k0 && !ch.step)
            {
                float span = ch.times[k1] - ch.times[k0];
                f = span > 1e-6f ? Clamp((tt - ch.times[k0]) / span, 0.0f, 1.0f) : 0.0f;
            }
            const float* a = &ch.values[k0 * comps];
            const float* b = &ch.values[k1 * comps];
            if (ch.path == 1)
            {
                XMVECTOR qa = XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(a));
                XMVECTOR qb = XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(b));
                XMStoreFloat4(&r[ch.node], XMQuaternionNormalize(XMQuaternionSlerp(qa, qb, f)));
            }
            else
            {
                XMFLOAT3 v{ a[0] + (b[0] - a[0]) * f, a[1] + (b[1] - a[1]) * f, a[2] + (b[2] - a[2]) * f };
                (ch.path == 0 ? t : s)[ch.node] = v;
            }
        }
    }
    globals.resize(n);
    for (int idx : m_order)
    {
        const Node& node = m_nodes[idx];
        XMMATRIX local = node.hasMatrix ? XMLoadFloat4x4(&node.matrix) : NodeLocal(t[idx], r[idx], s[idx]);
        if (node.parent >= 0)
            local = local * XMLoadFloat4x4(&globals[node.parent]);
        XMStoreFloat4x4(&globals[idx], local);
    }
}

// ------------------------------------------------------------------------------------------------
// ModelDef
// ------------------------------------------------------------------------------------------------
std::wstring ModelDef::DisplayName() const
{
    if (Loc().Has(nameKey))
        return Loc().Get(nameKey);
    return Paths::ToWide(nameKey.empty() ? textId : nameKey);
}

XMMATRIX ModelDef::ModelToObject() const
{
    XMMATRIX axis = yUp ? XMMATRIX(1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1) : XMMatrixIdentity();
    return XMMatrixScaling(scale, scale, scale) * axis * XMMatrixRotationZ(yawOffsetDegrees * kDegToRad);
}

void ModelDef::ComputeExtents()
{
    float minX = 0, maxX = 0, minY = 0, maxY = 0, radius = 0.5f;
    bool any = false;
    for (const auto& c : colliders)
    {
        float hx = c.size.x * 0.5f, hy = c.size.y * 0.5f, hz = c.size.z * 0.5f;
        float r = std::sqrt(hx * hx + hy * hy);
        minX = any ? std::min(minX, c.center.x - r) : c.center.x - r;
        maxX = any ? std::max(maxX, c.center.x + r) : c.center.x + r;
        minY = any ? std::min(minY, c.center.y - r) : c.center.y - r;
        maxY = any ? std::max(maxY, c.center.y + r) : c.center.y + r;
        radius = std::max(radius, std::sqrt(c.center.x * c.center.x + c.center.y * c.center.y) +
                                      std::sqrt(hx * hx + hy * hy + hz * hz));
        any = true;
    }
    if (!any && visual)
    {
        XMMATRIX m = ModelToObject();
        XMFLOAT3 bmin = visual->BoundsMin(), bmax = visual->BoundsMax();
        XMVECTOR lo = XMVectorReplicate(1e30f), hi = XMVectorReplicate(-1e30f);
        for (int c = 0; c < 8; ++c)
        {
            XMVECTOR p = XMVector3TransformCoord(
                XMVectorSet(c & 1 ? bmax.x : bmin.x, c & 2 ? bmax.y : bmin.y, c & 4 ? bmax.z : bmin.z, 1), m);
            lo = XMVectorMin(lo, p);
            hi = XMVectorMax(hi, p);
        }
        XMFLOAT3 l, h;
        XMStoreFloat3(&l, lo);
        XMStoreFloat3(&h, hi);
        minX = l.x; maxX = h.x; minY = l.y; maxY = h.y;
        radius = std::max(radius, XMVectorGetX(XMVector3Length(XMVectorMax(XMVectorAbs(lo), XMVectorAbs(hi)))));
        any = true;
    }
    if (!any)
    {
        minX = minY = -0.5f;
        maxX = maxY = 0.5f;
    }
    // Colliders are axis aligned in object space; use the exact extents when none are rotated.
    if (!colliders.empty() && std::all_of(colliders.begin(), colliders.end(), [](const BoxCollider& c) { return c.yawDegrees == 0; }))
    {
        minX = minY = 1e30f;
        maxX = maxY = -1e30f;
        for (const auto& c : colliders)
        {
            minX = std::min(minX, c.center.x - c.size.x * 0.5f);
            maxX = std::max(maxX, c.center.x + c.size.x * 0.5f);
            minY = std::min(minY, c.center.y - c.size.y * 0.5f);
            maxY = std::max(maxY, c.center.y + c.size.y * 0.5f);
        }
    }
    length = maxX - minX;
    width = maxY - minY;
    boundingRadius = radius;
}

// ------------------------------------------------------------------------------------------------
// ModelLibrary
// ------------------------------------------------------------------------------------------------
static V3 ReadV3(const json& j, V3 def)
{
    if (j.is_array() && j.size() >= 3)
        return { j[0].get<float>(), j[1].get<float>(), j[2].get<float>() };
    if (j.is_object())
        return { j.value("x", def.x), j.value("y", def.y), j.value("z", def.z) };
    return def;
}

void ModelLibrary::Scan(const std::vector<fs::path>& assetRoots)
{
    m_models.clear();
    m_byId.clear();
    std::error_code ec;
    fs::path userAssets = fs::weakly_canonical(Paths::UserAssets(), ec);
    for (const auto& root : assetRoots)
    {
        fs::path folder = root / L"models";
        if (!fs::exists(folder, ec))
            continue;
        bool isUser = fs::weakly_canonical(root, ec) == userAssets;
        for (auto& entry : fs::recursive_directory_iterator(folder, ec))
        {
            if (!entry.is_regular_file() || _wcsicmp(entry.path().extension().c_str(), L".json") != 0)
                continue;
            json j;
            if (!Paths::ReadJsonFile(entry.path(), j) || !j.is_object() || !j.contains("visual"))
                continue;
            auto def = std::make_shared<ModelDef>();
            def->jsonPath = entry.path();
            def->fromUserFolder = isUser;
            def->id = j.value("id", Paths::NewGuid());
            def->textId = j.value("textId", Paths::ToUtf8(entry.path().stem().wstring()));
            def->nameKey = j.value("name", def->textId);
            def->category = j.value("category", std::string("misc"));
            fs::path dir = entry.path().parent_path();
            def->visualPath = dir / fs::path(Paths::ToWide(j.value("visual", std::string())));
            if (j.contains("icon"))
                def->iconPath = dir / fs::path(Paths::ToWide(j.value("icon", std::string())));
            def->scale = j.value("scale", 1.0f);
            std::string up = j.value("upAxis", std::string("y"));
            def->yUp = !(up == "z" || up == "Z");
            def->yawOffsetDegrees = j.value("yawOffsetDegrees", 0.0f);
            if (j.contains("colliders"))
            {
                for (const auto& c : j["colliders"])
                {
                    BoxCollider bc;
                    bc.center = ReadV3(c.value("center", json()), V3(0, 0, 0.5f));
                    bc.size = ReadV3(c.value("size", json()), V3(1, 1, 1));
                    bc.yawDegrees = c.value("yawDegrees", 0.0f);
                    def->colliders.push_back(bc);
                }
            }
            def->defaults.FromJson(j.value("defaults", json::object()));
            if (j.contains("animationNames"))
            {
                const auto& a = j["animationNames"];
                def->movingAnimation = a.value("moving", std::string());
                def->stationaryAnimation = a.value("stationary", a.value("stopped", std::string()));
            }
            def->autoAnimation = j.value("autoAnimation", std::string());
            def->tiltWithGround = j.value("tiltWithGround", def->category == "vehicles");
            {
                // Vehicles default to a soft road-car suspension; other objects are nearly rigid.
                const bool vehicle = def->category == "vehicles";
                json susp = j.value("suspension", json::object());
                def->suspensionFrequency = std::clamp(susp.value("frequency", vehicle ? 1.5f : 3.0f), 0.3f, 10.0f);
                def->suspensionDamping = std::clamp(susp.value("damping", vehicle ? 0.45f : 0.7f), 0.0f, 3.0f);
                def->suspensionTravel = std::clamp(susp.value("travel", vehicle ? 0.15f : 0.05f), 0.0f, 2.0f);
            }
            if (j.contains("sounds") && j["sounds"].is_object())
                for (auto& [k, v] : j["sounds"].items())
                    if (v.is_string())
                        def->sounds[k] = v.get<std::string>();
            def->ComputeExtents();

            // Later roots (the user folder) override models with the same id or text id.
            for (auto it = m_models.begin(); it != m_models.end();)
            {
                if ((*it)->id == def->id || (*it)->textId == def->textId)
                    it = m_models.erase(it);
                else
                    ++it;
            }
            m_models.push_back(def);
        }
    }
    std::stable_sort(m_models.begin(), m_models.end(),
        [](const auto& a, const auto& b) { return a->category < b->category; });
    for (auto& m : m_models)
    {
        m_byId[m->id] = m.get();
        m_byId[m->textId] = m.get();
    }
}

ModelDef* ModelLibrary::Find(const std::string& idOrTextId) const
{
    auto it = m_byId.find(idOrTextId);
    return it == m_byId.end() ? nullptr : it->second;
}

GltfModel* ModelLibrary::GetVisual(Graphics& gfx, ModelDef& def)
{
    if (def.visual)
        return def.visual.get();
    if (def.visualFailed)
        return nullptr;
    auto model = std::make_shared<GltfModel>();
    if (!model->Load(gfx, def.visualPath))
    {
        def.visualFailed = true;
        OutputDebugStringW((L"Failed to load model visual: " + def.visualPath.wstring() + L"\n").c_str());
        return nullptr;
    }
    def.visual = model;
    if (def.colliders.empty())
        def.ComputeExtents();
    return def.visual.get();
}
