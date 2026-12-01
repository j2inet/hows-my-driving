// Scenario data: terrain, roads, placed objects and lighting. Saved as JSON in *.scenario files.
#pragma once
#include "pch.h"
#include "MathUtil.h"
#include "Model.h"
#include "Roads.h"
#include "Terrain.h"

struct Lighting
{
    V3 ambientColor{ 1.0f, 1.0f, 1.0f };
    float ambientIntensity = 0.38f;
    V3 lightPosition{ -150.0f, -250.0f, 400.0f };
    V3 lightColor{ 1.0f, 0.97f, 0.9f };
    float lightIntensity = 1.0f;
    float lightRange = 3000.0f;

    json ToJson() const;
    void FromJson(const json& j);
};

// Per-object state used by the motion functions while the simulation runs.
struct MotionState
{
    int road = -1;        // road currently followed
    int direction = 1;    // +1 = drawn direction, -1 = against it
    int lane = 0;
    float along = 0;
    float force = 0;      // current drive force (N)
    float preferredSpeed = 0; // e.g. the walker's chosen speed (m/s)
    float sinkDepth = 0;
    bool initialized = false;
};

struct SceneObject
{
    // Persistent data
    std::string id;
    std::string model;        // model GUID or text id
    V3 position;              // origin position (meters)
    float headingDegrees = 0; // 0 = facing +X (east), counter-clockwise
    ObjectSettings settings;

    // Runtime data (not saved)
    ModelDef* def = nullptr;
    V2 velocity;
    float speed = 0;          // signed speed along the heading (m/s)
    float heading = 0;        // radians
    MotionState motion;
    int animation = -1;
    float animationTime = 0;
    bool controlled = false;
    int sirenHandle = 0;
    float pitch = 0;          // radians, nose up positive (ground tilt)
    float roll = 0;           // radians, left side up positive (ground tilt)
    float verticalSpeed = 0;  // m/s, positive up (physics-interactive objects on the ground)
    bool airborne = false;    // launched off the ground by vertical momentum; falls at 9.81 m/s^2

    void ResetRuntime();
    json ToJson() const;
    static SceneObject FromJson(const json& j);
};

class Scenario
{
public:
    std::string id;
    std::wstring title;
    fs::path filePath;          // empty for a new unsaved scenario
    bool fromUserFolder = false;

    Terrain terrain;
    RoadNetwork roads;
    std::vector<SceneObject> objects;
    Lighting lighting;
    V3 cameraStart{ 0, 0, 10 }; // x, y, height above the default ground

    void Clear();
    bool Load(const fs::path& path, ModelLibrary& library);
    bool Save(const fs::path& path);
    json ToJson() const;
    void FromJson(const json& j, ModelLibrary& library);
    void ResolveModels(ModelLibrary& library);

    // Height of the surface (terrain or road, whichever is higher) at a point.
    float SurfaceHeight(V2 p) const;

    // Reads only the title of a scenario file (for listings).
    static bool ReadSummary(const fs::path& path, std::wstring& title, std::string& id);
};
