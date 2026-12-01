// Runs objects while the editor is in play mode: motion functions, momentum, lateral grip, colliders.
#pragma once
#include "pch.h"
#include "Scene.h"

struct Neighbor
{
    SceneObject* object = nullptr;
    float distance = 0;
};

enum class AltitudeMode
{
    Surface, // follow the terrain / road surface
    Water,   // float at elevation 0 (sinks when the object is sinkable)
    Air,     // hold a height above the ground
};

// Everything a motion function can see and the decisions it returns.
struct MotionContext
{
    SceneObject& self;
    Scenario& scene;
    float dt;
    const std::vector<Neighbor>& neighbors; // other objects within 50 meters
    std::mt19937& rng;

    // Outputs
    float force = 0;            // drive force along the heading in newtons (physics-interactive objects)
    bool brakeOnly = true;      // negative force only slows the object; it never reverses it
    float targetSpeed = 0;      // desired speed in m/s (objects without physics)
    bool hasHeading = false;
    float desiredHeading = 0;   // radians
    float curvature = 0;        // additional heading change in radians per meter travelled
    AltitudeMode altitude = AltitudeMode::Surface;
    float airHeight = 40.0f;
};

using MotionFunction = std::function<void(MotionContext&)>;

struct CollisionEvent
{
    V3 position;
    float impulse = 0; // relative speed along the contact normal (m/s)
};

struct ControlInput
{
    float forward = 0;  // 0..1 (right trigger)
    float backward = 0; // 0..1 (left trigger)
    float steer = 0;    // -1 (left) .. 1 (right)
};

class Simulation
{
public:
    Simulation();

    void Register(const std::string& name, MotionFunction fn);
    std::vector<std::string> BehaviorNames() const;

    // Prepares runtime state from the scenario's starting state.
    void Begin(Scenario& scene);
    // Advances by dt seconds. 'controlled' is the index of the user-controlled object (-1 for none).
    void Step(Scenario& scene, float dt, int controlled, const ControlInput& input);

    // Tilts an object to the slope of the ground under its footprint (only models with tiltWithGround).
    // When 'grounded' is false (flying, floating) the object eases back to level. dt <= 0 snaps immediately.
    static void UpdateTilt(SceneObject& o, const Scenario& scene, bool grounded, float dt);
    // Picks animations ("moving"/"stationary") and advances animation clocks.
    static void UpdateAnimations(Scenario& scene, class Graphics& gfx, class ModelLibrary& lib, float dt, bool simulating);

    std::vector<CollisionEvent>& Collisions() { return m_collisions; }
    float Time() const { return m_time; }

private:
    void Integrate(SceneObject& o, MotionContext& ctx, Scenario& scene, float dt, bool userControlled,
        const ControlInput& input);
    void ResolveCollisions(Scenario& scene);
    // Vertical motion for physics-interactive objects on the ground: a spring-damper suspension over the
    // wheelbase-averaged ground; launches off crests, falls at 9.81 m/s^2 while airborne. Returns the elevation.
    float IntegrateVertical(SceneObject& o, const Scenario& scene, V2 pos, float ground, float dt);

    std::map<std::string, MotionFunction> m_functions;
    std::mt19937 m_rng{ 12345 };
    std::vector<CollisionEvent> m_collisions;
    std::set<std::pair<size_t, size_t>> m_contacts;
    float m_time = 0;
};
