#include "pch.h"
#include "Roads.h"
#include "Paths.h"

const char* RoadTypeToString(RoadType t)
{
    switch (t)
    {
    case RoadType::OneWay: return "oneWay";
    case RoadType::Walkway: return "walkway";
    default: return "twoWay";
    }
}

RoadType RoadTypeFromString(const std::string& s)
{
    if (s == "oneWay" || s == "one-way" || s == "oneway")
        return RoadType::OneWay;
    if (s == "walkway" || s == "walk" || s == "walkingPath" || s == "path")
        return RoadType::Walkway;
    return RoadType::TwoWay;
}

float Road::Width() const
{
    switch (type)
    {
    case RoadType::Walkway: return kWalkwayWidth;
    case RoadType::OneWay: return kLaneWidth * std::max(1, lanesForward);
    default: return kLaneWidth * (std::max(1, lanesForward) + std::max(1, lanesBackward));
    }
}

int Road::LaneCount(int direction) const
{
    switch (type)
    {
    case RoadType::Walkway: return 1;
    case RoadType::OneWay: return direction > 0 ? std::max(1, lanesForward) : 0;
    default: return std::max(1, direction > 0 ? lanesForward : lanesBackward);
    }
}

float Road::LaneOffset(int direction, int lane) const
{
    switch (type)
    {
    case RoadType::Walkway:
        // Walkers keep to the right half of the path.
        return direction > 0 ? -kWalkwayWidth * 0.25f : kWalkwayWidth * 0.25f;
    case RoadType::OneWay:
    {
        // lane 0 is the right-most (slow) lane
        float w = Width();
        return -w * 0.5f + (lane + 0.5f) * kLaneWidth;
    }
    default:
        // Right-hand traffic: forward lanes are right of the centre line. Lane 0 is closest to the centre.
        return direction > 0 ? -(lane + 0.5f) * kLaneWidth : (lane + 0.5f) * kLaneWidth;
    }
}

json Road::ToJson() const
{
    json j;
    j["id"] = id;
    j["type"] = RoadTypeToString(type);
    j["lanesForward"] = lanesForward;
    j["lanesBackward"] = lanesBackward;
    j["speedKph"] = speedKph;
    json pts = json::array();
    for (auto& p : points)
        pts.push_back({ std::round(p.x * 1000.0f) / 1000.0f, std::round(p.y * 1000.0f) / 1000.0f });
    j["points"] = pts;
    return j;
}

Road Road::FromJson(const json& j)
{
    Road r;
    r.id = j.value("id", Paths::NewGuid());
    r.type = RoadTypeFromString(j.value("type", std::string("twoWay")));
    r.lanesForward = std::clamp(j.value("lanesForward", 1), 1, 8);
    r.lanesBackward = std::clamp(j.value("lanesBackward", 1), 1, 8);
    r.speedKph = std::clamp(j.value("speedKph", r.type == RoadType::Walkway ? 5.0f : 50.0f), 1.0f, 400.0f);
    if (j.contains("points"))
        for (auto& p : j["points"])
            if (p.is_array() && p.size() >= 2)
                r.points.emplace_back(p[0].get<float>(), p[1].get<float>());
    return r;
}

void RoadNetwork::Changed()
{
    for (auto& r : m_roads)
    {
        r.cumulative.resize(r.points.size());
        float acc = 0;
        for (size_t i = 0; i < r.points.size(); ++i)
        {
            if (i > 0)
                acc += Length(r.points[i] - r.points[i - 1]);
            r.cumulative[i] = acc;
        }
        r.length = acc;
    }
    ++m_revision;
}

RoadHit RoadNetwork::Nearest(V2 p, int filter) const
{
    RoadHit best;
    for (size_t ri = 0; ri < m_roads.size(); ++ri)
    {
        const Road& r = m_roads[ri];
        if (!Matches(r, filter) || r.points.size() < 2)
            continue;
        for (size_t i = 0; i + 1 < r.points.size(); ++i)
        {
            float t;
            float d = DistanceToSegment(p, r.points[i], r.points[i + 1], t);
            if (d < best.distance)
            {
                V2 a = r.points[i], b = r.points[i + 1];
                V2 tan = Normalize(b - a);
                V2 cp = a + (b - a) * t;
                best.road = static_cast<int>(ri);
                best.segment = static_cast<int>(i);
                best.distance = d;
                best.point = cp;
                best.tangent = tan;
                best.along = r.cumulative.size() > i ? r.cumulative[i] + Length(cp - a) : 0;
                best.lateral = Cross(tan, p - cp);
            }
        }
    }
    return best;
}

