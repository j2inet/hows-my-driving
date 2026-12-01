// Scenario editor: ground, object, road and behaviour editing; play / stop / record / reset; saving.
#include "pch.h"
#include "App.h"
#include "Localization.h"
#include "Paths.h"
#include "Scene.h"
#include "UndoStack.h"
#include "VideoRecorder.h"

using namespace DirectX;

namespace
{
    enum class EditMode
    {
        Ground,
        Objects,
        Roads,
        Behavior,
    };

    enum class SimState
    {
        Editing, // objects at their starting state; editing enabled
        Playing,
        Paused,  // stopped after playing; press Reset to edit again
    };

    enum class Dialog
    {
        None,
        ConfirmExit,
        SaveNew,
        SaveExisting,
        Message,
    };

    enum class ObjectTool
    {
        Place,
        Move,
        Delete,
    };

    // Maximum slope options (rise over run), spaced logarithmically from 0.1 to 4.
    const float kSlopes[] = { 0.1f, 0.15f, 0.2f, 0.3f, 0.45f, 0.65f, 0.9f, 1.3f, 1.9f, 2.8f, 4.0f };
    constexpr int kSlopeCount = static_cast<int>(std::size(kSlopes));
    constexpr float kRecordFps = 30.0f;
    constexpr size_t kMaxSelection = 2'000'000;

    struct EditSnapshot
    {
        std::vector<Road> roads;
        std::vector<SceneObject> objects;
        Lighting lighting;
    };

    // Ramer-Douglas-Peucker simplification for paths drawn with the mouse.
    void Simplify(const std::vector<V2>& in, size_t a, size_t b, float tol, std::vector<bool>& keep)
    {
        if (b <= a + 1)
            return;
        float maxD = 0;
        size_t idx = a;
        for (size_t i = a + 1; i < b; ++i)
        {
            float t;
            float d = DistanceToSegment(in[i], in[a], in[b], t);
            if (d > maxD)
            {
                maxD = d;
                idx = i;
            }
        }
        if (maxD > tol)
        {
            keep[idx] = true;
            Simplify(in, a, idx, tol, keep);
            Simplify(in, idx, b, tol, keep);
        }
    }

    std::vector<V2> SimplifyPath(const std::vector<V2>& in, float tol)
    {
        if (in.size() < 3)
            return in;
        std::vector<bool> keep(in.size(), false);
        keep.front() = keep.back() = true;
        Simplify(in, 0, in.size() - 1, tol, keep);
        std::vector<V2> out;
        for (size_t i = 0; i < in.size(); ++i)
            if (keep[i])
                out.push_back(in[i]);
        return out;
    }

    std::wstring Fmt(const wchar_t* fmt, double v)
    {
        wchar_t buf[64];
        swprintf(buf, 64, fmt, v);
        return buf;
    }

    // Ray / oriented box (yaw only) intersection in the XY plane with a Z interval.
    bool RayBox(const Ray& ray, V3 center, float yaw, V3 half, float& tHit)
    {
        V3 o = ray.origin - center;
        float c = std::cos(-yaw), s = std::sin(-yaw);
        V3 lo{ o.x * c - o.y * s, o.x * s + o.y * c, o.z };
        V3 ld{ ray.dir.x * c - ray.dir.y * s, ray.dir.x * s + ray.dir.y * c, ray.dir.z };
        float tmin = 0, tmax = 1e30f;
        const float* po = &lo.x;
        const float* pd = &ld.x;
        const float* ph = &half.x;
        for (int i = 0; i < 3; ++i)
        {
            if (std::fabs(pd[i]) < 1e-8f)
            {
                if (po[i] < -ph[i] || po[i] > ph[i])
                    return false;
                continue;
            }
            float t1 = (-ph[i] - po[i]) / pd[i], t2 = (ph[i] - po[i]) / pd[i];
            if (t1 > t2)
                std::swap(t1, t2);
            tmin = std::max(tmin, t1);
            tmax = std::min(tmax, t2);
            if (tmin > tmax)
                return false;
        }
        tHit = tmin;
        return true;
    }
}

class EditorScreen : public IScreen
{
public:
    explicit EditorScreen(App& app) : IScreen(app) {}

    // ---------------------------------------------------------------------------------------------
    // Scenario lifecycle
    // ---------------------------------------------------------------------------------------------
    void NewScenario()
    {
        m_scene.Clear();
        m_scene.title.clear();
        AfterLoad();
    }

    bool LoadScenario(const fs::path& path)
    {
        Scenario s;
        if (!s.Load(path, m_app.Models()))
            return false;
        m_scene = std::move(s);
        AfterLoad();
        return true;
    }

    void OnEnter() override
    {
        m_app.Audio().StopMusic();
    }

    void OnLeave() override
    {
        StopRecording(false);
        m_app.Audio().StopAllLoops();
    }

    // ---------------------------------------------------------------------------------------------
    // Frame
    // ---------------------------------------------------------------------------------------------
    void Update(float dt) override
    {
        m_toastTime = std::max(0.0f, m_toastTime - dt);
        Input& in = m_app.In();
        Ui& ui = m_app.UI();
        const bool dialogOpen = m_dialog != Dialog::None;
        const bool keyboardFree = !ui.KeyboardFocused() && !dialogOpen;

        // Shortcuts
        if (keyboardFree)
        {
            if (in.Ctrl() && in.KeyPressed('Z'))
                Undo();
            if (in.Ctrl() && in.KeyPressed('Y'))
                Redo();
            if (in.Ctrl() && in.KeyPressed('S'))
                OpenSave(false);
            if (in.KeyPressed(VK_F5))
                Play();
            // 3D mouse buttons: left button = reset view (like Home), right button = follow next vehicle (like Tab).
            if (m_app.Ndof().ButtonPressed(1) && m_state != SimState::Editing)
                CycleFollow(false);
            if (in.KeyPressed(VK_HOME) || m_app.Ndof().ButtonPressed(0))
            {
                if (m_followTarget >= 0)
                    ResetFollowLook();
                else
                    ResetCamera();
            }
            if (m_state != SimState::Editing)
                HandlePlayKeys();
            else if (in.KeyPressed(VK_ESCAPE))
                CancelEditorAction();
            if (m_state == SimState::Editing)
            {
                if (in.KeyPressed(VK_F1)) SetMode(EditMode::Ground);
                if (in.KeyPressed(VK_F2)) SetMode(EditMode::Objects);
                if (in.KeyPressed(VK_F3)) SetMode(EditMode::Roads);
                if (in.KeyPressed(VK_F4)) SetMode(EditMode::Behavior);
                if (in.KeyPressed(VK_DELETE) && m_mode == EditMode::Behavior && m_selectedObject >= 0)
                    DeleteObject(m_selectedObject);
            }
        }

        // Camera + world picking
        const bool mouseFree = !ui.MouseOverUi() && !dialogOpen;
        UpdateCameraControls(dt, mouseFree);
        UpdateFollowLook(dt, mouseFree && !dialogOpen, !dialogOpen);
        m_cursorValid = PickTerrain(m_cursor);

        if (m_state == SimState::Editing)
        {
            if (mouseFree)
            {
                switch (m_mode)
                {
                case EditMode::Ground: HandleGroundInput(); break;
                case EditMode::Roads: HandleRoadInput(); break;
                case EditMode::Objects: HandleObjectInput(); break;
                case EditMode::Behavior: HandleBehaviorInput(); break;
                }
            }
            else
            {
                // Releasing over a panel ends any drag that started in the view.
                if (in.MouseReleased(0))
                {
                    m_groundDragging = false;
                    m_groundPressValid = false;
                    if (m_roadDrawing)
                        FinishRoadDrawing();
                }
            }
            // While editing, objects rest on the surface with their configured heading. Boats (swim / drift)
            // placed over water float at the surface; everything on the ground tilts with its slope.
            for (auto& o : m_scene.objects)
            {
                float ground = m_scene.SurfaceHeight(o.position.xy());
                bool floats = ground < 0 && (o.settings.behavior == "swim" || o.settings.behavior == "drift") &&
                              !o.settings.sinkable;
                o.position.z = floats ? 0.0f : ground;
                o.heading = o.headingDegrees * kDegToRad;
                Simulation::UpdateTilt(o, m_scene, !floats, 0.0f);
            }
        }
        else
        {
            StepSimulation(dt);
        }

        Simulation::UpdateAnimations(m_scene, m_app.Gfx(), m_app.Models(), m_stepDt > 0 ? m_stepDt : dt,
            m_state == SimState::Playing);
        if (m_state != SimState::Playing)
            m_stepDt = 0;
        UpdateFollowCamera(dt);
    }

    void Render3D() override
    {
        RenderOptions opt;
        opt.showGrid = m_state == SimState::Editing;
        opt.simplifiedTerrain = m_state != SimState::Editing;
        opt.showVertexSpheres = m_state == SimState::Editing && m_mode == EditMode::Ground;
        opt.selection = &m_selection;
        opt.time = m_app.Time();
        if (m_state == SimState::Editing)
        {
            if (m_mode == EditMode::Behavior)
            {
                opt.showAllColliders = true;
                if (m_selectedObject >= 0)
                    opt.highlightedObjects.push_back(m_selectedObject);
            }
            if (m_mode == EditMode::Objects)
            {
                if (m_objectTool == ObjectTool::Place && m_cursorValid && !m_app.UI().MouseOverUi() && PaletteModel())
                {
                    opt.ghostModel = PaletteModel();
                    opt.ghostPosition = V3(m_cursor.xy(), m_scene.SurfaceHeight(m_cursor.xy()));
                    opt.ghostHeadingDegrees = m_placeHeading;
                }
                if (m_movingObject >= 0)
                    opt.highlightedObjects.push_back(m_movingObject);
                else if (m_hoverObject >= 0 && m_objectTool != ObjectTool::Place)
                    opt.highlightedObjects.push_back(m_hoverObject);
            }
            if (m_mode == EditMode::Roads)
                AddRoadPreviewLines(opt.lines);
        }
        m_app.Renderer().Render(m_app.Gfx(), m_scene, m_app.Models(), m_camera, opt);
        m_tooManySpheres = opt.vertexSpheresTooMany;
    }

