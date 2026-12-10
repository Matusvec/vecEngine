# vecEngine

A from-scratch C++17 / OpenGL 3.3 game engine: no Unity, no Unreal, no scene-graph or asset library, just GLFW, GLAD and GLM. Two apps are built on it:

- **`flight`**: an arcade flight game over streamed procedural alpine terrain. You fly through a ring course, shoot down balloons, and blow craters in the ground.
- **`blackbox`**: a flight scene without the game. It has a flat airfield with a runway, taxiway and apron, six aircraft on the ramp, and one aircraft flown by a rigid-body aerodynamic model: per-surface lift and drag, gear on springs, a real stall. It streams 5 Hz UDP telemetry, can inject an aileron actuator failure, and reads a maintenance-holds file that grounds specific tail numbers.

## Features

- **Procedural terrain:** value-noise FBM, ridged multifractal peaks and domain warping. Biomes blend by altitude (sand → grass → forest → rock → snow).
- **Chunk streaming:** a fixed `(2r+1)²` ring of chunks uses modular slot indexing, so crossing a chunk boundary regenerates only one row or column.
- **Frustum and fog-distance culling** with bounding spheres, using Gribb–Hartmann plane extraction.
- **Lighting:** Phong shading from the sun and a 2048² shadow map with 3×3 PCF. The shadow camera is texel-snapped to reduce shimmering.
- **GPU-instanced grass and shrubs** with wind animation in the vertex shader. Instance buffers are rebuilt only when the camera moves to a new cell.
- **Scene details:** animated translucent water, rain, and a procedural skybox with clouds.
- **OBJ loader** with MTL textures. It drives the textured aircraft and a spinning propeller.
- **Rigid-body flight model (`blackbox`):** mass, inertia and a list of lifting surfaces, each with its own lift and drag curve, so pitch, roll and yaw moments come from where the forces act. Gear legs are spring-dampers with brakes. See [Flight physics](#flight-physics).
- **Headless wind tunnel:** sweeps angle of attack and prints CL, CD, L/D, Cm, stall, and level trim (`make tunnel`).
- **Arcade flight model (`flight`):** throttle sets a target speed, roll induces yaw, and the plane stalls below its minimum speed. On the ground it has a takeoff roll, a rotate speed and a wingtip clamp.
- **Game layer:** a state machine (menu, playing, won, lost), ring detection, and missile-vs-balloon collisions with swap-and-pop removal. Craters work as a pure data effect on `heightAt`.
- **Headless unit tests** that need no GL context (`make test`).

## Quick start

Arch Linux:

```bash
sudo pacman -S cmake glfw-x11 glm   # GLAD is vendored, no package needed
git clone https://github.com/Matusvec/vecEngine.git
cd vecEngine
make run        # build + launch the flight game
make blackbox   # build + launch the BLACKBOX airfield scene
make test       # build + run the unit tests
make tunnel     # build + run the headless wind tunnel
```

Other distros need the same three packages: CMake ≥ 3.20, GLFW 3 and GLM. On macOS: `brew install cmake glfw glm`. Run from a terminal, because the control reference and event log print to `stderr`.

| Make target      | Does                                            |
|------------------|-------------------------------------------------|
| `make all`       | `cmake -B build && cmake --build build`         |
| `make run` / `demo` | build, then `./build/flight`                 |
| `make blackbox`  | build, then `./build/blackbox`                  |
| `make test`      | build and run `./build/flight_tests`            |
| `make tunnel`    | build and run `./build/windtunnel $(ARGS)`      |
| `make clean`     | `rm -rf build`                                  |

## Controls

### `flight` (the game)

| Key            | Action                                  |
|----------------|-----------------------------------------|
| `SPACE`        | start (from the menu)                   |
| `W` / `S`      | throttle up / down                      |
| `1` – `9`      | throttle preset (1 = idle, 9 = max)     |
| `Shift`        | quick burn                              |
| `↑` / `↓`      | pitch (yoke convention: ↑ = nose down)  |
| `←` / `→`      | bank / turn                             |
| Mouse          | fine yaw and pitch trim                 |
| `LMB`          | fire missile                            |
| `V`            | toggle cockpit / third-person view      |
| `R`            | restart                                 |
| `ESC`          | quit                                    |

To win, fly through every ring (+200 each) and pop every balloon (+100 each). You lose if you hit the ground. The score shows in the window title.

### `blackbox` (the airfield)

| Key                  | Action                                                  |
|----------------------|---------------------------------------------------------|
| `SPACE`              | release the brakes and creep forward. Add throttle to take off. Refused while the tail is held. |
| `W` / `S`, `1` – `9` | throttle                                                |
| `↑` / `↓`            | pitch (yoke convention: `↓` = pull, nose up). Pull at about 40 m/s to rotate. |
| `←` / `→`            | bank in the air, steer the nosewheel on the ground. Bank is protected at 60°: hold the key to stay there. It stands aside inverted or nose-steep, so loops work (`AeroFlight::bankLimitDeg = 0` frees it). |
| `Q` / `E`            | rudder (nose left / right), also steers the nosewheel   |
| `B`                  | wheel brakes. On the ground below 5% throttle they come on by themselves. |
| Mouse                | orbit the camera around the aircraft                    |
| `V` / right-click    | snap the camera back behind the aircraft                |
| `C`                  | fleet overview camera                                   |
| `F`                  | toggle aileron actuator failure                         |
| `R`                  | back to the ramp                                        |
| `ESC`                | quit                                                    |

To land, line up, go to idle and let the aircraft settle. On the wheels at idle the brakes come on by themselves, and once it stops it counts as parked again.

Set these environment variables to configure it:

| Variable               | Default                              | Meaning                                  |
|------------------------|--------------------------------------|------------------------------------------|
| `BLACKBOX_TAIL`        | `N101`                               | which of N101–N106 you fly               |
| `BLACKBOX_UDP_PORT`    | `5005`                               | telemetry goes to `127.0.0.1:<port>` at 5 Hz |
| `BLACKBOX_HOLDS`       | `../../palantir/bridge/holds.json`   | maintenance holds; a held tail can't take off |
| `BLACKBOX_FAILING_TAU` | `0.6`                                | aileron lag (s) while the actuator is failing |
| `BLACKBOX_MODEL`       | *(box plane)*                        | e.g. `assets/plane.obj` for the textured model |
| `BLACKBOX_MODEL_YAW`   | `90`                                 | rotate the model so its nose faces -Z    |
| `BLACKBOX_PROP`        | *(none)*                             | propeller OBJ, e.g. `assets/propeller.obj` |

## Project layout

```
main.cpp              flight game entry point
apps/blackbox_main.cpp BLACKBOX airfield entry point
apps/windtunnel_main.cpp headless wind tunnel
src/, include/        engine modules
  include/core/       input
  include/physics/    aero core: rigid body, surfaces, gear, ISA air (no GL)
  include/renderer/   shader, mesh, camera, frustum, light, shadow map, skybox, texture, OBJ loader, overlay
  include/world/      terrain, grass, shrubs, water, rain, transform
  include/game/       flight controllers (arcade, AeroFlight), plane model, rings, balloons, missiles, game state
  include/blackbox/   UDP telemetry, holds.json parsing
shaders/              GLSL (.vert / .frag)
assets/               aircraft + propeller OBJ/MTL/PNG
tests/test_main.cpp   headless unit tests
vendor/               GLAD loader
roadmap.md            phase-by-phase build plan
docs/ENGINE_BACKLOG.md rendering backlog + rigid-body aerodynamics plan
```

## Tests

`make test` builds `flight_tests`: 123 checks in about 4 s, with no window and no GL context. Each check prints the value it measured, and the binary exits with a nonzero status on any failure.

- **Engine (29):** deterministic and varying terrain height, frustum culling, camera basis vectors, `holds.json` parsing, OBJ parsing, and the arcade ground model (takeoff under throttle, the wingtip clamp while banking low, stall at idle).
- **Aero core (49):** ISA air density; airfoil curves (linear to the stall, peak, drop, Cd = cd0 + K·Cl²); tunnel lift scaling with ρ and V², static stability, max L/D; the trainer's targets (rests 1.2 m on its gear, 1 g stall, takeoff, max speed, roll rate, brake stop, trim holding altitude for 60 s, hands-off trim speed, spiral stability, at most 4.5 g at full elevator); idle glide ratio against the tunnel's L/D; robustness (same result at dt 1/20 and 0.25 s, a 20 m/s sink onto the gear, no NaN at zero airspeed, no gear-friction chatter on 3-8 m/s touchdowns against a fine-step reference).
- **Physics laws (13):** the model against textbook physics rather than tuning targets: free fall (exact velocity, first-order position convergence), lift does no work (drag- and thrust-free energy conserved), torque-free angular momentum and energy conserved, a realizable inertia tensor, level-turn rate g·tanφ/V and load factor 1/cosφ, Galilean invariance under wind, rotational and mirror symmetry, static gear equilibrium.
- **AeroFlight (12):** Euler ↔ quaternion against the renderer's plane matrix, `forward()`, reset and freeze, throttle and aileron lag identical to the arcade controller, idle auto-brake.
- **AeroFlight scenarios (20):** flown through `FlightInput` keys only by a scripted pilot: a full circuit (takeoff, 30° right turn holding altitude, idle approach, flare, touchdown with no bounce or skid strike, auto-brake stop), turn direction in the air and nosewheel steering on the ground, bank protection (holds 60° with a healthy or failing actuator, rolls out at full rate, switchable off), and a pull-only loop the protection stays out of.

The aero targets come from the CONTRACT TARGETS block in `include/physics/aero.h`.

## Design notes

### Data structures

1. **Chunked grid with modular slot indexing:** terrain is a `std::vector<Chunk>` of size `(2r+1)²`. For a world chunk coordinate `w`, the slot is `((w % side) + side) % side`. A slot is regenerated only when the coordinate it holds no longer matches the one it should hold, so memory stays bounded while the world looks infinite.
2. **Instance buffers:** grass blades and shrubs are a `std::vector<Instance>`. When the camera changes cell, the vector is uploaded with a single `glBufferData` call. Each frame then needs only one bind and one `glDrawElementsInstanced`.
3. **Swap-and-pop vectors:** missiles and balloons are removed in O(1) with no allocation churn.
4. **Hash-cached uniforms:** `Shader` memoizes `glGetUniformLocation` in an `std::unordered_map<std::string, int>`.
5. **Cursor over a sequence:** the ring course is a `std::vector<Ring>` with one `active` index.
6. **Append-only crater list:** `heightAt(x, z)` applies a smoothstep depression for each crater, so destroying terrain is a data change rather than a geometry edit.

### Frame loop (`flight`)

1. Poll input. The flight controller integrates the plane.
2. Update the streaming systems: terrain, grass and shrubs.
3. Update missiles (terrain and balloon hits) and rings (sphere-crossing test).
4. Game tick: crash check, win check, HUD title.
5. Shadow pass: depth-only into a 2048² FBO from the sun's orthographic view.
6. Main pass, in this order: skybox, terrain, grass, shrubs, water, missiles, balloons, rings, plane, rain, then the state overlay.
7. Swap buffers.

### Flight physics

```
aero core    include/physics/aero.h       rigid body, surfaces, gear, ISA air. Pure math, no GL.
    ↓
AeroFlight   include/game/aero_flight.h   keys → controls, quaternion → yaw/pitch/roll, camera
    ↓
apps         blackbox (flies it), windtunnel (sweeps it)
```

- **Aero core:** the aircraft is a rigid body (mass, inertia, CG) carrying a list of surfaces: wing panels, tailplane, fin and a fuselage drag body. Each substep every surface sees its local airflow `-(v + ω × r - wind)`, with the spanwise part removed, and gets lift and drag from its Cl/Cd(α) curve: linear up to the stall, then blending into a flat plate. The forces are applied at the surface's position, so the same numbers make the pitch, roll and yaw moments. Air density follows the ISA table, thrust fades with airspeed, and gear legs are spring-dampers with rolling, braking and side friction, plus skids at the wingtips, tail, nose, canopy and fin top and a hard floor, so nothing clips the ground. It integrates with semi-implicit Euler at 1/240 s or finer. With no GL, the tests and the wind tunnel link it alone.
- **AeroFlight:** the adapter BLACKBOX talks to. It keeps the arcade controller's public surface (position, yaw/pitch/roll, throttle, the aileron actuator lag that telemetry depends on). Elevator and rudder are slewed so a key tap does not slam full deflection, and the brakes come on at idle on the ground. Bank-angle protection fades the roll key out from 45° and holds 60°, shaping the command before the actuator so telemetry still sees the exact lag. It stands aside when inverted or with the nose within 15° of vertical, so loops fly.
- **Aircraft definition:** C++ for now (`aero::AircraftDef::trainer()`). A JSON definition shared by the sim and the tunnel is next.
- The arcade `FlightController` still drives the `flight` game.

Trainer, as measured (sea level unless noted):

| Quantity                                   | Value                                              |
|--------------------------------------------|----------------------------------------------------|
| 1 g stall speed                            | 38.8 m/s (CLmax 1.56); full up elevator holds it to 43.8 m/s |
| Max level speed                            | 139 m/s                                            |
| Max L/D                                    | 13.0 at α 3.3°                                     |
| Takeoff, full throttle, rotate at 40 m/s   | 11 s, 245 m                                        |
| Roll rate, full aileron at 80 m/s          | 74 °/s                                             |
| Hands-off trim speed (elevator 0)          | 78 m/s                                             |

Known simplifications (no downwash or ground effect, no propeller torque, flat ground only, no crash detection) are listed in `docs/ENGINE_BACKLOG.md`.

```bash
make tunnel                                # alpha sweep at 80 m/s, sea level, then stall / L/D / trim
make tunnel ARGS="--speed 60 --alt 1500"
./build/windtunnel --csv > sweep.csv       # only the sweep, for scripts and tests
```

### Performance

With C = visible chunks, V = visible grass and shrub instances, B = balloons, R = rings and M = missiles, the per-frame cost is:

```
O( C·verts_per_chunk + V + B + R + M·(B + 1) + shadow_pass )
```

Frustum and fog culling skip chunks beyond about 1600 units. Instance buffers are uploaded once per rebuild, not once per frame.

On an Arch dev box with a modest GPU at 2560×1600, the game stays comfortably above 60 fps with `chunkRadius = 14` (841 chunks, about 150 visible), 30 balloons, 8 rings and several thousand grass blades. The shadow pass is the dominant cost.

### Challenges

- **Shadow shimmer:** the light-space matrix follows the camera, so its anchor has to snap to whole shadow texels.
- **Wind sped up with flight speed:** noise with a high spatial frequency changed phase quickly as the plane moved. Using longer wavelengths fixed it.
- **Uniform lookups per frame were expensive:** solved with the hash cache described above.
- **Rings were missed:** detection originally counted only one crossing direction. It now uses a generous sphere check, plus a segment-vs-sphere fallback for very fast frames.
- **GL resource lifetime:** destructors could run after `glfwTerminate`. Every resource owner now lives in an inner scope inside `main`.

### What's next

- **Aircraft definitions in JSON** and a **tunnel viewer** with per-surface force arrows. See `docs/ENGINE_BACKLOG.md`.
- **Cascaded shadow maps** for sharper near shadows and wider far coverage.
- **A spatial hash** for collisions.
- **An in-game text HUD** instead of the window title.
- **Audio.**

## Credits

- Airplane model: "Airplane" by Poly by Google (Pushilin), [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/).
- [GLAD](https://github.com/Dav1dde/glad), [GLFW](https://www.glfw.org/), [GLM](https://github.com/g-truc/glm).
- Built with help from Claude (Anthropic) via Claude Code for brainstorming, boilerplate drafts, debugging and docs. Every feature was verified and tuned by hand in the running binary.
