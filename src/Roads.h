// Road and walking path network. Roads are polylines on the terrain; their elevation always follows the terrain.
#pragma once
#include "pch.h"
#include "MathUtil.h"

enum class RoadType
{
    OneWay,
    TwoWay,
    Walkway,
};

const char* RoadTypeToString(RoadType t);
RoadType RoadTypeFromString(const std::string& s);

struct Road
{
    static constexpr float kLaneWidth = 3.6f;
    static constexpr float kWalkwayWidth = 1.2f;

    std::string id;
    RoadType type = RoadType::TwoWay;
    int lanesForward = 1;   // lanes travelling in the direction the road was drawn
    int lanesBackward = 1;  // lanes travelling against it (two-way roads only)
    float speedKph = 50.0f;
    std::vector<V2> points;

    // Derived (call RoadNetwork::Changed after editing points).
    std::vector<float> cumulative; // distance from the start to each point
    float length = 0;

    float Width() const;
    int LaneCount(int direction) const; // direction: +1 = forward, -1 = backward
    // Lateral offset (positive = left of the drawn direction) of the centre of a lane.
    float LaneOffset(int direction, int lane) const;
    bool IsWalkway() const { return type == RoadType::Walkway; }

    json ToJson() const;
    static Road FromJson(const json& j);
};

struct RoadHit
{
    int road = -1;
    int segment = -1;
    float along = 0;      // distance from the road's start
    float lateral = 0;    // signed distance from the centre line, positive = left
    float distance = 1e30f;
    V2 point;             // closest point on the centre line
    V2 tangent;           // drawn direction at that point
    bool Valid() const { return road >= 0; }
};

class RoadNetwork
{
public:
    std::vector<Road>& Roads() { return m_roads; }
    const std::vector<Road>& Roads() const { return m_roads; }

    // Recomputes derived data and bumps the revision so meshes are rebuilt.
    void Changed();
    uint64_t Revision() const { return m_revision; }

    enum Filter : int
    {
        Vehicles = 1,
        Walkways = 2,
        Any = 3,
    };
    RoadHit Nearest(V2 p, int filter) const;
    // Closest point on one specific road.
    RoadHit Project(int road, V2 p) const;
    // True if the point lies on the surface of a road/path matching the filter.
    bool IsOnRoad(V2 p, int filter, RoadHit* hit = nullptr) const;
    // Position along a road's centre line (clamped), with the drawn-direction tangent.
    V2 PointAt(int road, float along, V2* tangent = nullptr) const;
    // Roads (other than 'exclude') with an end point within 'tolerance' of p. Returns (road, direction away from p).
    std::vector<std::pair<int, int>> ConnectionsAt(V2 p, int exclude, float tolerance, int filter) const;
    bool HasAny(int filter) const;

    int FindById(const std::string& id) const;

private:
    static bool Matches(const Road& r, int filter)
    {
        return r.IsWalkway() ? (filter & Walkways) != 0 : (filter & Vehicles) != 0;
    }
    std::vector<Road> m_roads;
    uint64_t m_revision = 1;
};