    void AfterRender3D() override
    {
        if (m_recorder.IsRecording() && m_captureThisFrame)
        {
            UINT w = 0, h = 0;
            if (!m_app.Gfx().CaptureBackBuffer(m_frame, w, h) || !m_recorder.WriteFrame(m_frame.data(), w, h))
            {
                StopRecording(false);
                ShowMessage(T("editor.recordFailed"));
            }
        }
        m_captureThisFrame = false;
    }

    void DrawUi() override
    {
        DrawToolbar();
        DrawMediaPanel();
        if (m_state == SimState::Editing)
        {
            switch (m_mode)
            {
            case EditMode::Ground: DrawGroundPanel(); break;
            case EditMode::Objects: DrawObjectPanel(); break;
            case EditMode::Roads: DrawRoadPanel(); break;
            case EditMode::Behavior: DrawBehaviorPanel(); break;
            }
        }
        if (m_showLighting)
            DrawLightingPanel();
        DrawOverlays();
        DrawStatusBar();
        DrawDialog();
    }

private:
    // ---------------------------------------------------------------------------------------------
    // Setup
    // ---------------------------------------------------------------------------------------------
    void AfterLoad()
    {
        m_undo.Clear();
        m_modified = false;
        m_state = SimState::Editing;
        m_selection.clear();
        m_selectedObject = -1;
        m_movingObject = -1;
        m_hoverObject = -1;
        m_controlled = -1;
        m_followTarget = -1;
        EndRoadChain();
        m_roadDrawing = false;
        m_dialog = Dialog::None;
        m_exitAfterSave = false;
        for (auto& o : m_scene.objects)
            o.ResetRuntime();
        m_mode = EditMode::Ground;
        ResetCamera();
    }

    void ResetCamera()
    {
        m_camTarget = m_scene.cameraStart.xy();
        m_camHeight = std::max(0.5f, m_scene.cameraStart.z);
        m_camYaw = kPi * 0.5f;
        m_camPitch = -89.9f * kDegToRad;
        ApplyEditorCamera();
    }

    void SetMode(EditMode m)
    {
        if (m_mode == m)
            return;
        CancelEditorAction();
        m_mode = m;
    }

    void ShowToast(const std::wstring& text)
    {
        m_toast = text;
        m_toastTime = 4.0f;
    }

    void ShowMessage(const std::wstring& text)
    {
        m_message = text;
        m_dialog = Dialog::Message;
    }

    // ---------------------------------------------------------------------------------------------
    // Camera
    // ---------------------------------------------------------------------------------------------
    void ApplyEditorCamera()
    {
        m_camera.yaw = m_camYaw;
        m_camera.pitch = m_camPitch;
        float dist = m_camHeight / std::max(0.05f, -std::sin(m_camPitch));
        V3 target(m_camTarget, Terrain::kDefaultHeight);
        m_camera.position = target - m_camera.Forward() * dist;
        m_camera.nearZ = std::clamp(m_camHeight * 0.005f, 0.01f, 2.0f);
        m_camera.farZ = std::max(3000.0f, m_camHeight * 40.0f);
    }

    float WorldPerPixel() const
    {
        float dist = m_camHeight / std::max(0.05f, -std::sin(m_camPitch));
        return 2.0f * dist * std::tan(m_camera.fovY * 0.5f) / m_app.Gfx().Height();
    }

    void UpdateCameraControls(float dt, bool mouseFree)
    {
        if (m_followTarget >= 0)
            return; // the follow camera is active
        Input& in = m_app.In();
        // 3D mouse: push to pan, pull/press to raise/lower, twist to rotate, tilt to change the viewing angle.
        if (m_dialog == Dialog::None)
        {
            const SpaceMouse& sm = m_app.Ndof();
            if (sm.Active())
            {
                V2 up = FromAngle(m_camYaw);
                V2 right(up.y, -up.x);
                float pan = std::max(2.0f, m_camHeight * 1.5f) * dt; // metres at full deflection
                m_camTarget += right * (sm.Value(SpaceMouse::PanRight) * pan);
                m_camTarget += up * (sm.Value(SpaceMouse::PanForward) * pan);
                m_camHeight = Clamp(m_camHeight * std::exp(sm.Value(SpaceMouse::Lift) * 1.5f * dt), 0.5f, 2500.0f);
                m_camYaw += sm.Value(SpaceMouse::Spin) * 1.6f * dt;
                m_camPitch = Clamp(m_camPitch + sm.Value(SpaceMouse::Tilt) * 1.2f * dt, -89.9f * kDegToRad,
                    -12.0f * kDegToRad);
            }
        }
        // Pan: click-and-drag with the middle mouse button.
        if (in.MousePressed(2) && mouseFree)
            m_panning = true;
        if (!in.MouseDown(2))
            m_panning = false;
        if (m_panning)
        {
            float wpp = WorldPerPixel();
            V2 up = FromAngle(m_camYaw);
            V2 right(up.y, -up.x);
            m_camTarget -= right * (in.MouseDX() * wpp);
            m_camTarget += up * (in.MouseDY() * wpp);
        }
        // Tilt / rotate: drag with the right mouse button.
        if (in.MousePressed(1) && mouseFree)
            m_rotating = true;
        if (!in.MouseDown(1))
            m_rotating = false;
        if (m_rotating)
        {
            m_camYaw -= in.MouseDX() * 0.005f;
            m_camPitch = Clamp(m_camPitch + in.MouseDY() * 0.004f, -89.9f * kDegToRad, -12.0f * kDegToRad);
        }
        // Zoom toward the cursor with the mouse wheel.
        if (mouseFree && in.Wheel() != 0)
        {
            V3 before;
            Ray r = m_camera.ScreenRay(in.MouseX(), in.MouseY(), static_cast<float>(m_app.Gfx().Width()),
                static_cast<float>(m_app.Gfx().Height()));
            bool hit = r.dir.z < -0.02f;
            if (hit)
                before = r.origin + r.dir * ((Terrain::kDefaultHeight - r.origin.z) / r.dir.z);
            float oldH = m_camHeight;
            m_camHeight = Clamp(m_camHeight * std::pow(0.85f, in.Wheel()), 0.5f, 2500.0f);
            if (hit)
                m_camTarget = before.xy() + (m_camTarget - before.xy()) * (m_camHeight / oldH);
        }
        // Keyboard panning (when not driving an object).
        if (!m_app.UI().KeyboardFocused() && !in.Ctrl())
        {
            float speed = m_camHeight * 1.2f * (in.Shift() ? 3.0f : 1.0f) * 0.016f;
            V2 up = FromAngle(m_camYaw);
            V2 right(up.y, -up.x);
            if (in.KeyDown(VK_UP) || in.KeyDown('W')) m_camTarget += up * speed;
            if (in.KeyDown(VK_DOWN) || in.KeyDown('S')) m_camTarget -= up * speed;
            if (in.KeyDown(VK_RIGHT) || in.KeyDown('D')) m_camTarget += right * speed;
            if (in.KeyDown(VK_LEFT) || in.KeyDown('A')) m_camTarget -= right * speed;
        }
        ApplyEditorCamera();
    }

    // Mouse look while following: moving the mouse over the 3D view orbits the camera around the vehicle,
    // the wheel changes the distance. Home (or a middle click) puts the camera back behind the vehicle.
    void UpdateFollowLook(float dt, bool mouseFree, bool ndofAllowed)
    {
        if (m_followTarget < 0)
            return;
        Input& in = m_app.In();
        // 3D mouse: twist or push sideways to orbit, tilt or lift to raise the view, push forward to move closer.
        const SpaceMouse& sm = m_app.Ndof();
        if (ndofAllowed && sm.Active())
        {
            m_lookYaw = WrapAngle(m_lookYaw + (sm.Value(SpaceMouse::Spin) * 1.8f - sm.Value(SpaceMouse::PanRight) * 1.4f) * dt);
            m_lookPitch = Clamp(m_lookPitch + (sm.Value(SpaceMouse::Tilt) + sm.Value(SpaceMouse::Lift)) * 1.1f * dt,
                -0.35f, 1.2f);
            m_followZoom = Clamp(m_followZoom * std::exp(-sm.Value(SpaceMouse::PanForward) * 1.3f * dt), 0.35f, 5.0f);
        }
        if (!mouseFree)
            return;
        if (in.MousePressed(2))
        {
            ResetFollowLook();
            return;
        }
        m_lookYaw = WrapAngle(m_lookYaw - in.MouseDX() * 0.006f);
        m_lookPitch = Clamp(m_lookPitch + in.MouseDY() * 0.005f, -0.35f, 1.2f);
        if (in.Wheel() != 0)
            m_followZoom = Clamp(m_followZoom * std::pow(0.88f, in.Wheel()), 0.35f, 5.0f);
    }

