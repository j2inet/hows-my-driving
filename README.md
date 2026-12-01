# How's My Driving

A Win32 application for building driving scenarios and rendering them to video.
Scenarios are described in JSON files; the program lets you sculpt terrain, lay roads and walking
paths, place vehicles, people, signs, trees, fences and buildings, give them behaviours, play the
scenario, take control of objects with an Xbox controller, and record the result to a video file.

Built with **Direct3D 11**, **Direct2D**, **DirectWrite**, **XInput**, **XAudio2** and **Media Foundation**.

## Building

Requirements: Visual Studio 2026 with the *Desktop development with C++* workload (platform
toolset `v145`) and a Windows 10/11 SDK.

1. Open `HowsMyDriving.sln`.
2. Pick `Debug` or `Release` and `x64` (or `ARM64`).
3. Build and run. A post-build step copies `assets\` next to the executable
   (`bin\<Platform>\<Configuration>\`), and the debugger's working directory is the output folder.

Third-party code (both MIT licensed, vendored in `third_party\`):
[JSON for Modern C++](https://github.com/nlohmann/json) 3.11.3 and
[cgltf](https://github.com/jkuhlmann/cgltf) 1.14.

Shaders are compiled at start-up with `D3DCompile` (`d3dcompiler_47.dll`, part of Windows).

## Folder layout

```
assets\
  strings.json          every user-facing string, in en-US, ja-JP, es-ES, fr-FR, de-DE and ru-RU
  credits.json          credits shown on the Credits screen
  audio\music\          title_theme.wav
  audio\effects\        siren.wav, horn.wav, collision.wav, train_horn.wav
  models\               one *.json descriptor per model + *.glb visuals + icons\*.png
  scenarios\            <guid>.scenario files (JSON)
src\                    C++ source
res\                    icon, version info, manifest
tools\generate_assets.py  regenerates the default models, icons and sounds (Python 3 + numpy + Pillow)
```

### The user folder

At start-up the program creates and scans `%USERPROFILE%\j2i.net\hows-my-driving\assets` with the
same `audio`, `models` and `scenarios` sub-folders. Files there augment the built-in assets (a model
with the same `id` or `textId` replaces the built-in one). Scenarios you save always go to the user
folder, named `<new guid>.scenario`. `settings.json` (resolution, window mode, volumes, language and
the last scenario for **Continue**) is stored in `%USERPROFILE%\j2i.net\hows-my-driving`.

Videos are written to `Videos\How's My Driving\hows-my-driving-YYYY-MM-DD-hh-mm-ss.<ext>` at the
current back-buffer resolution, 30 fps. The recorder tries H.265 (`.mp4`), then H.264 (`.mp4`), then
MPEG-2 (`.mpg`), then WMV (`.wmv`), depending on which encoders Media Foundation has available.

## Using the program

