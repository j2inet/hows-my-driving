#include "pch.h"
#include "Simulation.h"
#include "Graphics.h"

namespace
{
    constexpr float kGravity = 9.81f;
    constexpr float kNeighborRadius = 50.0f;

    float MoveToward(float v, float target, float maxDelta)
    {
        if (v < target)
            return std::min(target, v + maxDelta);
        return std::max(target, v - maxDelta);
    }

    float ForwardSpeed(const SceneObject& o) { return Dot(o.velocity, FromAngle(o.heading)); }

    // Generic controller used by the walk, swim and fly functions: push toward a target speed.
    void SpeedControl(MotionContext& ctx, float target)
    {
        auto& o = ctx.self;
        ctx.targetSpeed = target;
        float v = ForwardSpeed(o);
        float m = o.settings.mass;
        float f = m * (target - v) / 0.8f;
        // Help overcome rolling resistance and drag so the target is actually reached.
        if (target > 0)
            f += m * kGravity * 0.012f + 0.35f * v * std::fabs(v);
        ctx.force = Clamp(f, -o.settings.maxForce, o.settings.maxForce);
    }

    // Distance to the closest object ahead in roughly the same path (bumper to bumper).
    float GapAhead(const MotionContext& ctx)
    {
        const auto& o = ctx.self;
        V2 pos = o.position.xy();
        V2 fwd = FromAngle(o.heading);
        float selfLen = o.def ? o.def->length : 4.0f;
        float selfWidth = o.def ? o.def->width : 2.0f;
        float gap = 1e9f;
        for (const auto& n : ctx.neighbors)
        {
            const SceneObject& other = *n.object;
            if (!other.settings.collider)
                continue;
            V2 rel = other.position.xy() - pos;
            float ahead = Dot(rel, fwd);
            if (ahead <= 0)
                continue;
            float otherLen = other.def ? other.def->length : 4.0f;
            float otherWidth = other.def ? other.def->width : 2.0f;
            float lateral = std::fabs(Cross(fwd, rel));
            if (lateral > (selfWidth + otherWidth) * 0.5f + 0.3f)
                continue;
            float g = ahead - (selfLen + otherLen) * 0.5f;
            gap = std::min(gap, std::max(0.0f, g));
        }
        return gap;
    }

