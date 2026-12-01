#include "pch.h"
#include "Scene.h"
#include "Paths.h"

static json V3Json(V3 v) { return json::array({ v.x, v.y, v.z }); }
static V3 JsonV3(const json& j, V3 def)
{
    if (j.is_array() && j.size() >= 3)
        return { j[0].get<float>(), j[1].get<float>(), j[2].get<float>() };
    if (j.is_array() && j.size() == 2)
        return { j[0].get<float>(), j[1].get<float>(), def.z };
    if (j.is_object())
        return { j.value("x", def.x), j.value("y", def.y), j.value("z", def.z) };
    return def;
}

json Lighting::ToJson() const
{
    return json{ { "ambientColor", V3Json(ambientColor) }, { "ambientIntensity", ambientIntensity },
        { "lightPosition", V3Json(lightPosition) }, { "lightColor", V3Json(lightColor) },
        { "lightIntensity", lightIntensity }, { "lightRange", lightRange } };
}

void Lighting::FromJson(const json& j)
{
    if (!j.is_object())
        return;
    ambientColor = JsonV3(j.value("ambientColor", json()), ambientColor);
    ambientIntensity = j.value("ambientIntensity", ambientIntensity);
    lightPosition = JsonV3(j.value("lightPosition", json()), lightPosition);
    lightColor = JsonV3(j.value("lightColor", json()), lightColor);
    lightIntensity = j.value("lightIntensity", lightIntensity);
    lightRange = std::max(1.0f, j.value("lightRange", lightRange));
}

void SceneObject::ResetRuntime()
{
    velocity = {};
    speed = 0;
    heading = headingDegrees * kDegToRad;
    motion = {};
    animation = -1;
    animationTime = 0;
    controlled = false;
    sirenHandle = 0;
    pitch = 0;
    roll = 0;
    verticalSpeed = 0;
    airborne = false;
}

json SceneObject::ToJson() const
{
    json j = settings.ToJson();
    j["id"] = id;
    j["model"] = model;
    j["position"] = V3Json(position);
    j["heading"] = headingDegrees;
    return j;
}

SceneObject SceneObject::FromJson(const json& j)
{
    SceneObject o;
    o.id = j.value("id", Paths::NewGuid());
    o.model = j.value("model", std::string());
    o.position = JsonV3(j.value("position", json()), V3(0, 0, Terrain::kDefaultHeight));
    o.headingDegrees = j.value("heading", 0.0f);
    o.settings.FromJson(j);
    o.ResetRuntime();
    return o;
}

void Scenario::Clear()
{
    id = Paths::NewGuid();
    title.clear();
    filePath.clear();
    fromUserFolder = false;
    terrain.Clear();
    roads.Roads().clear();
    roads.Changed();
    objects.clear();
    lighting = {};
    cameraStart = { 0, 0, 10 };
}

json Scenario::ToJson() const
{
    json j;
    j["format"] = "hows-my-driving-scenario";
    j["version"] = 1;
    j["id"] = id;
    j["title"] = Paths::ToUtf8(title);
    j["camera"] = { { "x", cameraStart.x }, { "y", cameraStart.y }, { "height", cameraStart.z } };
    j["lighting"] = lighting.ToJson();
    j["terrain"] = terrain.ToJson();
    json r = json::array();
    for (const auto& road : roads.Roads())
        r.push_back(road.ToJson());
    j["roads"] = r;
    json o = json::array();
    for (const auto& obj : objects)
        o.push_back(obj.ToJson());
    j["objects"] = o;
    return j;
}

void Scenario::FromJson(const json& j, ModelLibrary& library)
{
    Clear();
    id = j.value("id", id);
    title = Paths::ToWide(j.value("title", std::string()));
    if (j.contains("camera"))
    {
        const auto& c = j["camera"];
        cameraStart = { c.value("x", 0.0f), c.value("y", 0.0f), c.value("height", 10.0f) };
    }
    lighting.FromJson(j.value("lighting", json::object()));
    terrain.FromJson(j.value("terrain", json::object()));
    if (j.contains("roads"))
        for (const auto& r : j["roads"])
        {
            Road road = Road::FromJson(r);
            if (road.points.size() >= 2)
                roads.Roads().push_back(std::move(road));
        }
    roads.Changed();
    if (j.contains("objects"))
    {
        for (const auto& oj : j["objects"])
        {
            SceneObject o = SceneObject::FromJson(oj);
            // Objects only list the settings they override; take the rest from the model defaults.
            if (ModelDef* def = library.Find(o.model))
            {
                ObjectSettings s = def->defaults;
                s.FromJson(oj);
                o.settings = s;
            }
            objects.push_back(std::move(o));
        }
    }
    ResolveModels(library);
}

void Scenario::ResolveModels(ModelLibrary& library)
{
    for (auto& o : objects)
        o.def = library.Find(o.model);
}

bool Scenario::Load(const fs::path& path, ModelLibrary& library)
{
    json j;
    if (!Paths::ReadJsonFile(path, j) || !j.is_object())
        return false;
    FromJson(j, library);
    filePath = path;
    fromUserFolder = Paths::IsInUserFolder(path);
    if (title.empty())
        title = path.stem().wstring();
    return true;
}

bool Scenario::Save(const fs::path& path)
{
    if (!Paths::WriteTextFile(path, ToJson().dump(1)))
        return false;
    filePath = path;
    fromUserFolder = Paths::IsInUserFolder(path);
    return true;
}

float Scenario::SurfaceHeight(V2 p) const
{
    float h = terrain.HeightAt(p);
    if (roads.IsOnRoad(p, RoadNetwork::Any))
        h += 0.03f; // road surface thickness
    return h;
}

bool Scenario::ReadSummary(const fs::path& path, std::wstring& outTitle, std::string& outId)
{
    json j;
    if (!Paths::ReadJsonFile(path, j) || !j.is_object())
        return false;
    outTitle = Paths::ToWide(j.value("title", std::string()));
    if (outTitle.empty())
        outTitle = path.stem().wstring();
    outId = j.value("id", std::string());
    return true;
}