    void ResetFollowLook()
    {
        m_lookYaw = 0;
        m_lookPitch = 0;
        m_followZoom = 1;
    }

    void UpdateFollowCamera(float dt)
    {
        if (m_followTarget < 0)
            return;
        if (m_followTarget >= static_cast<int>(m_scene.objects.size()))
        {
            StopFollowing();
            return;
        }
        const SceneObject& o = m_scene.objects[m_followTarget];
        float len = o.def ? std::max(2.0f, o.def->length) : 4.0f;
        // The camera trails the vehicle's heading smoothly; the mouse look offset is applied on top immediately.
        if (!m_followInitialized)
        {
            m_followYaw = o.heading;
            m_followInitialized = true;
        }
        float k = 1.0f - std::exp(-dt * 4.0f);
        m_followYaw = WrapAngle(m_followYaw + WrapAngle(o.heading - m_followYaw) * k);

        float dist = (len * 1.6f + 5.0f) * m_followZoom;
        float height = std::max(2.5f, len * 0.45f) + 1.5f;
        float elevation = Clamp(std::atan2(height, dist) + m_lookPitch, -0.3f, 1.45f);
        float yaw = m_followYaw + m_lookYaw;
        V3 pivot = V3(o.position.xy(), o.position.z + std::min(2.0f, 0.5f + len * 0.1f));
        V3 offset(-std::cos(yaw) * std::cos(elevation), -std::sin(yaw) * std::cos(elevation), std::sin(elevation));
        V3 pos = pivot + offset * dist;
        // Keep the camera above the ground (and the water surface).
        float floor = std::max(m_scene.terrain.HeightAt(pos.xy()), 0.0f) + 0.5f;
        pos.z = std::max(pos.z, floor);
        V3 dir = Normalize(pivot - pos);
        m_camera.position = pos;
        m_camera.yaw = AngleOf(dir.xy());
        m_camera.pitch = std::asin(Clamp(dir.z, -0.999f, 0.999f));
        m_camera.nearZ = 0.1f;
        m_camera.farZ = 4000.0f;
    }

    void Follow(int index)
    {
        m_followTarget = index;
        m_followInitialized = false;
        ResetFollowLook();
    }

    void StopFollowing()
    {
        if (m_followTarget >= 0)
            ApplyEditorCamera();
        m_followTarget = -1;
    }

    // Objects that Tab cycles through: anything in the "vehicles" category, or failing that anything that moves.
    std::vector<int> FollowableVehicles() const
    {
        std::vector<int> list;
        for (size_t i = 0; i < m_scene.objects.size(); ++i)
            if (m_scene.objects[i].def && m_scene.objects[i].def->category == "vehicles")
                list.push_back(static_cast<int>(i));
        if (list.empty())
            for (size_t i = 0; i < m_scene.objects.size(); ++i)
                if (m_scene.objects[i].settings.behavior != "stationary")
                    list.push_back(static_cast<int>(i));
        return list;
    }

    void CycleFollow(bool backwards)
    {
        auto list = FollowableVehicles();
        if (list.empty())
            return;
        // Taking the camera elsewhere hands the controlled object back to its motion function.
        ReleaseControl();
        int next = backwards ? list.back() : list.front();
        if (m_followTarget >= 0)
        {
            if (!backwards)
            {
                auto it = std::upper_bound(list.begin(), list.end(), m_followTarget);
                next = it == list.end() ? list.front() : *it;
            }
            else
            {
                auto it = std::lower_bound(list.begin(), list.end(), m_followTarget);
                next = it == list.begin() ? list.back() : *(it - 1);
            }
        }
        Follow(next);
        const SceneObject& o = m_scene.objects[next];
        ShowToast(Loc().Format("play.following", { o.def ? o.def->DisplayName() : L"?" }));
    }

    Ray MouseRay() const
    {
        return m_camera.ScreenRay(m_app.In().MouseX(), m_app.In().MouseY(), static_cast<float>(m_app.Gfx().Width()),
            static_cast<float>(m_app.Gfx().Height()));
    }

    bool PickTerrain(V3& hit) const { return m_scene.terrain.Raycast(MouseRay(), 20000.0f, hit); }

    int PickObject() const
    {
        Ray ray = MouseRay();
        ray.dir = Normalize(ray.dir);
        int best = -1;
        float bestT = 1e30f;
        for (size_t i = 0; i < m_scene.objects.size(); ++i)
        {
            const auto& o = m_scene.objects[i];
            if (!o.def)
                continue;
            float t;
            if (o.def->colliders.empty())
            {
                float r = o.def->boundingRadius;
                V3 c = o.position + V3(0, 0, r * 0.5f);
                V3 oc = ray.origin - c;
                float b = Dot(oc, ray.dir), cc = Dot(oc, oc) - r * r;
                float disc = b * b - cc;
                if (disc >= 0)
                {
                    t = -b - std::sqrt(disc);
                    if (t > 0 && t < bestT)
                    {
                        bestT = t;
                        best = static_cast<int>(i);
                    }
                }
                continue;
            }
            V2 f = FromAngle(o.heading), l = Perp(f);
            for (const auto& c : o.def->colliders)
            {
                V3 center = V3(o.position.xy() + f * c.center.x + l * c.center.y, o.position.z + c.center.z);
                V3 half = c.size * 0.5f;
                // Make tiny objects (signs) easier to click.
                half.x = std::max(half.x, 0.3f);
                half.y = std::max(half.y, 0.3f);
                if (RayBox(ray, center, o.heading + c.yawDegrees * kDegToRad, half, t) && t < bestT)
                {
                    bestT = t;
                    best = static_cast<int>(i);
                }
            }
        }
        return best;
    }

    // ---------------------------------------------------------------------------------------------
    // Undo helpers
    // ---------------------------------------------------------------------------------------------
    EditSnapshot Capture() const { return { m_scene.roads.Roads(), m_scene.objects, m_scene.lighting }; }

    void Restore(const EditSnapshot& s)
    {
        m_scene.roads.Roads() = s.roads;
        m_scene.roads.Changed();
        m_scene.objects = s.objects;
        m_scene.ResolveModels(m_app.Models());
        for (auto& o : m_scene.objects)
            o.ResetRuntime();
        m_scene.lighting = s.lighting;
        if (m_selectedObject >= static_cast<int>(m_scene.objects.size()))
            m_selectedObject = -1;
    }

    // Records a snapshot action. 'before' is the state prior to the change; the current state is 'after'.
    void PushSnapshot(EditSnapshot before, const std::string& mergeKey = {})
    {
        double now = m_app.Time();
        auto after = std::make_shared<EditSnapshot>(Capture());
        if (UndoAction* top = m_undo.Mergeable(mergeKey, now))
        {
            // Extend the previous action (keeps the original 'before').
            top->redo = [this, after] { Restore(*after); };
            top->time = now;
        }
        else
        {
            auto b = std::make_shared<EditSnapshot>(std::move(before));
            m_undo.Push({ [this, b] { Restore(*b); }, [this, after] { Restore(*after); }, mergeKey, now });
        }
        m_modified = true;
    }

    void Undo()
    {
        if (m_state != SimState::Editing || !m_undo.CanUndo())
            return;
        CancelEditorAction();
        m_undo.Undo();
        m_modified = true;
    }

    void Redo()
    {
        if (m_state != SimState::Editing || !m_undo.CanRedo())
            return;
        CancelEditorAction();
        m_undo.Redo();
        m_modified = true;
    }

    void CancelEditorAction()
    {
        EndRoadChain();
        m_roadDrawing = false;
        m_roadPath.clear();
        if (m_movingObject >= 0)
        {
            Restore(m_moveBefore);
            m_movingObject = -1;
        }
        m_groundDragging = false;
        m_groundPressValid = false;
    }

    // ---------------------------------------------------------------------------------------------
    // Ground edit mode
    // ---------------------------------------------------------------------------------------------
    void HandleGroundInput()
    {
        Input& in = m_app.In();
        if (in.MousePressed(0))
        {
            m_groundPressValid = m_cursorValid;
            m_groundStart = m_cursor;
            m_pressX = in.MouseX();
            m_pressY = in.MouseY();
            m_groundDragging = false;
        }
        if (in.MouseDown(0) && m_groundPressValid)
        {
            if (std::fabs(in.MouseX() - m_pressX) > 4 || std::fabs(in.MouseY() - m_pressY) > 4)
                m_groundDragging = true;
        }
        if (in.MouseReleased(0) && m_groundPressValid)
        {
            m_groundPressValid = false;
            bool additive = in.Shift() || in.Ctrl();
            if (!additive)
                m_selection.clear();
            if (m_groundDragging && m_cursorValid)
            {
                // Rectangle selection of every vertex under the dragged area.
                int x0 = Terrain::ToGrid(std::min(m_groundStart.x, m_cursor.x));
                int x1 = Terrain::ToGrid(std::max(m_groundStart.x, m_cursor.x));
                int y0 = Terrain::ToGrid(std::min(m_groundStart.y, m_cursor.y));
                int y1 = Terrain::ToGrid(std::max(m_groundStart.y, m_cursor.y));
                int64_t count = static_cast<int64_t>(x1 - x0 + 1) * (y1 - y0 + 1);
                if (count > static_cast<int64_t>(kMaxSelection))
                    ShowToast(T("editor.selectionTooLarge"));
                else
                    for (int y = y0; y <= y1; ++y)
                        for (int x = x0; x <= x1; ++x)
                            m_selection.insert(Terrain::Key(x, y));
            }
            else if (m_cursorValid)
            {
                // Click on a vertex sphere selects it; a click inside a grid square selects its four corners.
                int ix = Terrain::ToGrid(m_cursor.x), iy = Terrain::ToGrid(m_cursor.y);
                V3 vp(Terrain::VertexPosition(ix, iy), m_scene.terrain.Get(ix, iy));
                float sx, sy;
                bool nearVertex = false;
                if (m_camera.WorldToScreen(vp, static_cast<float>(m_app.Gfx().Width()),
                        static_cast<float>(m_app.Gfx().Height()), sx, sy))
                {
                    float spacingPx = Terrain::kSpacing / WorldPerPixel();
                    float tolerance = std::clamp(spacingPx * 0.22f, 2.0f, 9.0f);
                    nearVertex = std::hypot(sx - in.MouseX(), sy - in.MouseY()) <= tolerance;
                }
                if (nearVertex)
                {
                    auto k = Terrain::Key(ix, iy);
                    if (additive && m_selection.count(k))
                        m_selection.erase(k);
                    else
                        m_selection.insert(k);
                }
                else
                {
                    int cx = static_cast<int>(std::floor(m_cursor.x / Terrain::kSpacing));
                    int cy = static_cast<int>(std::floor(m_cursor.y / Terrain::kSpacing));
                    for (int dy = 0; dy <= 1; ++dy)
                        for (int dx = 0; dx <= 1; ++dx)
                            m_selection.insert(Terrain::Key(cx + dx, cy + dy));
                }
            }
            m_groundDragging = false;
        }
    }