    // Follows a lane of the road network. Shared by "drive", "walk" and "swim".
    // Returns false if the object is not on a matching road.
    bool FollowRoad(MotionContext& ctx, int filter, bool allowAcquire, float& speedLimit)
    {
        auto& o = ctx.self;
        auto& m = o.motion;
        auto& network = ctx.scene.roads;
        const auto& roads = network.Roads();
        V2 pos = o.position.xy();
        V2 fwd = FromAngle(o.heading);

        auto matches = [filter](const Road& r) {
            return r.IsWalkway() ? (filter & RoadNetwork::Walkways) != 0 : (filter & RoadNetwork::Vehicles) != 0;
        };
        bool valid = m.road >= 0 && m.road < static_cast<int>(roads.size()) && matches(roads[m.road]);
        if (valid)
        {
            RoadHit h = network.Project(m.road, pos);
            if (h.distance > roads[m.road].Width() * 0.5f + 6.0f)
                valid = false; // knocked off the road
            else
                m.along = h.along;
        }
        if (!valid)
        {
            m.road = -1;
            if (!allowAcquire)
                return false;
            RoadHit hit;
            if (!network.IsOnRoad(pos, filter, &hit))
                return false;
            const Road& r = roads[hit.road];
            int dir = (r.type == RoadType::OneWay || Dot(hit.tangent, fwd) >= 0) ? 1 : -1;
            int best = 0;
            float bestDist = 1e9f;
            for (int lane = 0; lane < r.LaneCount(dir); ++lane)
            {
                float d = std::fabs(r.LaneOffset(dir, lane) - hit.lateral);
                if (d < bestDist)
                {
                    bestDist = d;
                    best = lane;
                }
            }
            m.road = hit.road;
            m.direction = dir;
            m.lane = best;
            m.along = hit.along;
        }

        const Road* r = &roads[m.road];
        float speed = std::fabs(ForwardSpeed(o));
        float look = r->IsWalkway() ? 1.5f : std::max(5.0f, speed * 1.2f);
        float target = m.along + m.direction * look;
        speedLimit = r->speedKph / 3.6f;

        bool pastEnd = target > r->length || target < 0;
        if (pastEnd)
        {
            V2 endPt = m.direction > 0 ? r->points.back() : r->points.front();
            float distToEnd = Length(endPt - pos);
            if (distToEnd < std::max(r->IsWalkway() ? 1.0f : 3.0f, speed * 0.4f))
            {
                auto conns = network.ConnectionsAt(endPt, m.road, r->IsWalkway() ? 2.0f : 4.0f, filter);
                // A closed loop (end point on its own start) continues onto itself.
                V2 otherEnd = m.direction > 0 ? r->points.front() : r->points.back();
                if (Length(otherEnd - endPt) <= (r->IsWalkway() ? 2.0f : 4.0f))
                    conns.emplace_back(m.road, m.direction);
                if (!conns.empty())
                {
                    // Prefer the straightest continuation, with a little randomness at forks.
                    V2 travel;
                    network.PointAt(m.road, m.direction > 0 ? r->length : 0, &travel);
                    travel = travel * static_cast<float>(m.direction);
                    std::vector<std::pair<float, std::pair<int, int>>> scored;
                    for (auto& c : conns)
                    {
                        const Road& nr = roads[c.first];
                        V2 t;
                        network.PointAt(c.first, c.second > 0 ? 0 : nr.length, &t);
                        t = t * static_cast<float>(c.second);
                        std::uniform_real_distribution<float> jitter(0.0f, 0.6f);
                        scored.push_back({ Dot(travel, t) + jitter(ctx.rng), c });
                    }
                    std::sort(scored.begin(), scored.end(), [](auto& a, auto& b) { return a.first > b.first; });
                    auto next = scored.front().second;
                    const Road& nr = roads[next.first];
                    m.road = next.first;
                    m.direction = next.second;
                    m.lane = std::min(m.lane, nr.LaneCount(m.direction) - 1);
                    m.along = m.direction > 0 ? 0.0f : nr.length;
                    r = &nr;
                    target = m.along + m.direction * look;
                    speedLimit = r->speedKph / 3.6f;
                }
                else if (r->type != RoadType::OneWay)
                {
                    // Dead end on a two-way road or path: turn around into the opposite lane.
                    m.direction = -m.direction;
                    m.lane = 0;
                    target = m.along + m.direction * look;
                }
                else
                {
                    speedLimit = 0; // one-way dead end: stop
                }
            }
        }
        target = Clamp(target, 0.0f, r->length);
        V2 tan;
        V2 c = network.PointAt(m.road, target, &tan);
        V2 aim = c + Perp(tan) * r->LaneOffset(m.direction, m.lane);
        if (Length(aim - pos) > 0.05f)
        {
            ctx.hasHeading = true;
            ctx.desiredHeading = AngleOf(aim - pos);
            // Slow down for sharp turns.
            float err = std::fabs(WrapAngle(ctx.desiredHeading - o.heading));
            if (err > 0.5f && !r->IsWalkway())
                speedLimit *= std::max(0.25f, 1.0f - (err - 0.5f));
        }
        return true;
    }

    // ---------------------------------------------------------------------------------------------
    // Motion functions
    // ---------------------------------------------------------------------------------------------
    void Stationary(MotionContext& ctx)
    {
        ctx.force = 0;
        ctx.targetSpeed = 0;
    }

    void Drift(MotionContext& ctx)
    {
        // No propulsion: keep whatever momentum the object has. Floats if it is over water.
        ctx.force = 0;
        ctx.targetSpeed = ctx.self.speed;
        if (ctx.scene.terrain.HeightAt(ctx.self.position.xy()) < 0)
            ctx.altitude = AltitudeMode::Water;
    }