RoadHit RoadNetwork::Project(int road, V2 p) const
{
    RoadHit best;
    if (road < 0 || road >= static_cast<int>(m_roads.size()))
        return best;
    const Road& r = m_roads[road];
    for (size_t i = 0; i + 1 < r.points.size(); ++i)
    {
        float t;
        float d = DistanceToSegment(p, r.points[i], r.points[i + 1], t);
        if (d < best.distance)
        {
            V2 a = r.points[i], b = r.points[i + 1];
            V2 tan = Normalize(b - a);
            V2 cp = a + (b - a) * t;
            best.road = road;
            best.segment = static_cast<int>(i);
            best.distance = d;
            best.point = cp;
            best.tangent = tan;
            best.along = r.cumulative.size() > i ? r.cumulative[i] + Length(cp - a) : 0;
            best.lateral = Cross(tan, p - cp);
        }
    }
    return best;
}

bool RoadNetwork::IsOnRoad(V2 p, int filter, RoadHit* hitOut) const
{
    RoadHit best;
    for (size_t ri = 0; ri < m_roads.size(); ++ri)
    {
        const Road& r = m_roads[ri];
        if (!Matches(r, filter) || r.points.size() < 2)
            continue;
        float half = r.Width() * 0.5f;
        for (size_t i = 0; i + 1 < r.points.size(); ++i)
        {
            float t;
            float d = DistanceToSegment(p, r.points[i], r.points[i + 1], t);
            if (d <= half && d < best.distance)
            {
                V2 a = r.points[i], b = r.points[i + 1];
                V2 tan = Normalize(b - a);
                V2 cp = a + (b - a) * t;
                best.road = static_cast<int>(ri);
                best.segment = static_cast<int>(i);
                best.distance = d;
                best.point = cp;
                best.tangent = tan;
                best.along = r.cumulative.size() > i ? r.cumulative[i] + Length(cp - a) : 0;
                best.lateral = Cross(tan, p - cp);
            }
        }
    }
    if (hitOut)
        *hitOut = best;
    return best.Valid();
}

V2 RoadNetwork::PointAt(int road, float along, V2* tangent) const
{
    const Road& r = m_roads[road];
    if (r.points.size() < 2)
    {
        if (tangent)
            *tangent = V2(1, 0);
        return r.points.empty() ? V2() : r.points[0];
    }
    along = Clamp(along, 0.0f, r.length);
    auto it = std::upper_bound(r.cumulative.begin(), r.cumulative.end(), along);
    size_t i = static_cast<size_t>(std::max<ptrdiff_t>(0, (it - r.cumulative.begin()) - 1));
    i = std::min(i, r.points.size() - 2);
    float segLen = r.cumulative[i + 1] - r.cumulative[i];
    float t = segLen > 1e-6f ? (along - r.cumulative[i]) / segLen : 0;
    V2 a = r.points[i], b = r.points[i + 1];
    if (tangent)
        *tangent = Normalize(b - a);
    return a + (b - a) * t;
}

std::vector<std::pair<int, int>> RoadNetwork::ConnectionsAt(V2 p, int exclude, float tolerance, int filter) const
{
    std::vector<std::pair<int, int>> result;
    for (size_t ri = 0; ri < m_roads.size(); ++ri)
    {
        const Road& r = m_roads[ri];
        if (static_cast<int>(ri) == exclude || !Matches(r, filter) || r.points.size() < 2)
            continue;
        if (Length(r.points.front() - p) <= tolerance)
            result.emplace_back(static_cast<int>(ri), +1);
        if (Length(r.points.back() - p) <= tolerance && r.type != RoadType::OneWay)
            result.emplace_back(static_cast<int>(ri), -1);
    }
    return result;
}

bool RoadNetwork::HasAny(int filter) const
{
    for (const auto& r : m_roads)
        if (Matches(r, filter) && r.points.size() >= 2)
            return true;
    return false;
}

int RoadNetwork::FindById(const std::string& id) const
{
    for (size_t i = 0; i < m_roads.size(); ++i)
        if (m_roads[i].id == id)
            return static_cast<int>(i);
    return -1;
}