    void ApplyTerrainEdit(int op)
    {
        if (m_selection.empty())
        {
            ShowToast(T("ground.nothingSelected"));
            return;
        }
        std::vector<Terrain::VertexKey> sel(m_selection.begin(), m_selection.end());
        auto changes = std::make_shared<Terrain::ChangeSet>();
        float slope = kSlopes[m_slopeIndex];
        if (op == 0)
            m_scene.terrain.Adjust(sel, m_elevationAmount, m_sloping, slope, *changes);
        else if (op == 1)
            m_scene.terrain.Adjust(sel, -m_elevationAmount, m_sloping, slope, *changes);
        else
            m_scene.terrain.Reset(sel, m_sloping, slope, *changes);
        if (changes->empty())
            return;
        Terrain* terrain = &m_scene.terrain;
        m_undo.Push({ [terrain, changes] { terrain->ApplyChanges(*changes, false); },
            [terrain, changes] { terrain->ApplyChanges(*changes, true); }, {}, m_app.Time() });
        m_modified = true;
    }

    void DrawGroundPanel()
    {
        Ui& ui = m_app.UI();
        ui.BeginPanel("ground", T("ground.title"), 12, 60, 270);
        ui.Label(Loc().Format("ground.selected", { std::to_wstring(m_selection.size()) }), UiColors::TextDim, 13);
        float half = (ui.ContentWidth() - 6) / 2;
        if (ui.Button(T("ground.raise"), false, half))
            ApplyTerrainEdit(0);
        ui.SameLine();
        if (ui.Button(T("ground.lower"), false, half))
            ApplyTerrainEdit(1);
        ui.NumberField(T("ground.amount"), m_elevationAmount, 0.1f, 10.0f, 0.1f, L"%.1f m");
        if (ui.Button(T("ground.reset")))
            ApplyTerrainEdit(2);
        ui.Toggle(T("ground.sloping"), m_sloping);
        std::vector<std::wstring> slopes;
        for (float s : kSlopes)
            slopes.push_back(Fmt(L"%.2f", s));
        ui.Combo(T("ground.maxSlope"), m_slopeIndex, slopes);
        if (ui.Button(T("ground.clearSelection"), false, 0, !m_selection.empty()))
            m_selection.clear();
        ui.Label(T("ground.hint"), UiColors::TextDim, 12);
        if (m_tooManySpheres)
            ui.Label(T("ground.zoomIn"), D2D1::ColorF(1.0f, 0.8f, 0.3f, 1.0f), 12);
        ui.EndPanel();
    }

    // ---------------------------------------------------------------------------------------------
    // Road placement mode
    // ---------------------------------------------------------------------------------------------
    V2 SnapToRoadEnd(V2 p) const
    {
        float best = 3.0f;
        V2 result = p;
        for (const auto& r : m_scene.roads.Roads())
        {
            if (r.points.size() < 2)
                continue;
            for (V2 e : { r.points.front(), r.points.back() })
            {
                float d = Length(e - p);
                if (d < best)
                {
                    best = d;
                    result = e;
                }
            }
        }
        return result;
    }

    // Ends click-by-click road placement (Esc, right-click, switching tools or modes).
    void EndRoadChain()
    {
        m_pendingRoad = false;
        m_chainRoadId.clear();
    }

    // Appends a segment to the road being placed click by click. Returns false if the road no longer exists.
    bool ExtendChainRoad(V2 p)
    {
        int index = m_scene.roads.FindById(m_chainRoadId);
        if (index < 0)
            return false;
        p = SnapToRoadEnd(p);
        Road& road = m_scene.roads.Roads()[index];
        if (Length(p - road.points.back()) < 0.5f)
            return true; // clicked on the current end again: nothing to add
        EditSnapshot before = Capture();
        road.points.push_back(p);
        m_scene.roads.Changed();
        PushSnapshot(std::move(before)); // each segment is its own undo step
        m_pendingPoint = p;
        return true;
    }

    // Adds a road and returns its id (empty if it was too short to add).
    std::string AddRoad(std::vector<V2> pts)
    {
        if (pts.size() < 2)
            return {};
        pts.front() = SnapToRoadEnd(pts.front());
        pts.back() = SnapToRoadEnd(pts.back());
        float len = 0;
        for (size_t i = 1; i < pts.size(); ++i)
            len += Length(pts[i] - pts[i - 1]);
        if (len < 0.5f)
            return {};
        EditSnapshot before = Capture();
        Road r;
        r.id = Paths::NewGuid();
        r.type = static_cast<RoadType>(m_roadType);
        r.lanesForward = static_cast<int>(m_lanesForward);
        r.lanesBackward = static_cast<int>(m_lanesBackward);
        r.speedKph = r.type == RoadType::Walkway ? 5.0f : m_speedKph;
        r.points = std::move(pts);
        std::string id = r.id;
        m_scene.roads.Roads().push_back(std::move(r));
        m_scene.roads.Changed();
        PushSnapshot(std::move(before));
        return id;
    }

    void DeleteRoadSegmentAt(V2 p)
    {
        auto& roads = m_scene.roads.Roads();
        RoadHit hit = m_scene.roads.Nearest(p, RoadNetwork::Any);
        if (!hit.Valid() || hit.distance > roads[hit.road].Width() * 0.5f + 0.75f)
            return;
        EditSnapshot before = Capture();
        Road original = roads[hit.road];
        roads.erase(roads.begin() + hit.road);
        // Split the polyline around the removed segment.
        Road a = original, b = original;
        a.points.assign(original.points.begin(), original.points.begin() + hit.segment + 1);
        b.points.assign(original.points.begin() + hit.segment + 1, original.points.end());
        b.id = Paths::NewGuid();
        if (a.points.size() >= 2)
            roads.push_back(a);
        if (b.points.size() >= 2)
            roads.push_back(b);
        m_scene.roads.Changed();
        PushSnapshot(std::move(before));
    }

    void FinishRoadDrawing()
    {
        m_roadDrawing = false;
        float len = 0;
        for (size_t i = 1; i < m_roadPath.size(); ++i)
            len += Length(m_roadPath[i] - m_roadPath[i - 1]);
        if (m_roadPath.size() >= 2 && len >= 1.0f)
        {
            AddRoad(SimplifyPath(m_roadPath, 0.15f));
            EndRoadChain(); // a dragged path is a road of its own
        }
        else if (!m_roadPath.empty())
        {
            // A click (no drag): the first click sets the start, the second places a straight segment, and every
            // further click adds another segment to the same road until Esc (or a right-click) ends it.
            V2 p = m_roadPath.front();
            if (!m_pendingRoad)
            {
                m_pendingRoad = true;
                m_chainRoadId.clear();
                m_pendingPoint = SnapToRoadEnd(p);
            }
            else if (m_chainRoadId.empty() || !ExtendChainRoad(p))
            {
                m_chainRoadId = AddRoad({ m_pendingPoint, p });
                int index = m_scene.roads.FindById(m_chainRoadId);
                if (index >= 0)
                    m_pendingPoint = m_scene.roads.Roads()[index].points.back();
            }
        }
        m_roadPath.clear();
    }

    void HandleRoadInput()
    {
        Input& in = m_app.In();
        if (in.MousePressed(1) && m_pendingRoad)
            EndRoadChain(); // right-click finishes the road, like Esc
        if (m_roadDelete)
        {
            if (in.MousePressed(0) && m_cursorValid)
                DeleteRoadSegmentAt(m_cursor.xy());
            return;
        }
        if (in.MousePressed(0) && m_cursorValid)
        {
            m_roadDrawing = true;
            m_roadPath = { m_cursor.xy() };
        }
        if (m_roadDrawing && in.MouseDown(0) && m_cursorValid)
        {
            if (Length(m_cursor.xy() - m_roadPath.back()) >= 1.0f)
                m_roadPath.push_back(m_cursor.xy());
        }
        if (m_roadDrawing && in.MouseReleased(0))
        {
            if (m_cursorValid && m_roadPath.size() >= 2 && Length(m_cursor.xy() - m_roadPath.back()) > 0.2f)
                m_roadPath.push_back(m_cursor.xy());
            FinishRoadDrawing();
        }
    }