    void Drive(MotionContext& ctx)
    {
        auto& o = ctx.self;
        auto& m = o.motion;
        float limit = 0;
        if (!FollowRoad(ctx, RoadNetwork::Vehicles, true, limit))
        {
            // Not on a road: let the force die away and coast.
            m.force = MoveToward(m.force, 0, o.settings.maxForce * ctx.dt);
            ctx.force = m.force;
            ctx.targetSpeed = 0;
            return;
        }
        float v = std::max(0.0f, ForwardSpeed(o));
        float target = limit;
        float gap = GapAhead(ctx);
        const float maxF = o.settings.maxForce;
        const float standstill = 2.0f; // keep at least this many meters when stopped
        float desired;
        if (gap < 0.5f * v + standstill)
            desired = -maxF; // closer than 0.5 m per (m/s): brake
        else if (v < 0.5f * target && gap >= 0.8f * v + standstill)
            desired = maxF; // build force until half the target speed
        else if (v < target)
        {
            desired = maxF * Clamp((target - v) / std::max(0.5f * target, 0.1f), 0.1f, 1.0f);
            if (gap < 0.8f * v + standstill)
                desired *= Clamp((gap - 0.5f * v - standstill) / (0.3f * v + 0.01f), 0.0f, 1.0f);
        }
        else
            desired = -maxF * 0.5f * Clamp((v - target) / (0.2f * target + 0.1f), 0.0f, 1.0f);

        // Force starts at zero and grows gradually; it drops faster than it rises.
        const float ramp = maxF / 2.0f;
        if (desired > m.force)
            m.force = std::min(desired, m.force + ramp * ctx.dt);
        else
            m.force = std::max(desired, m.force - ramp * 3.0f * ctx.dt);
        ctx.force = m.force;

        // Kinematic objects (physics off) use a speed target that honours the same following distance.
        float kin = target;
        if (gap < 0.5f * v + standstill)
            kin = 0;
        else if (gap < 0.8f * v + standstill)
            kin = std::min(target, v);
        ctx.targetSpeed = kin;
    }

    void Walk(MotionContext& ctx)
    {
        auto& o = ctx.self;
        auto& m = o.motion;
        if (m.preferredSpeed <= 0)
        {
            std::uniform_real_distribution<float> d(4.8f, 6.4f); // km/h
            m.preferredSpeed = d(ctx.rng) / 3.6f;
        }
        if (!ctx.scene.roads.HasAny(RoadNetwork::Walkways))
        {
            Stationary(ctx); // nowhere to walk
            return;
        }
        float limit = 0;
        if (!FollowRoad(ctx, RoadNetwork::Walkways, true, limit))
        {
            // Walk straight ahead until a walking path is found.
            SpeedControl(ctx, m.preferredSpeed);
            return;
        }
        float gap = GapAhead(ctx);
        float speed = m.preferredSpeed;
        if (limit <= 0 || gap < 0.6f)
            speed = 0;
        SpeedControl(ctx, speed);
    }

    void Swim(MotionContext& ctx)
    {
        auto& o = ctx.self;
        if (ctx.scene.terrain.HeightAt(o.position.xy()) >= 0)
        {
            // Not in the water: the swim function applies no force.
            ctx.force = 0;
            ctx.targetSpeed = 0;
            return;
        }
        ctx.altitude = AltitudeMode::Water;
        float limit = 25.0f / 3.6f;
        float roadLimit = 0;
        if (FollowRoad(ctx, RoadNetwork::Any, true, roadLimit))
            limit = roadLimit;
        // Don't swim onto land: steer away from the shore when the water ends just ahead.
        float range = std::max(4.0f, (o.def ? o.def->length : 3.0f) * 1.5f);
        V2 probe = o.position.xy() + FromAngle(ctx.hasHeading ? ctx.desiredHeading : o.heading) * range;
        if (ctx.scene.terrain.HeightAt(probe) >= 0)
        {
            // Pick whichever side has open water.
            V2 leftProbe = o.position.xy() + FromAngle(o.heading + 1.2f) * range;
            float turn = ctx.scene.terrain.HeightAt(leftProbe) < 0 ? 1.2f : -1.2f;
            ctx.hasHeading = true;
            ctx.desiredHeading = o.heading + turn;
            limit *= 0.4f;
        }
        if (GapAhead(ctx) < 3.0f)
            limit = 0;
        SpeedControl(ctx, limit);
    }

