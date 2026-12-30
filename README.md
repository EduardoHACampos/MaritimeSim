<div align="center">

# 🌊 MaritimeSim

### Subsea operations simulator in Unreal Engine 5.8 (C++)

A research vessel launches, flies and recovers a work-class ROV through its stern A-frame,<br>
in irregular seas with currents, wind and real weather.

![Unreal Engine 5.8](https://img.shields.io/badge/Unreal_Engine-5.8-313131?style=for-the-badge&logo=unrealengine&logoColor=white)
![C++](https://img.shields.io/badge/C%2B%2B-00599C?style=for-the-badge&logo=cplusplus&logoColor=white)
![Windows](https://img.shields.io/badge/Windows-0078D6?style=for-the-badge&logo=windows&logoColor=white)
![Multiplayer](https://img.shields.io/badge/Multiplayer-crew_stations-6E40C9?style=for-the-badge)
![Validated](https://img.shields.io/badge/Validated-R%2FV_Gunnerus_data-0F6FC6?style=for-the-badge)

[Demo](#-demo) •
[Highlights](#-highlights) •
[Validation](#-validation-against-the-real-ship) •
[Architecture](#-architecture) •
[Testing](#-testing) •
[Controls](#-controls) •
[Building](#-building)

</div>

<p align="center">
  <img src="docs/images/hero_rov_chase.jpg" alt="The Doc Ricketts ROV underwater, its umbilical rising to the surface" width="100%">
</p>

---

The focus is on physics and on how offshore operations actually work: the sea, the ship and the ROV are driven by
models taken from naval engineering, and the ship's motions are checked against measurements of the real vessel.

> [!NOTE]
> **Source code only.** The 3D models, textures, materials and the level are not in this repository
> (see [Building](#-building) and [CREDITS.txt](CREDITS.txt)).
> A packaged Windows build that runs without Unreal is on the
> [Releases](https://github.com/EduardoHACampos/MaritimeSim/releases/latest) page.

## 🎬 Demo

<table>
  <tr>
    <td width="50%"><img src="docs/images/launch.gif" alt="Launch through the stern A-frame"></td>
    <td width="50%"><img src="docs/images/valve.gif" alt="Manipulator turning a manifold valve"></td>
  </tr>
  <tr>
    <td align="center"><sub><b>Launch</b> (4× speed): the winch lifts the ROV into the A-frame docking head, the A-frame swings out over the stern and lowers it into the water</sub></td>
    <td align="center"><sub><b>Manifold valve</b> (2× speed): the 7-function arm reaches out, grips the T-handle and gives it a quarter turn until the indicator turns green</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/images/rough_sea_dp.gif" alt="The ship pitching and rolling on DP in rough seas"></td>
    <td width="50%"><img src="docs/images/recovery.gif" alt="ROV recovery at the stern"></td>
  </tr>
  <tr>
    <td align="center"><sub><b>Rough sea</b> (real time, Hs 2.9 m, 24 kn wind): the ship pitches and rolls while DP holds it on station; the weather limits put the LARS on NO-GO</sub></td>
    <td align="center"><sub><b>Recovery</b> (5× speed): the ROV waits in the recovery ring behind the stern, then the winch lifts it and the A-frame swings it back on deck</sub></td>
  </tr>
</table>

<p align="center">
  <img src="docs/images/telemetry_console.gif" alt="Telemetry console decoding the NMEA and ROV streams live" width="85%"><br>
  <sub><b>Telemetry console</b> (real time, during a recovery): opens on its own when the simulator starts and decodes
  every instrument stream live (GNSS, gyro, motion sensor, echo sounder, ROV channels, LARS)</sub>
</p>

## ✨ Highlights

### 🌊 Sea and weather
- **Irregular sea** from a **JONSWAP** spectrum (Hs, Tp, direction, spreading) split into **Gerstner** waves.
- **One source of truth for the water:** physics and rendering ask the same subsystem where the surface is, so the
  hulls feel exactly the waves that are drawn.
- **Real weather and sea state from the Open-Meteo API** for any latitude/longitude, or dynamic weather fronts that
  build up and pass.
- Current profile by depth plus tide, wind and gusts, Jerlov water types, underwater light falloff, marine snow,
  bubbles and silt.

### 🚢 Ship
- **R/V Gunnerus** (NTNU research vessel, 36.25 m, 544 t) with its real dimensions.
- Buoyancy from probe points (with the Smith effect), 3-DOF manoeuvring (Fossen-style), wind loads and
  **mean wave drift** (second-order wave force).
- **Dynamic positioning (DP):** wave filter, one PID per axis (surge, sway, yaw), wind feed-forward and thrust
  allocation over two azimuths and a bow tunnel thruster.

### 🤖 ROV and subsea
- **MBARI Doc Ricketts** work-class ROV (4.76 t) in **6 DOF**, with added mass, drag and thrust allocation by
  pseudo-inverse; auto heading, depth, altitude and station keeping.
- **7-function manipulator** modelled on the Schilling Titan 4, flown joint by joint in rate control.
- **LARS:** stern A-frame, winch with a 600 m umbilical drum, **active heave compensation**, splash zone, GO/NO-GO
  weather limits with hysteresis, recovery without a TMS.
- **Umbilical cable solver:** lumped masses with **position-based dynamics**, weight in water and **Morison drag**
  (current included), with the cable's drag fed back into the ROV.
- **Sensors:** forward-looking sonar (128 beams, 120° FOV) and **USBL** positioning with realistic error and outliers.

### 🌐 Multiplayer, data and tools
- **Crew stations** over the network: ROV pilot, arm co-pilot and LARS operator. Physics runs on the server; clients
  replay state snapshots with Hermite interpolation.
- **Telemetry over UDP** in the formats real equipment uses: NMEA 0183 (`GGA`, `VTG`, `ZDA`, `HDT`, `ROT`, `DPT`),
  TSS1 motion sensor and multiplexed ROV channels. A Python console opens in its own window when the simulator
  starts, in the editor and in the packaged game (which ships a minimal Python, nothing to install), checks every
  checksum, decodes the streams live and closes with the simulator (`-NoTelemetryConsole` turns it off).
- **Scenarios:** free run plus 6 scripted operations (launch and recovery, deep dive, manifold valve, strong
  current, DP station keeping, joint operation with 2 ROVs).
- **Data logging:** 10 Hz CSV recorder for every vehicle and a Python script that checks a run against reference
  criteria (e.g. IMO MSC.137 manoeuvrability: turning circle and stopping distance).

## 📊 Validation against the real ship

`Tests/MaritimeMotionTest` puts the simulated Gunnerus on DP in the sea state of a full-scale trial and compares its
motions with the vessel's measured Seapath data (NTNU Gunnerus Open Data; Wang et al., 2025).
`Tools/gunnerus_reference.py` extracts the reference values from the raw measurements.

| Case | Roll RMS<br><sub>sim / real</sub> | Pitch RMS<br><sub>sim / real</sub> | Heave RMS<br><sub>sim / real</sub> |
|:--|:--:|:--:|:--:|
| Waves abeam | **2.77°** / 2.79° | **0.52°** / 0.47° | **0.169 m** / 0.146 m |
| Waves at 135° | **1.95°** / 1.45° | **0.74°** / 0.76° | **0.150 m** / 0.141 m |
| Waves end-on | **2.01°** / 1.19° | **0.75°** / 0.65° | **0.138 m** / 0.129 m |

Roll decay: natural period **6.39 s** in the simulator against **~6.1 s** on the real ship.

> [!IMPORTANT]
> **Known limitation:** roll damping is linear, so roll is overestimated away from beam seas. A quadratic
> (bilge keel) damping term is the next step.

## 🧩 Architecture

```mermaid
flowchart TD
    W["Weather<br/>dynamic or Open-Meteo"] --> S["Sea spectrum<br/>JONSWAP to Gerstner"]
    S --> O["OceanSubsystem<br/>single water surface"]
    O --> V["Ocean mesh"]
    O --> B["Hull buoyancy"]
    B --> SHIP["Ship + DP"]
    O --> ROV["ROV 6 DOF"]
    SHIP --> LARS["LARS + winch"]
    LARS --> CAB["Umbilical cable"]
    CAB --> ROV
    SHIP --> T["UDP telemetry<br/>NMEA / TSS1"]
    ROV --> T
    SHIP --> R["CSV recorder"]
    ROV --> R

    classDef env fill:#0f6fc6,stroke:#0a4f8f,color:#ffffff
    classDef veh fill:#1f8a5b,stroke:#156343,color:#ffffff
    classDef out fill:#6e40c9,stroke:#4f2d93,color:#ffffff
    class W,S,O,V env
    class B,SHIP,ROV,LARS,CAB veh
    class T,R out
```

<details>
<summary><b>📁 Project structure</b> (about 25,000 lines of C++)</summary>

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

</details>

## 🧪 Testing

Each runner starts the game on its own (editor closed) and prints PASS/FAIL with the measured numbers.

| Script | What it checks |
|:--|:--|
| `Tools/run_sea_test.ps1` | Five sea states and wind with the ship drifting freely |
| `Tools/run_motion_test.ps1` | Ship motions against the measured R/V Gunnerus data |
| `Tools/run_dp_test.ps1` | Strong current: free drift, then DP holding position and heading |
| `Tools/run_scenario_test.ps1` | A scripted pilot plays every demo scenario to the end |
| `Tools/run_net_test.ps1` | A host and a client on the same PC, including crew stations |
| `Tools/run_playtest.ps1` | A **playtest robot** that drives the real UI with simulated keyboard, mouse and gamepad input |
| `Tools/run_battery_cool.ps1` | The whole battery, with CPU temperature monitoring and a frame cap |

## 🎮 Controls

<details>
<summary><b>Keyboard</b> (gamepad works for the ROV and the arm, flight stick for the ROV)</summary>

| | |
|:--|:--|
| **Ship** | `W/S` throttle · `A/D` rudder · `X` stop · `H` autopilot · `G` DP |
| **ROV** | `W/S` forward · `Q/E` sideways · `Space/C` up/down · `A/D` turn · `H` auto heading · `J` auto depth · `K` auto altitude · `G` station keeping · `L` release / call recovery · `F` lights · `[ ]` dimmer · `M` arm mode · `V` camera |
| **Arm** | `←/→` slew · `↑/↓` shoulder · `PgUp/PgDn` elbow · `Home/End` wrist · `R/T` rotate · `Z/X` open/close jaw · `B` stow |
| **LARS station** | `L` launch · `K` recover · `P` heave compensation · `↑/↓` winch |
| **General** | `O` menu (scenarios, weather, host/join) · `Tab` next vehicle or station · `N` navigation panel · `,` `.` sonar range · `I` HUD detail · `Insert` free camera |

</details>

## 🛠️ Building

**Requirements:** Windows, **Unreal Engine 5.8**, Visual Studio with the *Game development with C++* workload.

1. Clone the repository.
2. Right-click `MaritimeSim.uproject` and choose *Generate Visual Studio project files*.
3. Build `MaritimeSim` in *Development Editor | Win64*.

The content (models, materials and the `L_Ocean` level) is not included. It is built from the original files listed
in [CREDITS.txt](CREDITS.txt) by the editor scripts in `Scripts/Editor/` (`import_models.py`,
`setup_water_scene.py`), run with:

```powershell
UnrealEditor-Cmd.exe MaritimeSim.uproject -run=pythonscript -script=<file>
```

## 🙏 Credits

| Content | Source | License |
|:--|:--|:--|
| R/V Gunnerus model and measured data | NTNU Gunnerus Open Data | CC BY-NC 4.0 |
| Doc Ricketts ROV model | MBARI / Monterey Bay Aquarium | CC BY 4.0 |
| Sand textures | Poly Haven | CC0 |
| Weather and marine data | [Open-Meteo](https://open-meteo.com/) (credited on screen) | CC BY 4.0 |

Details and links in [CREDITS.txt](CREDITS.txt).