    void AddRoadPreviewLines(std::vector<LineSegment>& lines) const
    {
        const XMFLOAT4 color{ 1.0f, 0.85f, 0.1f, 1.0f };
        auto z = [&](V2 p) { return m_scene.terrain.HeightAt(p) + 0.15f; };
        for (size_t i = 1; i < m_roadPath.size(); ++i)
            lines.push_back({ V3(m_roadPath[i - 1], z(m_roadPath[i - 1])), V3(m_roadPath[i], z(m_roadPath[i])), color });
        if (m_pendingRoad)
        {
            V2 p = m_pendingPoint;
            float s = std::max(0.3f, m_camHeight * 0.01f);
            lines.push_back({ V3(p - V2(s, 0), z(p)), V3(p + V2(s, 0), z(p)), color });
            lines.push_back({ V3(p - V2(0, s), z(p)), V3(p + V2(0, s), z(p)), color });
            if (m_cursorValid)
            {
                // Show the straight segment that the next click will create (sampled to follow the terrain).
                V2 q = m_cursor.xy();
                int n = std::clamp(static_cast<int>(Length(q - p)), 1, 200);
                for (int i = 0; i < n; ++i)
                {
                    V2 a = p + (q - p) * (static_cast<float>(i) / n), b = p + (q - p) * (static_cast<float>(i + 1) / n);
                    lines.push_back({ V3(a, z(a)), V3(b, z(b)), { 1.0f, 1.0f, 1.0f, 0.8f } });
                }
            }
        }
    }

    void DrawRoadPanel()
    {
        Ui& ui = m_app.UI();
        ui.BeginPanel("roads", T("roads.title"), 12, 60, 270);
        float half = (ui.ContentWidth() - 6) / 2;
        if (ui.Button(T("roads.add"), !m_roadDelete, half))
            m_roadDelete = false;
        ui.SameLine();
        if (ui.Button(T("roads.delete"), m_roadDelete, half))
        {
            m_roadDelete = true;
            EndRoadChain();
        }
        ui.Combo(T("roads.type"), m_roadType, { T("roads.oneWay"), T("roads.twoWay"), T("roads.walkway") });
        if (m_roadType != static_cast<int>(RoadType::Walkway))
        {
            ui.NumberField(m_roadType == static_cast<int>(RoadType::OneWay) ? T("roads.lanes") : T("roads.lanesForward"),
                m_lanesForward, 1, 6, 1, L"%.0f");
            if (m_roadType == static_cast<int>(RoadType::TwoWay))
                ui.NumberField(T("roads.lanesBackward"), m_lanesBackward, 1, 6, 1, L"%.0f");
            ui.NumberField(T("roads.speed"), m_speedKph, 5, 300, 5, L"%.0f km/h");
        }
        ui.Label(m_roadDelete ? T("roads.hintDelete") : T("roads.hintAdd"), UiColors::TextDim, 12);
        ui.EndPanel();
    }

    // ---------------------------------------------------------------------------------------------
    // Object placement mode
    // ---------------------------------------------------------------------------------------------
    ModelDef* PaletteModel() const
    {
        const auto& all = m_app.Models().All();
        if (m_paletteIndex < 0 || m_paletteIndex >= static_cast<int>(all.size()))
            return nullptr;
        return all[m_paletteIndex].get();
    }

    void PlaceObject(ModelDef* def, V2 p)
    {
        EditSnapshot before = Capture();
        SceneObject o;
        o.id = Paths::NewGuid();
        o.model = def->textId;
        o.def = def;
        o.settings = def->defaults;
        o.headingDegrees = m_placeHeading;
        o.position = V3(p, m_scene.SurfaceHeight(p));
        o.ResetRuntime();
        m_scene.objects.push_back(o);
        PushSnapshot(std::move(before));
    }

    void DeleteObject(int index)
    {
        if (index < 0 || index >= static_cast<int>(m_scene.objects.size()))
            return;
        EditSnapshot before = Capture();
        m_scene.objects.erase(m_scene.objects.begin() + index);
        m_selectedObject = -1;
        m_hoverObject = -1;
        PushSnapshot(std::move(before));
    }

    void HandleObjectInput()
    {
        Input& in = m_app.In();
        m_hoverObject = PickObject();
        switch (m_objectTool)
        {
        case ObjectTool::Place:
            if (in.MousePressed(0) && m_cursorValid && PaletteModel())
                PlaceObject(PaletteModel(), m_cursor.xy());
            break;
        case ObjectTool::Move:
            if (m_movingObject >= 0)
            {
                auto& o = m_scene.objects[m_movingObject];
                if (m_cursorValid)
                    o.position = V3(m_cursor.xy() + m_moveOffset, m_scene.SurfaceHeight(m_cursor.xy() + m_moveOffset));
                if (in.Wheel() != 0 && in.Shift())
                    o.headingDegrees = std::fmod(o.headingDegrees + in.Wheel() * 15.0f + 360.0f, 360.0f);
                if (in.MouseReleased(0))
                {
                    m_movingObject = -1;
                    PushSnapshot(std::move(m_moveBefore));
                }
            }
            else if (in.MousePressed(0) && m_hoverObject >= 0)
            {
                m_moveBefore = Capture();
                m_movingObject = m_hoverObject;
                m_moveOffset = m_cursorValid ? m_scene.objects[m_movingObject].position.xy() - m_cursor.xy() : V2();
            }
            break;
        case ObjectTool::Delete:
            if (in.MousePressed(0) && m_hoverObject >= 0)
                DeleteObject(m_hoverObject);
            break;
        }
    }

    void DrawObjectPanel()
    {
        Ui& ui = m_app.UI();
        ui.BeginPanel("objects", T("objects.title"), 12, 60, 300);
        float third = (ui.ContentWidth() - 12) / 3;
        if (ui.Button(T("objects.place"), m_objectTool == ObjectTool::Place, third))
            m_objectTool = ObjectTool::Place;
        ui.SameLine();
        if (ui.Button(T("objects.move"), m_objectTool == ObjectTool::Move, third))
            m_objectTool = ObjectTool::Move;
        ui.SameLine();
        if (ui.Button(T("objects.delete"), m_objectTool == ObjectTool::Delete, third))
            m_objectTool = ObjectTool::Delete;
        if (ui.Slider(T("objects.direction"), m_placeHeading, 0, 360, L"%.0f°") && m_objectTool == ObjectTool::Move &&
            m_movingObject >= 0)
            m_scene.objects[m_movingObject].headingDegrees = m_placeHeading;

        const auto& all = m_app.Models().All();
        ui.BeginScroll("palette", std::min(430.0f, std::max(160.0f, ui.Height() - 360)));
        const float tile = (ui.ContentWidth() - 12) / 3;
        std::string category;
        int col = 0;
        for (size_t i = 0; i < all.size(); ++i)
        {
            const auto& def = all[i];
            if (def->category != category)
            {
                category = def->category;
                std::string key = "category." + category;
                ui.Label(Loc().Has(key) ? T(key) : Paths::ToWide(category), UiColors::TextDim, 13, false);
                col = 0;
            }
            if (col > 0)
                ui.SameLine();
            if (ui.IconTile("model" + std::to_string(i), m_app.Icon(def->iconPath), def->DisplayName(),
                    static_cast<int>(i) == m_paletteIndex, tile))
            {
                m_paletteIndex = static_cast<int>(i);
                m_objectTool = ObjectTool::Place;
            }
            col = (col + 1) % 3;
        }
        ui.EndScroll();
        ui.Label(m_objectTool == ObjectTool::Place  ? T("objects.hintPlace")
                 : m_objectTool == ObjectTool::Move ? T("objects.hintMove")
                                                    : T("objects.hintDelete"),
            UiColors::TextDim, 12);
        ui.EndPanel();
    }

    // ---------------------------------------------------------------------------------------------
    // Behaviour modification mode
    // ---------------------------------------------------------------------------------------------
    void HandleBehaviorInput()
    {
        Input& in = m_app.In();
        if (in.MousePressed(0))
            m_selectedObject = PickObject();
    }