    void Fly(MotionContext& ctx)
    {
        ctx.altitude = AltitudeMode::Air;
        ctx.airHeight = 40.0f;
        ctx.curvature = 2.0f * kDegToRad; // 2 degrees per meter travelled
        SpeedControl(ctx, 40.0f);
    }
}

Simulation::Simulation()
{
    Register("drive", Drive);
    Register("walk", Walk);
    Register("swim", Swim);
    Register("fly", Fly);
    Register("stationary", Stationary);
    Register("drift", Drift);
}

void Simulation::Register(const std::string& name, MotionFunction fn) { m_functions[name] = std::move(fn); }

std::vector<std::string> Simulation::BehaviorNames() const
{
    // Keep the documented order first, then any extra registered names.
    std::vector<std::string> names = { "drive", "walk", "swim", "fly", "stationary", "drift" };
    for (auto& [k, v] : m_functions)
        if (std::find(names.begin(), names.end(), k) == names.end())
            names.push_back(k);
    return names;
}

void Simulation::Begin(Scenario& scene)
{
    m_time = 0;
    m_contacts.clear();
    m_collisions.clear();
    m_rng.seed(12345);
    for (auto& o : scene.objects)
    {
        o.ResetRuntime();
        o.position.z = scene.SurfaceHeight(o.position.xy());
        bool floats = o.position.z < 0 && (o.settings.behavior == "swim" || o.settings.behavior == "drift") &&
                      !o.settings.sinkable;
        if (floats)
            o.position.z = 0;
        UpdateTilt(o, scene, !floats, 0.0f); // start already settled on the slope
    }
}

void Simulation::Step(Scenario& scene, float dt, int controlled, const ControlInput& input)
{
    m_time += dt;
    m_collisions.clear();
    auto& objs = scene.objects;
    std::vector<Neighbor> neighbors;
    for (size_t i = 0; i < objs.size(); ++i)
    {
        SceneObject& o = objs[i];
        neighbors.clear();
        V2 p = o.position.xy();
        for (size_t j = 0; j < objs.size(); ++j)
        {
            if (j == i)
                continue;
            float d = Length(objs[j].position.xy() - p);
            if (d <= kNeighborRadius)
                neighbors.push_back({ &objs[j], d });
        }
        MotionContext ctx{ o, scene, dt, neighbors, m_rng };
        bool user = static_cast<int>(i) == controlled;
        if (!user)
        {
            auto fn = m_functions.find(o.settings.behavior);
            if (fn != m_functions.end())
                fn->second(ctx);
        }
        else
        {
            // Keep the altitude behaviour of the object's own function while the user drives it.
            if (o.settings.behavior == "fly")
            {
                ctx.altitude = AltitudeMode::Air;
                ctx.airHeight = 40.0f;
            }
            else if ((o.settings.behavior == "swim" || o.settings.behavior == "drift") &&
                     scene.terrain.HeightAt(o.position.xy()) < 0)
                ctx.altitude = AltitudeMode::Water;
        }
        Integrate(o, ctx, scene, dt, user, input);
    }
    ResolveCollisions(scene);
}

