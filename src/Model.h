// Model descriptors (one JSON file per model) and animated glTF/GLB visuals.
#pragma once
#include "pch.h"
#include "MathUtil.h"

class Graphics;

// A rectangular solid collider in object space (Z-up: +X forward, +Y left, +Z up).
struct BoxCollider
{
    V3 center;
    V3 size{ 1, 1, 1 };
    float yawDegrees = 0;
};

struct ObjectSettings
{
    float mass = 1000.0f;           // kg
    float maxForce = 5000.0f;       // N
    float maxTurnRate = 2.0f;       // degrees of heading change per meter travelled (0 = instant)
    float lateralGrip = 10000.0f;   // N
    std::string behavior = "stationary";
    bool collider = true;
    bool physicsInteractive = false;
    bool userControllable = false;
    bool sinkable = false;

    json ToJson() const;
    void FromJson(const json& j);
};

// ------------------------------------------------------------------------------------------------
// glTF visual
// ------------------------------------------------------------------------------------------------
struct ModelVertex
{
    DirectX::XMFLOAT3 position;
    DirectX::XMFLOAT3 normal;
    DirectX::XMFLOAT2 uv;
    uint16_t joints[4];
    DirectX::XMFLOAT4 weights;
};

class GltfModel
{
public:
    static constexpr int kMaxJoints = 128;

    bool Load(Graphics& gfx, const fs::path& path);

    int AnimationCount() const { return static_cast<int>(m_animations.size()); }
    int FindAnimation(const std::string& name) const;
    const std::string& AnimationName(int i) const { return m_animations[i].name; }
    float AnimationDuration(int i) const { return i >= 0 && i < AnimationCount() ? m_animations[i].duration : 0.0f; }

    // Evaluates node global transforms (model space) for an animation (-1 = rest pose) at a time in seconds.
    void Evaluate(int animation, float time, std::vector<DirectX::XMFLOAT4X4>& globals) const;

    struct Primitive
    {
        ComPtr<ID3D11Buffer> vb;
        ComPtr<ID3D11Buffer> ib;
        UINT indexCount = 0;
        int material = -1;
        bool skinned = false;
    };
    struct Mesh
    {
        std::vector<Primitive> primitives;
    };
    struct Material
    {
        DirectX::XMFLOAT4 baseColor{ 1, 1, 1, 1 };
        ComPtr<ID3D11ShaderResourceView> texture;
        bool blend = false;
    };
    struct Skin
    {
        std::vector<int> joints;
        std::vector<DirectX::XMFLOAT4X4> inverseBind;
    };
    struct Node
    {
        int parent = -1;
        int mesh = -1;
        int skin = -1;
        DirectX::XMFLOAT3 t{ 0, 0, 0 };
        DirectX::XMFLOAT4 r{ 0, 0, 0, 1 };
        DirectX::XMFLOAT3 s{ 1, 1, 1 };
        bool hasMatrix = false;
        DirectX::XMFLOAT4X4 matrix{};
    };

    const std::vector<Node>& Nodes() const { return m_nodes; }
    const std::vector<Mesh>& Meshes() const { return m_meshes; }
    const std::vector<Material>& Materials() const { return m_materials; }
    const std::vector<Skin>& Skins() const { return m_skins; }
    const std::vector<int>& NodeOrder() const { return m_order; }
    // Bounds of the rest pose in glTF space.
    DirectX::XMFLOAT3 BoundsMin() const { return m_boundsMin; }
    DirectX::XMFLOAT3 BoundsMax() const { return m_boundsMax; }

private:
    struct Channel
    {
        int node = -1;
        int path = 0; // 0 = translation, 1 = rotation, 2 = scale
        bool step = false;
        std::vector<float> times;
        std::vector<float> values; // 3 or 4 floats per key
    };
    struct Animation
    {
        std::string name;
        float duration = 0;
        std::vector<Channel> channels;
    };

    std::vector<Node> m_nodes;
    std::vector<int> m_order; // parents before children
    std::vector<Mesh> m_meshes;
    std::vector<Material> m_materials;
    std::vector<Skin> m_skins;
    std::vector<Animation> m_animations;
    DirectX::XMFLOAT3 m_boundsMin{ 0, 0, 0 }, m_boundsMax{ 0, 0, 0 };
};

// ------------------------------------------------------------------------------------------------
// Model descriptor
// ------------------------------------------------------------------------------------------------
struct ModelDef
{
    std::string id;        // GUID
    std::string textId;    // e.g. "vehicle.car.sedan"
    std::string nameKey;   // string table key or literal name
    std::string category;
    fs::path jsonPath;
    fs::path visualPath;
    fs::path iconPath;
    bool fromUserFolder = false;

    float scale = 1.0f;
    bool yUp = true;
    float yawOffsetDegrees = 0.0f;
    std::vector<BoxCollider> colliders;
    ObjectSettings defaults;
    std::string movingAnimation;
    std::string stationaryAnimation;
    std::string autoAnimation; // always plays, even when the simulation is paused
    bool tiltWithGround = false; // pitch/roll to follow the slope under the object (default: vehicles)
    // Suspension (physics-interactive objects on the ground).
    float suspensionFrequency = 3.0f; // natural frequency in Hz (lower = softer)
    float suspensionDamping = 0.7f;   // damping ratio (1 = critically damped)
    float suspensionTravel = 0.05f;   // maximum compression in metres before the bump stop
    std::map<std::string, std::string> sounds; // "horn" / "siren" -> effect name

    // Lazily loaded visual and runtime data.
    std::shared_ptr<GltfModel> visual;
    bool visualFailed = false;
    float boundingRadius = 1.0f;
    float length = 1.0f; // extent along +X (forward)
    float width = 1.0f;

    std::wstring DisplayName() const;
    // Transform from glTF model space to object space (scale + axis conversion + yaw offset).
    DirectX::XMMATRIX ModelToObject() const;
    void ComputeExtents();
};

class ModelLibrary
{
public:
    // Loads every *.json model descriptor found in <root>\models of each asset root. Later roots override ids.
    void Scan(const std::vector<fs::path>& assetRoots);
    const std::vector<std::shared_ptr<ModelDef>>& All() const { return m_models; }
    // Lookup by GUID or text id.
    ModelDef* Find(const std::string& idOrTextId) const;
    // Loads the glTF for a model if needed. Returns nullptr when the visual cannot be loaded.
    GltfModel* GetVisual(Graphics& gfx, ModelDef& def);

private:
    std::vector<std::shared_ptr<ModelDef>> m_models;
    std::unordered_map<std::string, ModelDef*> m_byId;
};