**Title screen** – Continue (only when a previous scenario exists), Load Scenario, Create Scenario,
Settings, Credits, About (opens https://j2i.net/apps/hows-my-driving) and Exit. Keyboard/gamepad
navigation works with the arrow keys / D-pad and Enter / A.

**Editor** – the top toolbar switches between the four modes (also F1–F4) and holds Undo, Redo,
Save, Lighting and Exit. Tool panels float and can be dragged by their title bars; each mode's panel
appears only while that mode is active.

| Input | Action |
| --- | --- |
| Middle-drag | pan the overhead camera |
| Mouse wheel | zoom toward the cursor |
| Right-drag | tilt / rotate the camera |
| Home | reset the camera |
| Ctrl+Z / Ctrl+Y | undo / redo |
| Ctrl+S | save |
| F5 | play |

* **Ground** – click a vertex sphere to select it, click a grid square to select its four corners, or
  drag a rectangle; Shift adds to the selection. Raise / Lower by the *Change Elevation Amount*
  (0.1–10 m), Reset Elevation (back to 2 m). With *Enable Sloping* on, vertices outside the selection
  are moved by the minimum amount needed to keep the slope within *Maximum Slope* (0.1–4, spaced
  logarithmically), cascading outward. Elevations are clamped to −20…50 m. Below 0 m the ground is
  drawn grey under a transparent blue water plane.
* **Roads** – 1-way roads, 2-way roads and walking paths. Click to start a road and keep clicking to add
  straight segments to it; Esc (or a right-click) finishes the road. Or hold and drag to draw a path. Lanes are 3.6 m wide, walking paths 1.2 m. Lane counts per side and
  the speed limit (km/h) are set in the panel. Roads follow the terrain. End points snap to nearby road
  ends so vehicles can continue from one road onto the next.
* **Objects** – pick a model from the palette and click the terrain to place it (its origin rests on
  the terrain or road, whichever is higher) facing the chosen direction (0–360°, 0 = +X/east,
  counter-clockwise). Move and Delete tools are in the same panel.
* **Behaviour** – click an object to edit: Collider, Behaviour mode (`drive`, `walk`, `swim`, `fly`,
  `stationary`, `drift`), User Controllable, Physics Interactive (mass kg, max force N, max turn rate
  °/m, lateral grip N), Sinkable and facing direction.
* **Lighting** – global ambient light and a positional light; all shaders use both.

**Terrain simplification** – when Play (or Record) starts, the terrain is converted to a play-mode
mesh: planar grid cells that share a plane are merged into rectangles, each drawn as one polygon
whose border keeps every grid point (so it stays crack-free against its neighbours), and all edited
chunks are packed into a single draw call. A flat raised or lowered 64×64 chunk drops from 8,192
triangles to 256; curved ground is left at full detail. The editing mesh is used again after Reset,
and the merged mesh is reused until the terrain is edited.

**Playback panel** – Play, Stop (pause), Record (plays and captures frames to video) and Reset
(restores every object to its starting state and re-enables editing). The grid and vertex spheres are
hidden while playing.

**Taking control** – while playing, press 1…9, 0 to take control of the first ten *User
Controllable* objects. The camera follows the object. Right trigger pushes forward, left trigger
backward (force scales with the trigger), the left stick steers. Keyboard fallback: W/S/A/D or the
arrow keys. A / H sounds the horn, B / J toggles a siren (on models that define one). Esc releases
control back to the motion function.

**3D mouse (3Dconnexion)** – a SpaceMouse / SpaceNavigator moves the camera in edit mode and in
play mode. It is read through the Raw Input HID interface documented by the 3DxWare SDK, so it needs
only the 3DxWare driver (no SDK DLLs), and only while the window has focus.

| Cap motion | Free camera (edit and play) | Follow camera (play) |
| --- | --- | --- |
| Push left / right / forward / back | pan | sideways: orbit around the vehicle; forward / back: closer / farther |
| Pull up / press down | raise / lower the camera | raise / lower the view |
| Twist | rotate the view | orbit around the vehicle |
| Tilt forward / back | change the viewing angle | raise / lower the view |
| Left button | reset the view (like Home) | put the camera behind the vehicle |
| Right button | – | follow the next vehicle (like Tab) |

Settings has an on/off switch and a speed slider. If an axis moves the wrong way for your device, set
`"spaceMouseInvert": [panRight, panForward, lift, tilt, roll, spin]` (true/false) in `settings.json`.

**Saving** – a scenario loaded from the application's asset folder (or a new one) asks for a title and
is saved as a new file in the user folder. A scenario from the user folder shows its title with
**Save** (overwrite) and **Save Copy** (new file). Exiting with unsaved changes asks whether to save.

## Motion functions

Each step of play mode, an object's motion function receives the objects within 50 m and decides a
drive force (physics-interactive objects) or a target speed (others) and a heading.

* **drive** – follows the lane of the road under the object toward the road's speed limit. Force
  starts at 0 and ramps up until max force, half the target speed, or until the gap to the vehicle
  ahead drops below 0.8 m × speed; it then eases off to hold the target speed and brakes to keep at
  least 0.5 m × speed. At a road end it continues onto a connected road, U-turns on two-way roads, or
  stops at a one-way dead end.
* **walk** – picks a speed between 4.8 and 6.4 km/h and follows the walking path on its right side;
  walks forward until it finds a path; stands still if the scenario has no paths.
* **swim** – only applies force over water (terrain below 0 m); stays on the surface at elevation 0
  unless *Sinkable*; follows a path under it if any, otherwise cruises and turns away from the shore.
* **fly** – holds 40 m above the ground and curves 2° per metre travelled.
* **stationary**, **drift** – no propulsion (drift keeps its momentum and floats on water).

Physics-interactive objects on the ground also carry vertical momentum through a simple suspension:
the body rides on a spring-damper over the ground height averaged between its front and back axles.
Driving up a slope gives the body upward speed; if the ground falls away faster than the extending
springs and gravity can follow (a crest, the top of a ramp) the wheels leave the ground and the
object falls back at 9.81 m/s² with no steering or traction until it lands, where the springs absorb
the impact (a bump stop limits compression, and hard landings play the collision sound).

Objects with Physics Interactive enabled have momentum: drive force, rolling resistance and drag,
lateral grip that limits sideways sliding, a turn rate in degrees per metre travelled (0 = turns
instantly), and box colliders that push objects apart and play the collision sound. Moving objects
play the model's `moving` animation; stopped objects play `stationary`.

New motion functions can be added in C++ with `Simulation::Register("name", fn)`; they appear in the
Behaviour mode selector automatically.

## File formats

### Model descriptor (`assets\models\*.json`)

```json
{
  "id": "d38c9781-6e80-5aaa-8d23-4280f37ccc8a",
  "textId": "vehicle.car.sedan",
  "name": "model.car_sedan",
  "category": "vehicles",
  "icon": "icons/car_sedan.png",
  "visual": "car_sedan.glb",
  "upAxis": "y",
  "scale": 1.0,
  "yawOffsetDegrees": 0.0,
  "colliders": [ { "center": [0, 0, 0.6], "size": [4.5, 1.8, 0.9], "yawDegrees": 0 } ],
  "defaults": { "mass": 1400, "maxForce": 7000, "maxTurnRate": 8, "lateralGrip": 14000,
                "behavior": "drive", "collider": true, "physicsInteractive": true,
                "userControllable": true, "sinkable": false },
  "animationNames": { "moving": "Drive", "stationary": "Parked" },
  "autoAnimation": "",
  "sounds": { "horn": "horn", "siren": "siren" }
}
```

* `visual` is a `.glb` or `.gltf` (with skins, node animation, textures). Paths are relative to the
  descriptor. `upAxis` is the file's up axis (glTF is normally `y`); models are expected to face +X,
  use `yawOffsetDegrees` to rotate models that face another way.
* `name` is a key in `strings.json` or a literal name.
* Colliders are rectangular solids in object space (metres, Z-up: +X forward, +Y left, +Z up).
* `autoAnimation` plays all the time (e.g. trees swaying, a rotating sign).
* `suspension` – `{ "frequency": 1.5, "damping": 0.45, "travel": 0.15 }`: natural frequency in Hz (lower is
  softer), damping ratio (1 = critically damped) and maximum compression in metres. Defaults are a soft
  road-car setup for the `vehicles` category and a nearly rigid one for everything else.
* `tiltWithGround` (default `true` for the `vehicles` category, `false` otherwise) makes the model pitch
  and roll with the slope of the ground under its footprint while it is on the ground. Aircraft in the
  air and boats floating on water stay level; a boat that runs aground tilts.

### Scenario (`*.scenario`)

```json
{
  "format": "hows-my-driving-scenario", "version": 1,
  "id": "<guid>", "title": "Town Loop",
  "camera": { "x": 0, "y": 0, "height": 10 },
  "lighting": { "ambientColor": [1,1,1], "ambientIntensity": 0.38,
                "lightPosition": [-150,-250,400], "lightColor": [1,0.97,0.9],
                "lightIntensity": 1.0, "lightRange": 3000 },
  "terrain": {
    "regions":  [ { "x0": -25, "y0": 0, "x1": 25, "y1": 40, "elevation": -3, "edgeSlope": 0.45 } ],
    "vertices": [ [120, 45, 3.5] ],
    "chunks":   [ { "cx": 0, "cy": 0, "size": 64, "heights": "<base64 float32 x 4096>" } ]
  },
  "roads": [ { "id": "<guid>", "type": "twoWay", "lanesForward": 1, "lanesBackward": 1,
               "speedKph": 50, "points": [[0,0],[100,0]] } ],
  "objects": [ { "id": "<guid>", "model": "vehicle.car.sedan", "position": [0,-1.8,2],
                 "heading": 0, "behavior": "drive" } ]
}
```

Terrain vertices are 0.1 m apart; anything not listed is grass at 2 m. `regions` and `vertices` are
convenient for hand-written files; the editor saves edited areas as packed `chunks`. Road `type` is
`oneWay`, `twoWay` or `walkway`. Objects take any setting they don't list from the model's defaults.

### Strings (`assets\strings.json`)

`{ "languages": [ { "code": "en-US", "name": "English (US)" }, … ], "strings": { "en-US": { "key": "text" }, … } }`
— missing keys fall back to en-US. `{0}`, `{1}` are replaced with values at run time.

### Credits (`assets\credits.json`)

`sections[]` each have a major `heading` and `roles[]` (a minor heading `role` and its `names[]`);
`acknowledgements[]` have `text` (the acknowledgement) and `by` (who made it). Any text may be a
string or an object keyed by language code.

## Regenerating the default assets

```bash
python tools/generate_assets.py
```

Builds every default model (cars, police car, locomotive, motorboat, plane, pedestrians, road signs,
trees, fence, house, office building, fast food shop, retail shop) with its animations, colliders and
palette icon, plus the sound effects and title music.