void Simulation::Integrate(SceneObject& o, MotionContext& ctx, Scenario& scene, float dt, bool user,
    const ControlInput& input)
{
    const auto& s = o.settings;
    V2 fwd = FromAngle(o.heading);
    V2 left = Perp(fwd);
    const bool moving = user || (s.behavior != "stationary");

    if (s.physicsInteractive)
    {
        const float m = std::max(0.1f, s.mass);
        float force = ctx.force;
        bool brakeOnly = ctx.brakeOnly;
        if (user)
        {
            force = (input.forward - input.backward) * s.maxForce;
            brakeOnly = false;
        }
        float vl = Dot(o.velocity, fwd);
        float vlat = Dot(o.velocity, left);
        // In the air there is no traction: no drive force, rolling resistance or lateral grip, only drag.
        const bool inAir = o.airborne && ctx.altitude == AltitudeMode::Surface;
        if (inAir)
        {
            float dragA = 0.35f / m * dt;
            vl = MoveToward(vl, 0, dragA * vl * vl);
            vlat = MoveToward(vlat, 0, dragA * vlat * vlat);
            o.velocity = fwd * vl + left * vlat;
        }
        else if (brakeOnly && force < 0)
            vl = MoveToward(vl, 0, -force / m * dt);
        else
            vl += force / m * dt;

        // Rolling resistance + aerodynamic/hydrodynamic drag; static objects use sliding friction when pushed.
        bool inWater = ctx.altitude == AltitudeMode::Water;
        float friction = (s.behavior == "stationary" && !user) ? 0.6f : (s.behavior == "drift" ? 0.004f : 0.012f);
        if (ctx.altitude == AltitudeMode::Air)
            friction = 0.0f;
        float dragK = inWater ? 60.0f : 0.35f;
        float resist = friction * m * kGravity + dragK * vl * vl;
        if (!inAir)
            vl = MoveToward(vl, 0, resist / m * dt);

        // Lateral grip removes sideways sliding up to the grip force.
        float grip = s.lateralGrip;
        if (s.behavior == "stationary" && !user)
            grip = std::max(grip, 0.6f * m * kGravity);
        if (inWater && s.behavior == "drift")
            grip = std::max(grip, 0.0f);
        if (!inAir)
        {
            vlat = MoveToward(vlat, 0, grip / m * dt);
            o.velocity = fwd * vl + left * vlat;
        }
    }
    else if (moving)
    {
        // Kinematic movement: no mass, accelerate comfortably toward the requested speed.
        float target = ctx.targetSpeed;
        if (user)
            target = (input.forward - input.backward) * 15.0f;
        float accel = target > o.speed ? 3.0f : 6.0f;
        o.speed = MoveToward(o.speed, target, accel * dt);
        o.velocity = fwd * o.speed;
    }
    else
    {
        o.velocity = {};
    }

    // Move.
    V2 step = o.velocity * dt;
    V2 pos = o.position.xy() + step;
    float travelled = Dot(step, fwd);

    // Heading (wheels/feet can't steer while airborne).
    float turnRate = s.physicsInteractive ? s.maxTurnRate * kDegToRad : 0.0f; // radians per meter
    const bool steerable = !(o.airborne && ctx.altitude == AltitudeMode::Surface);
    if (!steerable)
    {
        // Keep the current heading until the object lands.
    }
    else if (user)
    {
        float steer = -input.steer; // stick right = clockwise
        if (turnRate > 0)
            o.heading += steer * turnRate * travelled;
        else
            o.heading += steer * 90.0f * kDegToRad * dt;
    }
    else
    {
        if (ctx.hasHeading)
        {
            float err = WrapAngle(ctx.desiredHeading - o.heading);
            // A turn rate of 0 means the object can turn to any direction instantly.
            float maxDelta = turnRate > 0 ? turnRate * std::fabs(travelled) : kPi * 2;
            if (!s.physicsInteractive)
                maxDelta = 3.0f * dt; // ~170 degrees per second
            o.heading += Clamp(err, -maxDelta, maxDelta);
        }
        o.heading += ctx.curvature * std::fabs(travelled);
    }
    o.heading = WrapAngle(o.heading);
    o.speed = s.physicsInteractive ? Dot(o.velocity, FromAngle(o.heading)) : o.speed;

    // Altitude.
    float ground = scene.SurfaceHeight(pos);
    float z = ground;
    switch (ctx.altitude)
    {
    case AltitudeMode::Water:
        if (s.sinkable)
        {
            o.motion.sinkDepth = std::min(o.motion.sinkDepth + 0.3f * dt, std::max(0.0f, -ground));
            z = -o.motion.sinkDepth;
        }
        else
            z = std::max(0.0f, ground);
        break;
    case AltitudeMode::Air:
    {
        float targetZ = ground + ctx.airHeight;
        z = MoveToward(o.position.z, targetZ, 6.0f * dt);
        break;
    }
    default:
        if (s.physicsInteractive)
            z = IntegrateVertical(o, scene, pos, ground, dt);
        else
        {
            o.verticalSpeed = 0;
            o.airborne = false;
        }
        break;
    }
    if (ctx.altitude != AltitudeMode::Surface)
    {
        o.verticalSpeed = 0;
        o.airborne = false;
    }
    o.position = V3(pos, z);

    // Only objects resting on the ground follow its slope: not aircraft in the air, not boats afloat
    // (a boat that runs aground switches to surface mode and tilts).
    // While airborne the object keeps the attitude it left the ground with.
    if (!o.airborne)
        UpdateTilt(o, scene, ctx.altitude == AltitudeMode::Surface, dt);
}