    void DrawBehaviorPanel()
    {
        Ui& ui = m_app.UI();
        ui.BeginPanel("behavior", T("behavior.title"), 12, 60, 290);
        if (m_selectedObject < 0 || m_selectedObject >= static_cast<int>(m_scene.objects.size()))
        {
            ui.Label(T("behavior.none"), UiColors::TextDim);
            ui.EndPanel();
            return;
        }
        SceneObject& o = m_scene.objects[m_selectedObject];
        ui.Label(o.def ? o.def->DisplayName() : Paths::ToWide(o.model), UiColors::Text, 16);
        ObjectSettings s = o.settings;
        float heading = o.headingDegrees;
        std::string key = "behavior:" + o.id + ":";
        std::string changedField;

        if (ui.Toggle(T("behavior.collider"), s.collider)) changedField = "collider";
        auto names = m_app.Sim().BehaviorNames();
        std::vector<std::wstring> labels;
        int index = 0;
        for (size_t i = 0; i < names.size(); ++i)
        {
            std::string k = "behaviorName." + names[i];
            labels.push_back(Loc().Has(k) ? T(k) : Paths::ToWide(names[i]));
            if (names[i] == s.behavior)
                index = static_cast<int>(i);
        }
        if (ui.Combo(T("behavior.mode"), index, labels))
        {
            s.behavior = names[index];
            changedField = "behavior";
        }
        if (ui.Toggle(T("behavior.userControllable"), s.userControllable)) changedField = "user";
        if (ui.Toggle(T("behavior.physics"), s.physicsInteractive)) changedField = "physics";
        if (s.physicsInteractive)
        {
            if (ui.NumberField(T("behavior.mass"), s.mass, 1, 1000000, s.mass >= 10000 ? 1000.0f : 50.0f, L"%.0f kg")) changedField = "mass";
            if (ui.NumberField(T("behavior.maxForce"), s.maxForce, 0, 5000000, s.maxForce >= 50000 ? 5000.0f : 250.0f, L"%.0f N")) changedField = "force";
            if (ui.NumberField(T("behavior.turnRate"), s.maxTurnRate, 0, 90, 0.5f, L"%.1f °/m")) changedField = "turn";
            if (ui.NumberField(T("behavior.grip"), s.lateralGrip, 0, 5000000, s.lateralGrip >= 50000 ? 5000.0f : 500.0f, L"%.0f N")) changedField = "grip";
        }
        if (s.behavior == "swim" || s.behavior == "drift")
            if (ui.Toggle(T("behavior.sinkable"), s.sinkable)) changedField = "sinkable";
        if (ui.NumberField(T("behavior.heading"), heading, 0, 359, 15, L"%.0f°"))
            changedField = "heading";
        if (!changedField.empty())
        {
            EditSnapshot before = Capture();
            o.settings = s;
            o.headingDegrees = std::fmod(heading + 360.0f, 360.0f);
            PushSnapshot(std::move(before), key + changedField);
        }
        if (ui.Button(T("behavior.deleteObject")))
            DeleteObject(m_selectedObject);
        ui.EndPanel();
    }

    // ---------------------------------------------------------------------------------------------
    // Lighting
    // ---------------------------------------------------------------------------------------------
    void DrawLightingPanel()
    {
        Ui& ui = m_app.UI();
        ui.BeginPanel("lighting", T("lighting.title"), ui.Width() - 300, 60, 288);
        Lighting L = m_scene.lighting; // edited copy; applied (with an undo record) only when something changes
        bool changed = false;
        ui.Label(T("lighting.ambient"), UiColors::Text, 14, false);
        changed |= ui.Slider(T("lighting.intensity"), L.ambientIntensity, 0, 2, L"%.2f");
        changed |= ui.Slider(T("lighting.red"), L.ambientColor.x, 0, 1, L"%.2f");
        changed |= ui.Slider(T("lighting.green"), L.ambientColor.y, 0, 1, L"%.2f");
        changed |= ui.Slider(T("lighting.blue"), L.ambientColor.z, 0, 1, L"%.2f");
        ui.Separator();
        ui.Label(T("lighting.point"), UiColors::Text, 14, false);
        changed |= ui.NumberField(T("lighting.x"), L.lightPosition.x, -10000, 10000, 10, L"%.0f m");
        changed |= ui.NumberField(T("lighting.y"), L.lightPosition.y, -10000, 10000, 10, L"%.0f m");
        changed |= ui.NumberField(T("lighting.z"), L.lightPosition.z, -100, 10000, 10, L"%.0f m");
        changed |= ui.Slider(T("lighting.intensity") + L" ", L.lightIntensity, 0, 4, L"%.2f");
        changed |= ui.Slider(T("lighting.red") + L" ", L.lightColor.x, 0, 1, L"%.2f");
        changed |= ui.Slider(T("lighting.green") + L" ", L.lightColor.y, 0, 1, L"%.2f");
        changed |= ui.Slider(T("lighting.blue") + L" ", L.lightColor.z, 0, 1, L"%.2f");
        changed |= ui.NumberField(T("lighting.range"), L.lightRange, 10, 50000, 100, L"%.0f m");
        if (ui.Button(T("lighting.moveToCamera")))
        {
            L.lightPosition = V3(m_camTarget, Terrain::kDefaultHeight + std::max(50.0f, m_camHeight * 2));
            changed = true;
        }
        if (changed)
        {
            EditSnapshot before = Capture();
            m_scene.lighting = L;
            PushSnapshot(std::move(before), "lighting");
        }
        ui.EndPanel();
    }

    // ---------------------------------------------------------------------------------------------
    // Play / stop / record / reset
    // ---------------------------------------------------------------------------------------------
    void Play()
    {
        if (m_dialog != Dialog::None)
            return;
        if (m_state == SimState::Editing)
        {
            CancelEditorAction();
            m_initialObjects = m_scene.objects;
            m_app.Sim().Begin(m_scene);
            // The terrain can't change while playing, so merge coplanar ground cells into single polygons.
            TerrainSimplifyStats stats = m_app.Renderer().PrepareSimplifiedTerrain(m_app.Gfx(), m_scene);
            if (stats.fullTriangles > 0)
                ShowToast(Loc().Format("play.terrainSimplified",
                    { std::to_wstring(stats.fullTriangles), std::to_wstring(stats.mergedTriangles) }));
        }
        m_state = SimState::Playing;
        m_recordAccumulator = 0;
    }

    void Stop()
    {
        if (m_state == SimState::Playing)
            m_state = SimState::Paused;
        StopRecording(true);
    }

    void ResetSimulation()
    {
        StopRecording(true);
        ReleaseControl();
        StopFollowing();
        m_app.Audio().StopAllLoops();
        if (m_state != SimState::Editing)
        {
            m_scene.objects = m_initialObjects;
            m_scene.ResolveModels(m_app.Models());
            for (auto& o : m_scene.objects)
                o.ResetRuntime();
        }
        m_state = SimState::Editing;
    }

    void Record()
    {
        if (m_recorder.IsRecording())
            return;
        fs::path base = Paths::VideoFolder() / Paths::ToWide("hows-my-driving-" + Paths::TimestampString());
        if (!m_recorder.Start(base, m_app.Gfx().Width(), m_app.Gfx().Height(), static_cast<UINT>(kRecordFps)))
        {
            ShowMessage(T("editor.recordFailed"));
            return;
        }
        ShowToast(Loc().Format("editor.recordingTo", { m_recorder.OutputPath().wstring(), m_recorder.CodecName() }));
        Play();
    }

    void StopRecording(bool notify)
    {
        if (!m_recorder.IsRecording())
            return;
        fs::path p = m_recorder.OutputPath();
        m_recorder.Finish();
        if (notify)
            ShowToast(Loc().Format("editor.recordingSaved", { p.wstring() }));
    }

    void StepSimulation(float dt)
    {
        m_stepDt = 0;
        if (m_state != SimState::Playing)
            return;
        ControlInput input = ReadControlInput();
        if (m_recorder.IsRecording())
        {
            // Fixed 1/30 s steps so the video plays back in real time; at most one video frame per display frame.
            m_recordAccumulator += dt;
            const float step = 1.0f / kRecordFps;
            if (m_recordAccumulator >= step || m_firstRecordFrame)
            {
                m_recordAccumulator = std::max(0.0f, m_recordAccumulator - step);
                if (m_recordAccumulator > step * 3)
                    m_recordAccumulator = 0; // falling behind: let the video run slower than real time
                SimulateFixed(step, input);
                m_captureThisFrame = true;
                m_stepDt = step;
                m_firstRecordFrame = false;
            }
        }
        else
        {
            m_firstRecordFrame = true;
            SimulateFixed(dt, input);
            m_stepDt = dt;
        }
    }

    void SimulateFixed(float dt, const ControlInput& input)
    {
        const float maxStep = 1.0f / 120.0f;
        int steps = std::max(1, static_cast<int>(std::ceil(dt / maxStep)));
        float h = dt / steps;
        for (int i = 0; i < steps; ++i)
        {
            m_app.Sim().Step(m_scene, h, m_controlled, input);
            for (const auto& c : m_app.Sim().Collisions())
            {
                float dist = Length(c.position - m_camera.position);
                float vol = Clamp(c.impulse / 8.0f, 0.15f, 1.0f) * Clamp(80.0f / (dist + 10.0f), 0.1f, 1.0f);
                m_app.Audio().PlayEffect("collision", vol);
            }
        }
    }

    ControlInput ReadControlInput()
    {
        ControlInput c;
        if (m_controlled < 0 || m_app.UI().KeyboardFocused())
            return c;
        Input& in = m_app.In();
        c.forward = in.RightTrigger();
        c.backward = in.LeftTrigger();
        c.steer = in.LeftStickX();
        if (in.KeyDown('W') || in.KeyDown(VK_UP)) c.forward = 1;
        if (in.KeyDown('S') || in.KeyDown(VK_DOWN)) c.backward = 1;
        if (in.KeyDown('A') || in.KeyDown(VK_LEFT)) c.steer = -1;
        if (in.KeyDown('D') || in.KeyDown(VK_RIGHT)) c.steer = 1;
        return c;
    }

    std::vector<int> ControllableObjects() const
    {
        std::vector<int> list;
        for (size_t i = 0; i < m_scene.objects.size() && list.size() < 10; ++i)
            if (m_scene.objects[i].settings.userControllable)
                list.push_back(static_cast<int>(i));
        return list;
    }

