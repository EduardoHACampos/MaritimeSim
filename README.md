# MaritimeSim

**Subsea operations simulator in Unreal Engine 5.8 (C++).** A research vessel launches, flies and recovers a
work-class ROV through its stern A-frame, in irregular seas with currents, wind and real weather.

The focus is on physics and on how offshore operations actually work: the sea, the ship and the ROV are driven
by models taken from naval engineering, and the ship's motions are checked against measurements of the real vessel.

> **Source code only.** The 3D models, textures, materials and the level are not in this repository (see
> [Building](#building) and [CREDITS.txt](CREDITS.txt)).

---

## Highlights

| Area | What is simulated |
|---|---|
| **Sea** | Irregular sea from a **JONSWAP** spectrum (Hs, Tp, direction, spreading) split into **Gerstner** waves. One subsystem is the single source of truth for the water surface, so the hulls feel exactly the waves that are drawn. |
| **Ship** | **R/V Gunnerus** (NTNU, 36.25 m, 544 t) with its real dimensions. Buoyancy from probe points (with the Smith effect), 3-DOF manoeuvring (Fossen-style), azimuth thrusters, wind loads and **mean wave drift** (second-order force). |
| **Dynamic positioning** | DP with a wave filter, one PID per axis (surge, sway, yaw), wind feed-forward and thrust allocation over two azimuths and a bow tunnel thruster: holds the ship over the worksite against current, wind and waves. |
| **ROV** | **MBARI Doc Ricketts** work-class ROV (4.76 t) in **6 DOF** with added mass and drag, thrust allocation by pseudo-inverse, auto heading / depth / altitude / station keeping, 6 lamps and a pan-tilt camera. |
| **Manipulator** | 7-function hydraulic arm modelled on the Schilling Titan 4, flown joint by joint in rate control (keyboard or gamepad). |
| **LARS** | Stern A-frame, winch with a 600 m umbilical drum, **active heave compensation**, splash zone, GO/NO-GO weather limits with hysteresis, and recovery without a TMS. |
| **Umbilical** | Own cable solver: lumped masses with **position-based dynamics**, weight in water and **Morison drag** (current included); the cable's drag is fed back into the ROV. |
| **Sensors** | Forward-looking sonar (128 beams, 120° FOV), **USBL** positioning with realistic error and outliers, and telemetry over **UDP** in the formats real equipment uses (NMEA 0183 `GGA`/`VTG`/`ZDA`/`HDT`/`ROT`/`DPT`, TSS1 MRU, multiplexed ROV channels). |
| **Environment** | Current profile by depth plus tide, wind and gusts, weather fronts that build and pass, **real weather and sea state from the Open-Meteo API** for any latitude/longitude, Jerlov water types, underwater light falloff, marine snow, bubbles and silt. |
| **Multiplayer** | Host / join by IP with **crew stations** (ROV pilot, arm co-pilot, LARS operator). Physics runs on the server; clients replay state snapshots with Hermite interpolation. |
| **Scenarios** | Free run plus 6 scripted operations: launch and recovery, deep dive, manifold valve, strong current, DP station keeping and a joint operation with 2 ROVs. |
| **Data** | 10 Hz CSV recorder for every vehicle, plus a Python analysis script that checks a run against reference criteria (e.g. IMO MSC.137 manoeuvrability: turning circle and stopping distance). |

## Validation against the real ship

`Tests/MaritimeMotionTest` puts the simulated Gunnerus on DP in the sea state of a full-scale trial and compares its
motions with the vessel's measured Seapath data (NTNU Gunnerus Open Data; Wang et al., 2025).
`Tools/gunnerus_reference.py` extracts the reference values from the raw measurements.

| Case | Roll RMS (sim / real) | Pitch RMS (sim / real) | Heave RMS (sim / real) |
|---|---|---|---|
| Waves abeam | 2.77° / 2.79° | 0.52° / 0.47° | 0.169 m / 0.146 m |
| Waves at 135° | 1.95° / 1.45° | 0.74° / 0.76° | 0.150 m / 0.141 m |
| Waves end-on | 2.01° / 1.19° | 0.75° / 0.65° | 0.138 m / 0.129 m |

Roll decay: natural period **6.39 s** in the simulator against **~6.1 s** on the real ship.

Known limitation: roll damping is linear, so roll is overestimated away from beam seas. A quadratic (bilge keel)
damping term is the next step.

## Architecture

```mermaid
flowchart LR
    W[Weather<br/>dynamic or Open-Meteo] --> S[Sea spectrum<br/>JONSWAP to Gerstner]
    S --> O[OceanSubsystem<br/>single water surface]
    O --> V[Ocean mesh]
    O --> B[Hull buoyancy]
    B --> SHIP[Ship + DP]
    O --> ROV[ROV 6 DOF]
    SHIP --> LARS[LARS + winch]
    LARS --> CAB[Umbilical cable]
    CAB --> ROV
    SHIP --> T[UDP telemetry<br/>NMEA / TSS1]
    ROV --> T
    SHIP --> R[CSV recorder]
    ROV --> R
```

```
Source/MaritimeSim/
  Environment/   sea spectrum, ocean surface, seabed, dynamic and real weather, water particles
  Physics/       hull buoyancy (probe points)
  Vessels/       ship classes, propulsion, DP, wave drift, wind load, wake
  Subsea/        ROV, manipulator arm, LARS, umbilical cable, sonar, USBL
  Control/       PID controller, free camera, vehicle switching
  Network/       game mode, player controller and crew stations, state sync and net clock
  Scenario/      scenario director, markers, valve manifold
  UI/            HUD, navigation panel, menus (Slate)
  Data/          CSV recorder, UDP telemetry
  Tests/         automated tests and the playtest robot
Scripts/Editor/  editor Python: model import, materials and level setup
Tools/           test runners, packaging, telemetry console, log analysis, model preparation
```

About 25,000 lines of C++.

## Testing

Each runner starts the game on its own (editor closed) and prints PASS/FAIL with the measured numbers:

| Script | Checks |
|---|---|
| `Tools/run_sea_test.ps1` | Five sea states and wind with the ship drifting freely |
| `Tools/run_motion_test.ps1` | Ship motions against the measured R/V Gunnerus data |
| `Tools/run_dp_test.ps1` | Strong current: free drift, then DP holding position and heading |
| `Tools/run_scenario_test.ps1` | A scripted pilot plays every demo scenario to the end |
| `Tools/run_net_test.ps1` | A host and a client on the same PC, including crew stations |
| `Tools/run_playtest.ps1` | A **playtest robot** that drives the real UI with simulated keyboard, mouse and gamepad input |
| `Tools/run_battery_cool.ps1` | The whole battery, with CPU temperature monitoring and a frame cap |

## Controls

| | |
|---|---|
| **Ship** | `W/S` throttle, `A/D` rudder, `X` stop, `H` autopilot, `G` DP |
| **ROV** | `W/S` forward, `Q/E` sideways, `Space/C` up/down, `A/D` turn, `H` auto heading, `J` auto depth, `K` auto altitude, `G` station keeping, `L` release / call recovery, `F` lights, `[ ]` dimmer, `M` arm mode, `V` camera |
| **Arm** | `←/→` slew, `↑/↓` shoulder, `PgUp/PgDn` elbow, `Home/End` wrist, `R/T` rotate, `Z/X` open/close jaw, `B` stow |
| **LARS station** | `L` launch, `K` recover, `P` heave compensation, `↑/↓` winch |
| **General** | `O` menu (scenarios, weather, host/join), `Tab` next vehicle or station, `N` navigation panel, `,`/`.` sonar range, `I` HUD detail, `Insert` free camera |

A gamepad works for the ROV and the arm, and a flight stick for the ROV.

## Building

Requirements: Windows, **Unreal Engine 5.8**, Visual Studio with the *Game development with C++* workload.

1. Clone the repository.
2. Right-click `MaritimeSim.uproject` and choose *Generate Visual Studio project files*.
3. Build `MaritimeSim` in *Development Editor | Win64*.

The content (models, materials and the `L_Ocean` level) is not included. It is built from the original files
listed in [CREDITS.txt](CREDITS.txt) by the editor scripts in `Scripts/Editor/` (`import_models.py`,
`setup_water_scene.py`), run with `UnrealEditor-Cmd.exe MaritimeSim.uproject -run=pythonscript -script=<file>`.

## Credits

- R/V Gunnerus model and measured data: NTNU Gunnerus Open Data (CC BY-NC 4.0).
- Doc Ricketts ROV model: MBARI / Monterey Bay Aquarium (CC BY 4.0).
- Sand textures: Poly Haven (CC0).
- Weather and marine data: [Open-Meteo](https://open-meteo.com/) (credited on screen when used).

Details, sources and licenses in [CREDITS.txt](CREDITS.txt).