float Simulation::IntegrateVertical(SceneObject& o, const Scenario& scene, V2 pos, float ground, float dt)
{
    // Simple suspension: the body is a mass on a spring-damper above the ground contact.
    //  - The spring is preloaded with the object's weight, so at rest the origin sits exactly on the ground.
    //  - The spring/damper can only push. Once the body rises past full extension (where the preload is used
    //    up) the wheels leave the ground and the body falls at 9.81 m/s^2.
    //  - The contact height is averaged between the front and back axles, so the wheelbase smooths sharp
    //    crests and dips the way a real vehicle does.
    //  - A bump stop limits compression on hard landings.
    float frequency = 3.0f, dampingRatio = 0.7f, travel = 0.05f; // stiff defaults for non-vehicles
    if (o.def)
    {
        frequency = o.def->suspensionFrequency;
        dampingRatio = o.def->suspensionDamping;
        travel = o.def->suspensionTravel;
    }
    const float omega = 2.0f * kPi * std::max(0.2f, frequency);
    const float k = omega * omega;                        // spring rate per unit mass (1/s^2)
    const float c = 2.0f * std::max(0.0f, dampingRatio) * omega; // damping per unit mass (1/s)
    const float extension = kGravity / k;                 // rebound distance at which the wheels unload

    const Terrain& terrain = scene.terrain;
    const float halfBase = o.def ? std::max(0.2f, o.def->length * 0.4f) : 0.3f;
    const V2 f = FromAngle(o.heading);
    const V2 front = pos + f * halfBase, back = pos - f * halfBase;
    const float roadLift = ground - terrain.HeightAt(pos); // road surface thickness (0 off-road)
    const float contact = 0.5f * (terrain.HeightAt(front) + terrain.HeightAt(back)) + roadLift;
    // How fast the contact height changes as the object moves (terrain gradient along the velocity). Using
    // the gradient rather than height differences keeps the 3 cm step onto a road from kicking the body.
    auto slopeSpeed = [&](V2 p) {
        V3 n = terrain.NormalAt(p.x, p.y);
        return n.z > 0.05f ? -(n.x * o.velocity.x + n.y * o.velocity.y) / n.z : 0.0f;
    };
    const float contactVz = 0.5f * (slopeSpeed(front) + slopeSpeed(back));

    float z = o.position.z;
    float vz = o.verticalSpeed;
    const bool wasAirborne = o.airborne;
    const float compression = contact - z; // positive when the body is below its rest height
    float accel = -kGravity;
    if (compression > -extension)
        accel += std::max(0.0f, kGravity + k * compression - c * (vz - contactVz));
    vz += accel * dt;
    z += vz * dt;

    // Bump stop: the suspension can't compress further than its travel.
    if (contact - z > travel)
    {
        float impact = contactVz - vz;
        if (impact > 3.0f)
            m_collisions.push_back({ V3(pos, contact), impact * 0.5f });
        z = contact - travel;
        vz = std::max(vz, contactVz);
    }
    o.airborne = (contact - z) < -extension;
    if (wasAirborne && !o.airborne && contactVz - vz > 4.0f)
        m_collisions.push_back({ V3(pos, contact), (contactVz - vz) * 0.4f }); // heavy landing
    o.verticalSpeed = vz;
    return z;
}