    void HandlePlayKeys()
    {
        Input& in = m_app.In();
        auto list = ControllableObjects();
        for (int k = 0; k < 10; ++k)
        {
            int vk = k == 9 ? '0' : '1' + k;
            if (in.KeyPressed(vk) && k < static_cast<int>(list.size()))
            {
                ReleaseControl();
                m_controlled = list[k];
                m_scene.objects[m_controlled].controlled = true;
                Follow(m_controlled);
                ShowToast(Loc().Format("play.controlling",
                    { m_scene.objects[m_controlled].def ? m_scene.objects[m_controlled].def->DisplayName() : L"?" }));
            }
        }
        if (in.KeyPressed(VK_TAB) || in.PadPressed(XINPUT_GAMEPAD_RIGHT_SHOULDER) ||
            in.PadPressed(XINPUT_GAMEPAD_LEFT_SHOULDER))
            CycleFollow(in.Shift() || in.PadPressed(XINPUT_GAMEPAD_LEFT_SHOULDER));
        if (in.KeyPressed(VK_ESCAPE) || in.PadPressed(XINPUT_GAMEPAD_BACK))
        {
            ReleaseControl();
            StopFollowing();
        }
        if (m_controlled >= 0)
        {
            const SceneObject& o = m_scene.objects[m_controlled];
            if ((in.KeyPressed('H') || in.PadPressed(XINPUT_GAMEPAD_A)) && o.def)
            {
                auto it = o.def->sounds.find("horn");
                m_app.Audio().PlayEffect(it != o.def->sounds.end() ? it->second : "horn");
            }
            if ((in.KeyPressed('J') || in.PadPressed(XINPUT_GAMEPAD_B)) && o.def)
            {
                auto it = o.def->sounds.find("siren");
                if (it != o.def->sounds.end())
                {
                    auto& obj = m_scene.objects[m_controlled];
                    if (obj.sirenHandle)
                    {
                        m_app.Audio().StopLoop(obj.sirenHandle);
                        obj.sirenHandle = 0;
                    }
                    else
                        obj.sirenHandle = m_app.Audio().StartLoop(it->second, 0.7f);
                }
            }
        }
    }

    void ReleaseControl()
    {
        // The camera keeps following the object; Esc or Reset returns to the free camera.
        if (m_controlled >= 0 && m_controlled < static_cast<int>(m_scene.objects.size()))
            m_scene.objects[m_controlled].controlled = false;
        m_controlled = -1;
    }

    // ---------------------------------------------------------------------------------------------
    // Saving and exiting
    // ---------------------------------------------------------------------------------------------
    void OpenSave(bool exitAfter)
    {
        m_exitAfterSave = exitAfter;
        m_titleEdit = m_scene.title;
        bool userFile = m_scene.fromUserFolder && !m_scene.filePath.empty();
        m_dialog = userFile ? Dialog::SaveExisting : Dialog::SaveNew;
    }

    bool SaveTo(const fs::path& path, const std::wstring& title, bool newId)
    {
        std::wstring t = title;
        while (!t.empty() && iswspace(t.back()))
            t.pop_back();
        if (t.empty())
            t = T("editor.untitled");
        // Always save the starting state, even if the simulation is running.
        std::vector<SceneObject> live;
        bool swapped = m_state != SimState::Editing;
        if (swapped)
        {
            live = m_scene.objects;
            m_scene.objects = m_initialObjects;
        }
        std::wstring oldTitle = m_scene.title;
        std::string oldId = m_scene.id;
        m_scene.title = t;
        if (newId)
            m_scene.id = Paths::NewGuid();
        m_scene.cameraStart = V3(m_camTarget, m_camHeight);
        bool ok = m_scene.Save(path);
        if (swapped)
            m_scene.objects = std::move(live);
        if (!ok)
        {
            m_scene.title = oldTitle;
            m_scene.id = oldId;
            ShowMessage(Loc().Format("editor.saveFailed", { path.wstring() }));
            return false;
        }
        m_modified = false;
        m_app.Config().lastScenario = path.wstring();
        m_app.Config().Save();
        ShowToast(Loc().Format("editor.saved", { t }));
        return true;
    }

    fs::path NewScenarioPath() const
    {
        return Paths::UserAssets() / L"scenarios" / Paths::ToWide(Paths::NewGuid() + ".scenario");
    }

    void AfterSaveDialog(bool saved)
    {
        m_dialog = Dialog::None;
        if (saved && m_exitAfterSave)
            LeaveEditor();
        m_exitAfterSave = false;
    }

    void RequestExit()
    {
        if (m_state != SimState::Editing)
            ResetSimulation();
        CancelEditorAction();
        if (m_modified)
            m_dialog = Dialog::ConfirmExit;
        else
            LeaveEditor();
    }

    void LeaveEditor()
    {
        ResetSimulation();
        m_dialog = Dialog::None;
        m_app.GoTo(ScreenId::Title);
    }

    // ---------------------------------------------------------------------------------------------
    // UI
    // ---------------------------------------------------------------------------------------------
    void DrawToolbar()
    {
        Ui& ui = m_app.UI();
        const float W = ui.Width();
        UiRect bar{ 0, 0, W, 46 };
        ui.ReserveArea(bar);
        ui.FillRect(bar, D2D1::ColorF(0.08f, 0.09f, 0.11f, 0.95f));
        const bool editing = m_state == SimState::Editing;
        float x = 8;
        struct ModeButton
        {
            EditMode mode;
            const char* key;
        };
        const ModeButton modes[] = { { EditMode::Ground, "mode.ground" }, { EditMode::Objects, "mode.objects" },
            { EditMode::Roads, "mode.roads" }, { EditMode::Behavior, "mode.behavior" } };
        ui.Text(T("toolbar.mode"), UiRect{ x, 0, 52, 46 }, 13, UiColors::TextDim);
        x += 52;
        for (const auto& m : modes)
        {
            float w = std::max(96.0f, ui.Measure(T(m.key), 14).width + 24);
            if (ui.ButtonAt(m.key, T(m.key), UiRect{ x, 7, w, 32 }, m_mode == m.mode, 14, editing))
                SetMode(m.mode);
            x += w + 4;
        }
        x += 14;
        auto tool = [&](const char* key, bool enabled, bool active = false) {
            float w = std::max(70.0f, ui.Measure(T(key), 14).width + 22);
            bool r = ui.ButtonAt(key, T(key), UiRect{ x, 7, w, 32 }, active, 14, enabled);
            x += w + 4;
            return r;
        };
        if (tool("toolbar.undo", editing && m_undo.CanUndo()))
            Undo();
        if (tool("toolbar.redo", editing && m_undo.CanRedo()))
            Redo();
        if (tool("toolbar.save", true))
            OpenSave(false);
        if (tool("toolbar.lighting", true, m_showLighting))
            m_showLighting = !m_showLighting;

        float exitW = std::max(80.0f, ui.Measure(T("toolbar.exit"), 14).width + 24);
        if (ui.ButtonAt("toolbar.exit", T("toolbar.exit"), UiRect{ W - exitW - 8, 7, exitW, 32 }, false, 14))
            RequestExit();
        std::wstring title = m_scene.title.empty() ? T("editor.untitled") : m_scene.title;
        if (m_modified)
            title += L" *";
        float titleX = x + 10, titleW = W - exitW - 24 - titleX;
        if (titleW > 60)
            ui.Text(title, UiRect{ titleX, 0, titleW, 46 }, 15, UiColors::TextDim, TextAlign::Right);
    }

    void DrawMediaPanel()
    {
        Ui& ui = m_app.UI();
        ui.BeginPanel("media", T("media.title"), ui.Width() / 2 - 190, ui.Height() - 150, 380);
        float w = (ui.ContentWidth() - 18) / 4;
        bool recording = m_recorder.IsRecording();
        if (ui.Button(L"▶ " + T("media.play"), m_state == SimState::Playing && !recording, w))
            Play();
        ui.SameLine();
        if (ui.Button(L"■ " + T("media.stop"), m_state == SimState::Paused, w, m_state == SimState::Playing))
            Stop();
        ui.SameLine();
        if (ui.Button(L"● " + T("media.record"), recording, w, !recording))
            Record();
        ui.SameLine();
        if (ui.Button(L"↺ " + T("media.reset"), false, w, m_state != SimState::Editing))
            ResetSimulation();
        std::wstring status;
        switch (m_state)
        {
        case SimState::Editing: status = T("media.statusEditing"); break;
        case SimState::Playing: status = T("media.statusPlaying"); break;
        case SimState::Paused: status = T("media.statusPaused"); break;
        }
        if (recording)
            status = Loc().Format("media.statusRecording", { Fmt(L"%.1f", m_recorder.SecondsRecorded()) });
        ui.Label(status, recording ? D2D1::ColorF(1.0f, 0.4f, 0.4f, 1.0f) : UiColors::TextDim, 13, false);
        ui.EndPanel();
    }