void Simulation::UpdateTilt(SceneObject& o, const Scenario& scene, bool grounded, float dt)
{
    float targetPitch = 0, targetRoll = 0;
    if (grounded && o.def && o.def->tiltWithGround)
    {
        // Sample the ground at the front/back and left/right edges of the footprint.
        const float halfL = std::max(0.25f, o.def->length * 0.5f);
        const float halfW = std::max(0.25f, o.def->width * 0.5f);
        const V2 p = o.position.xy();
        const V2 f = FromAngle(o.heading), l = Perp(f);
        const Terrain& t = scene.terrain;
        float front = t.HeightAt(p + f * halfL), back = t.HeightAt(p - f * halfL);
        float left = t.HeightAt(p + l * halfW), right = t.HeightAt(p - l * halfW);
        targetPitch = std::atan2(front - back, 2 * halfL);
        targetRoll = std::atan2(left - right, 2 * halfW);
    }
    if (dt <= 0)
    {
        o.pitch = targetPitch;
        o.roll = targetRoll;
        return;
    }
    // Smooth the change so vehicles settle over bumps instead of snapping.
    float k = 1.0f - std::exp(-dt * 10.0f);
    o.pitch += (targetPitch - o.pitch) * k;
    o.roll += (targetRoll - o.roll) * k;
}

namespace
{
    struct WorldBox
    {
        V2 center;
        V2 axisX, axisY;
        float hx, hy;
        float zMin, zMax;
    };

    void BuildBoxes(const SceneObject& o, std::vector<WorldBox>& out)
    {
        out.clear();
        if (!o.def)
            return;
        for (const auto& c : o.def->colliders)
        {
            WorldBox b;
            float a = o.heading + c.yawDegrees * kDegToRad;
            b.axisX = FromAngle(a);
            b.axisY = Perp(b.axisX);
            V2 hf = FromAngle(o.heading);
            V2 hl = Perp(hf);
            b.center = o.position.xy() + hf * c.center.x + hl * c.center.y;
            b.hx = c.size.x * 0.5f;
            b.hy = c.size.y * 0.5f;
            b.zMin = o.position.z + c.center.z - c.size.z * 0.5f;
            b.zMax = o.position.z + c.center.z + c.size.z * 0.5f;
            out.push_back(b);
        }
    }

    // 2D separating-axis test with a vertical overlap check. Normal points from a to b.
    bool Overlap(const WorldBox& a, const WorldBox& b, V2& normal, float& depth)
    {
        if (a.zMax <= b.zMin || b.zMax <= a.zMin)
            return false;
        V2 axes[4] = { a.axisX, a.axisY, b.axisX, b.axisY };
        V2 d = b.center - a.center;
        depth = 1e30f;
        for (V2 ax : axes)
        {
            float ra = a.hx * std::fabs(Dot(a.axisX, ax)) + a.hy * std::fabs(Dot(a.axisY, ax));
            float rb = b.hx * std::fabs(Dot(b.axisX, ax)) + b.hy * std::fabs(Dot(b.axisY, ax));
            float dist = Dot(d, ax);
            float pen = ra + rb - std::fabs(dist);
            if (pen <= 0)
                return false;
            if (pen < depth)
            {
                depth = pen;
                normal = dist >= 0 ? ax : -ax;
            }
        }
        return true;
    }
}