    void DrawOverlays()
    {
        Ui& ui = m_app.UI();
        Input& in = m_app.In();
        // Rubber-band rectangle while selecting ground vertices.
        if (m_state == SimState::Editing && m_mode == EditMode::Ground && m_groundDragging && m_groundPressValid)
        {
            UiRect r{ std::min(m_pressX, in.MouseX()), std::min(m_pressY, in.MouseY()),
                std::fabs(in.MouseX() - m_pressX), std::fabs(in.MouseY() - m_pressY) };
            ui.FillRect(r, D2D1::ColorF(1.0f, 0.85f, 0.1f, 0.12f));
            ui.StrokeRect(r, D2D1::ColorF(1.0f, 0.85f, 0.1f, 0.9f), 1.5f);
        }
        if (m_recorder.IsRecording())
        {
            float pulse = 0.6f + 0.4f * std::sin(m_app.Time() * 6.0f);
            ui.Circle(ui.Width() - 30, 70, 9, D2D1::ColorF(1.0f, 0.1f, 0.1f, pulse));
            ui.Text(L"REC", UiRect{ ui.Width() - 90, 58, 48, 24 }, 14, UiColors::Text, TextAlign::Right, true);
        }
        if (m_toastTime > 0 && !m_toast.empty())
        {
            float a = std::min(1.0f, m_toastTime);
            float w = std::min(ui.Width() - 40, ui.Measure(m_toast, 15, false, ui.Width() - 80).width + 40);
            UiRect r{ (ui.Width() - w) / 2, 58, w, 36 };
            ui.FillRect(r, D2D1::ColorF(0.05f, 0.05f, 0.07f, 0.85f * a), 6);
            ui.Text(m_toast, r, 15, D2D1::ColorF(1, 1, 1, a), TextAlign::Center);
        }
    }

    void DrawStatusBar()
    {
        Ui& ui = m_app.UI();
        UiRect bar{ 0, ui.Height() - 26, ui.Width(), 26 };
        ui.ReserveArea(bar);
        ui.FillRect(bar, D2D1::ColorF(0.08f, 0.09f, 0.11f, 0.9f));
        std::wstring left;
        if (m_cursorValid)
            left = Loc().Format("status.cursor", { Fmt(L"%.2f", m_cursor.x), Fmt(L"%.2f", m_cursor.y),
                                                     Fmt(L"%.2f", m_scene.terrain.HeightAt(m_cursor.xy())) });
        ui.Text(left, UiRect{ 10, bar.y, ui.Width() * 0.45f, bar.h }, 13, UiColors::TextDim);
        std::wstring right;
        if (m_state != SimState::Editing)
        {
            auto list = ControllableObjects();
            if (m_controlled >= 0)
                right = T("status.controlHelp");
            else if (m_followTarget >= 0)
                right = T("status.followHelp");
            else if (!list.empty())
            {
                right = T("status.pickControl");
                for (size_t i = 0; i < list.size() && i < 10; ++i)
                {
                    const auto& o = m_scene.objects[list[i]];
                    right += L"  " + std::to_wstring((i + 1) % 10) + L": " + (o.def ? o.def->DisplayName() : L"?");
                }
            }
            else
                right = T("status.resetToEdit");
            if (m_followTarget < 0 && !FollowableVehicles().empty())
                right = T("status.tabFollow") + L"   " + right;
        }
        else
            right = T("status.cameraHelp");
        ui.Text(right, UiRect{ ui.Width() * 0.45f, bar.y, ui.Width() * 0.55f - 10, bar.h }, 13, UiColors::TextDim,
            TextAlign::Right);
    }

    void CenterDialog(const char* id, float w)
    {
        Ui& ui = m_app.UI();
        ui.SetPanelPosition(id, (ui.Width() - w) / 2, ui.Height() * 0.3f);
    }

    void DrawDialog()
    {
        Ui& ui = m_app.UI();
        Input& in = m_app.In();
        const bool enter = in.KeyPressed(VK_RETURN);
        const bool escape = in.KeyPressed(VK_ESCAPE);
        const float w = 460;
        switch (m_dialog)
        {
        case Dialog::None:
            return;
        case Dialog::ConfirmExit:
        {
            CenterDialog("dlgExit", w);
            ui.BeginPanel("dlgExit", T("dialog.exitTitle"), 0, 0, w, true);
            ui.Label(T("dialog.exitQuestion"));
            ui.Spacing(6);
            float bw = (ui.ContentWidth() - 12) / 3;
            bool yes = ui.Button(T("common.yes"), true, bw) || enter;
            ui.SameLine();
            bool no = ui.Button(T("common.no"), false, bw);
            ui.SameLine();
            bool cancel = ui.Button(T("common.cancel"), false, bw) || escape;
            ui.EndPanel();
            if (yes)
                OpenSave(true);
            else if (no)
                LeaveEditor();
            else if (cancel)
                m_dialog = Dialog::None;
            break;
        }
        case Dialog::SaveNew:
        {
            CenterDialog("dlgSaveNew", w);
            ui.BeginPanel("dlgSaveNew", T("dialog.saveTitle"), 0, 0, w, true);
            ui.Label(m_scene.filePath.empty() ? T("dialog.saveNewPrompt") : T("dialog.saveBuiltInPrompt"));
            ui.TextField("title", m_titleEdit, 0, true);
            float bw = (ui.ContentWidth() - 6) / 2;
            bool cancel = ui.Button(T("common.cancel"), false, bw) || escape;
            ui.SameLine();
            bool save = ui.Button(T("dialog.save"), true, bw) || enter;
            ui.EndPanel();
            if (save)
                AfterSaveDialog(SaveTo(NewScenarioPath(), m_titleEdit, true));
            else if (cancel)
                AfterSaveDialog(false);
            break;
        }
        case Dialog::SaveExisting:
        {
            CenterDialog("dlgSave", w);
            ui.BeginPanel("dlgSave", T("dialog.saveTitle"), 0, 0, w, true);
            ui.Label(T("dialog.saveExistingPrompt"));
            ui.TextField("title", m_titleEdit, 0, true);
            float bw = (ui.ContentWidth() - 12) / 3;
            bool cancel = ui.Button(T("common.cancel"), false, bw) || escape;
            ui.SameLine();
            bool copy = ui.Button(T("dialog.saveCopy"), false, bw);
            ui.SameLine();
            bool save = ui.Button(T("dialog.save"), true, bw) || enter;
            ui.EndPanel();
            if (save)
                AfterSaveDialog(SaveTo(m_scene.filePath, m_titleEdit, false));
            else if (copy)
                AfterSaveDialog(SaveTo(NewScenarioPath(), m_titleEdit, true));
            else if (cancel)
                AfterSaveDialog(false);
            break;
        }
        case Dialog::Message:
        {
            CenterDialog("dlgMsg", w);
            ui.BeginPanel("dlgMsg", T("app.title"), 0, 0, w, true);
            ui.Label(m_message);
            if (ui.Button(T("common.ok"), true) || enter || escape)
                m_dialog = Dialog::None;
            ui.EndPanel();
            break;
        }
        }
        if (m_dialog != Dialog::None)
            in.ConsumeKeyboard();
    }

    // ---------------------------------------------------------------------------------------------
    // State
    // ---------------------------------------------------------------------------------------------
    Scenario m_scene;
    std::vector<SceneObject> m_initialObjects;
    UndoStack m_undo;
    bool m_modified = false;
    EditMode m_mode = EditMode::Ground;
    SimState m_state = SimState::Editing;
    Dialog m_dialog = Dialog::None;
    std::wstring m_titleEdit, m_message, m_toast;
    float m_toastTime = 0;
    bool m_exitAfterSave = false;
    bool m_showLighting = false;

    // Camera
    Camera m_camera;
    V2 m_camTarget;
    float m_camHeight = 10;
    float m_camYaw = kPi * 0.5f;
    float m_camPitch = -89.9f * kDegToRad;
    bool m_panning = false, m_rotating = false;
    int m_followTarget = -1;      // object the camera follows in play mode (-1 = free camera)
    bool m_followInitialized = false;
    float m_followYaw = 0;        // smoothed vehicle heading
    float m_lookYaw = 0, m_lookPitch = 0, m_followZoom = 1; // mouse look offsets
    V3 m_cursor;
    bool m_cursorValid = false;

    // Ground
    std::unordered_set<Terrain::VertexKey> m_selection;
    float m_elevationAmount = 0.5f;
    bool m_sloping = false;
    int m_slopeIndex = 6;
    bool m_groundDragging = false, m_groundPressValid = false;
    V3 m_groundStart;
    float m_pressX = 0, m_pressY = 0;
    bool m_tooManySpheres = false;

    // Roads
    bool m_roadDelete = false;
    int m_roadType = static_cast<int>(RoadType::TwoWay);
    float m_lanesForward = 1, m_lanesBackward = 1, m_speedKph = 50;
    bool m_pendingRoad = false;
    std::string m_chainRoadId; // road being extended click by click
    V2 m_pendingPoint;
    bool m_roadDrawing = false;
    std::vector<V2> m_roadPath;

    // Objects
    ObjectTool m_objectTool = ObjectTool::Place;
    int m_paletteIndex = 0;
    float m_placeHeading = 0;
    int m_movingObject = -1;
    int m_hoverObject = -1;
    V2 m_moveOffset;
    EditSnapshot m_moveBefore;

    // Behaviour
    int m_selectedObject = -1;

    // Play
    int m_controlled = -1;
    float m_stepDt = 0;
    VideoRecorder m_recorder;
    float m_recordAccumulator = 0;
    bool m_captureThisFrame = false;
    bool m_firstRecordFrame = true;
    std::vector<uint8_t> m_frame;
};

std::unique_ptr<IScreen> CreateEditorScreen(App& app) { return std::make_unique<EditorScreen>(app); }

void EditorNewScenario(IScreen* editor) { static_cast<EditorScreen*>(editor)->NewScenario(); }

bool EditorLoadScenario(IScreen* editor, const fs::path& path)
{
    return static_cast<EditorScreen*>(editor)->LoadScenario(path);
}