void Simulation::ResolveCollisions(Scenario& scene)
{
    auto& objs = scene.objects;
    std::set<std::pair<size_t, size_t>> contacts;
    std::vector<WorldBox> ba, bb;
    for (size_t i = 0; i < objs.size(); ++i)
    {
        SceneObject& a = objs[i];
        if (!a.settings.collider || !a.def)
            continue;
        for (size_t j = i + 1; j < objs.size(); ++j)
        {
            SceneObject& b = objs[j];
            if (!b.settings.collider || !b.def)
                continue;
            float ra = a.def->boundingRadius, rb = b.def->boundingRadius;
            if (Length(b.position.xy() - a.position.xy()) > ra + rb)
                continue;
            BuildBoxes(a, ba);
            BuildBoxes(b, bb);
            V2 bestN;
            float bestDepth = 0;
            for (const auto& x : ba)
                for (const auto& y : bb)
                {
                    V2 n;
                    float dpt;
                    if (Overlap(x, y, n, dpt) && dpt > bestDepth)
                    {
                        bestDepth = dpt;
                        bestN = n;
                    }
                }
            if (bestDepth <= 0)
                continue;

            auto invMass = [](const SceneObject& o) {
                return o.settings.physicsInteractive ? 1.0f / std::max(0.1f, o.settings.mass) : 0.0f;
            };
            float ia = invMass(a), ib = invMass(b);
            bool aMoves = ia > 0 || a.settings.behavior != "stationary";
            bool bMoves = ib > 0 || b.settings.behavior != "stationary";
            if (!aMoves && !bMoves)
                continue; // two fixed objects placed overlapping: leave them alone
            float pa = ia, pb = ib;
            if (pa + pb <= 0)
            {
                // Kinematic objects: the moving one(s) give way.
                pa = aMoves ? 1.0f : 0.0f;
                pb = bMoves ? 1.0f : 0.0f;
            }
            float total = pa + pb;
            V2 corr = bestN * (bestDepth / total);
            a.position = V3(a.position.xy() - corr * pa, a.position.z);
            b.position = V3(b.position.xy() + corr * pb, b.position.z);

            float vn = Dot(b.velocity - a.velocity, bestN);
            if (vn < 0)
            {
                const float restitution = 0.2f;
                if (ia + ib > 0)
                {
                    float jimp = -(1 + restitution) * vn / (ia + ib);
                    a.velocity -= bestN * (jimp * ia);
                    b.velocity += bestN * (jimp * ib);
                }
                // Kinematic objects stop moving into what they hit.
                if (!a.settings.physicsInteractive && aMoves)
                {
                    a.speed = 0;
                    a.velocity = {};
                }
                if (!b.settings.physicsInteractive && bMoves)
                {
                    b.speed = 0;
                    b.velocity = {};
                }
            }
            auto key = std::make_pair(i, j);
            contacts.insert(key);
            if (!m_contacts.count(key) && std::fabs(vn) > 0.8f)
            {
                V3 mid = (a.position + b.position) * 0.5f;
                m_collisions.push_back({ mid, std::fabs(vn) });
            }
        }
    }
    m_contacts = std::move(contacts);
}

void Simulation::UpdateAnimations(Scenario& scene, Graphics& gfx, ModelLibrary& lib, float dt, bool simulating)
{
    for (auto& o : scene.objects)
    {
        if (!o.def)
            continue;
        GltfModel* vis = lib.GetVisual(gfx, *o.def);
        if (!vis)
            continue;
        int anim = -1;
        if (!o.def->autoAnimation.empty())
            anim = vis->FindAnimation(o.def->autoAnimation);
        else if (simulating)
        {
            bool moving = Length(o.velocity) > 0.2f;
            anim = vis->FindAnimation(moving ? o.def->movingAnimation : o.def->stationaryAnimation);
        }
        else
            anim = vis->FindAnimation(o.def->stationaryAnimation);
        if (anim != o.animation)
        {
            o.animation = anim;
            o.animationTime = 0;
        }
        bool advance = simulating || !o.def->autoAnimation.empty();
        if (advance)
            o.animationTime += dt;
    }
}
