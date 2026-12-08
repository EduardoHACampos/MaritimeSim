"""
MaritimeSim - analysis of a recorded simulation run (Saved/SimLogs/<session>/).

Runs the checks used to judge whether a vessel / ROV / LARS simulation is believable, compares them with
reference values from real standards and real equipment, and writes report.txt next to the logs.

Usage (no Python installed? Unreal ships one):
    "C:/Program Files/Epic Games/UE_5.8/Engine/Binaries/ThirdParty/Python3/Win64/python.exe" Tools/analyze_simlogs.py
    ... Tools/analyze_simlogs.py Saved/SimLogs/2026-11-17_16-00-00      (a specific session; default: newest)

Pure standard library on purpose (no numpy): it runs anywhere, including the engine's own interpreter.

References used:
  IMO MSC.137(76) (2002) Standards for Ship Manoeuvrability: advance <= 4.5 L, tactical diameter <= 5 L,
      full-astern stopping track reach <= 15 L (L = ship length). Written for ships >= 100 m, commonly used as a
      sanity reference for smaller ones.
  MBARI ROV Doc Ricketts: > 650 kgf horizontal and > 550 kgf vertical thrust, 4763 kg, 3.66 x 1.83 x 2.13 m.
  Work-class ROV spec sheets: ~2.5-3.5 kn forward; auto depth / heading hold of about +-0.1-0.3 m / +-1 deg.
  AHC vendors (e.g. Scantrol, MacGregor): 90-98 % heave compensation.
  DNV-RP-H103: slamming F = 0.5 rho Cs A v^2 in the splash zone.
"""

import csv
import glob
import math
import os
import sys

KNOT = 0.514444  # m/s


# --------------------------------------------------------------------------------------------------- data loading

def load_csv(path):
    """Returns {column: [floats]}. Non-numeric cells become None."""
    with open(path, newline="", encoding="utf-8") as f:
        rows = list(csv.reader(f))
    if not rows:
        return {}
    header = rows[0]
    data = {name: [] for name in header}
    for row in rows[1:]:
        if len(row) != len(header):
            continue  # a line cut off by a crash
        for name, cell in zip(header, row):
            try:
                data[name].append(float(cell))
            except ValueError:
                data[name].append(None)
    return data


def load_events(path):
    events = []
    if not os.path.exists(path):
        return events
    with open(path, newline="", encoding="utf-8") as f:
        for row in csv.DictReader(f):
            try:
                row["t_s"] = float(row["t_s"])
            except (ValueError, TypeError):
                continue
            events.append(row)
    return events


def load_session(path):
    info = {}
    if os.path.exists(path):
        with open(path, encoding="utf-8") as f:
            for line in f:
                if "=" in line:
                    key, value = line.rstrip("\n").split("=", 1)
                    info[key] = value
    return info


def number(info, key, default=None):
    try:
        return float(info[key].split(";")[0])
    except (KeyError, ValueError):
        return default


# ------------------------------------------------------------------------------------------------- small helpers

def rms(values):
    values = [v for v in values if v is not None]
    return math.sqrt(sum(v * v for v in values) / len(values)) if values else 0.0


def mean(values):
    values = [v for v in values if v is not None]
    return sum(values) / len(values) if values else 0.0


def detrend(values):
    m = mean(values)
    return [v - m for v in values]


def up_crossing_period(t, values):
    """Mean time between upward zero crossings: the dominant period of an oscillation."""
    v = detrend(values)
    crossings = [t[i] for i in range(1, len(v)) if v[i - 1] < 0.0 <= v[i]]
    if len(crossings) < 3:
        return None
    return (crossings[-1] - crossings[0]) / (len(crossings) - 1)


def wrap180(angle):
    return (angle + 180.0) % 360.0 - 180.0


def segments(flags, t, min_duration):
    """(start, end) index pairs where flags is true for at least min_duration seconds."""
    result, start = [], None
    for i, flag in enumerate(flags + [False]):
        if flag and start is None:
            start = i
        elif not flag and start is not None:
            if t[i - 1] - t[start] >= min_duration:
                result.append((start, i - 1))
            start = None
    return result


# ------------------------------------------------------------------------------------------------------ findings

class Report:
    def __init__(self):
        self.lines = []
        self.counts = {"OK": 0, "WARN": 0, "FAIL": 0, "INFO": 0, "TODO": 0}

    def section(self, title):
        self.lines += ["", "=" * 100, title, "=" * 100]

    def add(self, verdict, title, expected, measured, cause="", action=""):
        """One check: what was expected (with its source), what was measured, and if off, why and what to do."""
        self.counts[verdict] += 1
        self.lines.append("")
        self.lines.append("[%s] %s" % (verdict, title))
        if expected:
            self.lines.append("      expected : " + expected)
        if measured:
            self.lines.append("      measured : " + measured)
        if cause:
            self.lines.append("      likely cause : " + cause)
        if action:
            self.lines.append("      what to do   : " + action)

    def todo(self, title, how):
        self.add("TODO", title + " (not in this recording)", "", "", "", "how to test: " + how)


# ------------------------------------------------------------------------------------------------------- vessels

VESSEL_SPEED_RANGE = {  # service speed of the real vessel type, knots
    "SupportVessel": (12.0, 15.0, "MPSV/ROVSV service speed"),
    "CrewBoat": (22.0, 30.0, "fast crew supplier"),
}


def analyze_vessel(rep, name, d, info):
    kind = name.replace("vessel_", "")
    t = d["t_s"]
    L = number(info, name + ".length_m", 50.0)
    rep.section("VESSEL  %s  (L = %.1f m)" % (kind, L))

    # --- Draft: floats where Archimedes says it should?
    depth = number(info, name + ".depth_m")
    design = number(info, name + ".design_draft_m")
    calm = [i for i in range(len(t)) if abs(d["speed_kn"][i]) < 1.0 and t[i] > 20.0]
    if depth and design and calm:
        drafts = [d["water_z_m"][i] - (d["z_m"][i] - depth / 2.0) for i in calm]
        draft = mean(drafts)
        err = (draft - design) / design
        rep.add("OK" if abs(err) < 0.1 else "WARN", "Draft at rest",
                "%.2f m (Archimedes: mass / (rho * displaced volume) * depth)" % design,
                "%.2f m (%+.0f %%)" % (draft, 100 * err),
                "" if abs(err) < 0.1 else "probes/weights or the mass override differ from the design numbers",
                "" if abs(err) < 0.1 else "check MassKg, BlockCoefficient and the buoyancy probes (Draw Probes)")

    # --- Speed trial
    full = segments([th is not None and th >= 0.98 for th in d["throttle"]], t, 60.0)
    if full:
        s, e = max(full, key=lambda se: t[se[1]] - t[se[0]])
        tail = [i for i in range(s, e + 1) if t[i] >= t[e] - 15.0]
        v = mean([d["speed_kn"][i] for i in tail])
        settling = abs(d["speed_kn"][tail[-1]] - d["speed_kn"][tail[0]])
        thrust = number(info, name + ".max_thrust_kN")
        drag = number(info, name + ".surge_drag_kN_per_ms2")
        theory = math.sqrt(thrust / drag) / KNOT if thrust and drag else None
        lo, hi, label = VESSEL_SPEED_RANGE.get(kind, (0, 99, "type"))
        ok = lo <= v <= hi and settling < 0.3
        rep.add("OK" if ok else "WARN", "Speed trial (full ahead, steady)",
                "%.0f-%.0f kn (%s); model theory %.1f kn" % (lo, hi, label, theory or 0),
                "%.1f kn after %.0f s at full throttle%s" % (v, t[e] - t[s], "" if settling < 0.3 else " (still accelerating)"),
                "" if ok else ("not settled: run longer" if settling >= 0.3 else "thrust/drag balance gives a different top speed"),
                "" if ok else "hold W at 100 % for 2+ min; tune Max Thrust or Surge Drag (top speed = sqrt(thrust/drag))")
    else:
        rep.todo("Speed trial", "W to 100 % and keep a straight course for at least 2 minutes")

    # --- Turning circle (IMO)
    max_rudder = number(info, name + ".max_rudder_deg", 35.0)
    hard = segments([r is not None and abs(r) >= 0.9 * max_rudder for r in d["rudder_deg"]], t, 20.0)
    done = False
    for s, e in hard:
        h0 = d["heading_deg"][s]
        x0, y0 = d["x_m"][s], d["y_m"][s]
        dirx, diry = math.cos(math.radians(h0)), math.sin(math.radians(h0))
        turned, prev = 0.0, h0
        advance = transfer = tactical = None
        for i in range(s, e + 1):
            turned += abs(wrap180(d["heading_deg"][i] - prev))
            prev = d["heading_deg"][i]
            along = (d["x_m"][i] - x0) * dirx + (d["y_m"][i] - y0) * diry
            across = abs(-(d["x_m"][i] - x0) * diry + (d["y_m"][i] - y0) * dirx)
            if advance is None and turned >= 90.0:
                advance, transfer = along, across
            if tactical is None and turned >= 180.0:
                tactical = across
                break
        if advance is None:
            continue
        done = True
        v0 = d["speed_kn"][s]
        rep.add("OK" if advance <= 4.5 * L else "FAIL", "Turning circle - advance",
                "<= 4.5 L = %.0f m (IMO MSC.137(76))" % (4.5 * L),
                "%.0f m = %.1f L (approach %.1f kn)" % (advance, advance / L, v0),
                "" if advance <= 4.5 * L else "rudder too weak or yaw damping too high for the hull",
                "" if advance <= 4.5 * L else "raise Rudder Force or lower Yaw Damping (Propulsion)")
        if tactical is not None:
            rep.add("OK" if tactical <= 5.0 * L else "FAIL", "Turning circle - tactical diameter",
                    "<= 5 L = %.0f m (IMO MSC.137(76)); real offshore vessels ~3-4 L" % (5 * L),
                    "%.0f m = %.1f L" % (tactical, tactical / L),
                    "" if tactical <= 5 * L else "turns too wide",
                    "" if tactical <= 5 * L else "raise Rudder Force or lower Yaw Damping")
            rate = mean([abs(d["yaw_rate_dps"][i]) for i in range(max(s, e - 50), e + 1)])
            rep.add("INFO", "Steady turn rate", "", "%.2f deg/s at %.1f kn" % (rate, mean([d['speed_kn'][i] for i in range(max(s, e - 50), e + 1)])))
        break
    if not done:
        rep.todo("Turning circle (IMO)", "full speed on a straight course, then hold A or D (full rudder) until the heading changed 360 deg")

    # --- Stopping
    stops = []
    for i in range(1, len(t)):
        if d["throttle"][i - 1] is not None and d["throttle"][i - 1] >= 0.9 and d["throttle"][i] <= 0.05 and d["speed_kn"][i] > 3.0:
            stops.append(i)
    if stops:
        s = stops[0]
        dist, j = 0.0, s
        while j + 1 < len(t) and abs(d["speed_kn"][j]) > 0.3:
            dist += math.hypot(d["x_m"][j + 1] - d["x_m"][j], d["y_m"][j + 1] - d["y_m"][j])
            j += 1
        astern = min(d["throttle"][s:j + 1]) < -0.5
        stopped = abs(d["speed_kn"][j]) <= 0.3
        rep.add(("OK" if dist <= 15 * L else "FAIL") if astern else "INFO",
                "Stopping (%s)" % ("crash stop, full astern" if astern else "throttle to zero, coasting"),
                "full astern track reach <= 15 L = %.0f m (IMO MSC.137(76))" % (15 * L),
                "%.0f m = %.1f L in %.0f s from %.1f kn%s" % (dist, dist / L, t[j] - t[s], d["speed_kn"][s], "" if stopped else " (not stopped yet when the log ended)"),
                "" if astern else "IMO tests the crash stop with full astern; coasting is only informative")
    else:
        rep.todo("Crash stop (IMO)", "full speed, then X and hold S to full astern until the vessel stops")

    # --- Motions in waves
    rest = [i for i in range(len(t)) if t[i] > 20.0]
    if len(rest) > 300:
        tt = [t[i] for i in rest]
        roll = [d["roll_deg"][i] for i in rest]
        pitch = [d["pitch_deg"][i] for i in rest]
        heave = [d["z_m"][i] for i in rest]
        tr = up_crossing_period(tt, roll)
        rep.add("INFO", "Roll", "real ships: natural roll period ~8-14 s for offshore vessels, 5-8 s small craft",
                "RMS %.2f deg, max %.2f deg, dominant period %s" % (rms(detrend(roll)), max(abs(r) for r in roll), "%.1f s" % tr if tr else "n/a"))
        tp = up_crossing_period(tt, pitch)
        rep.add("INFO", "Pitch", "", "RMS %.2f deg, max %.2f deg, dominant period %s" % (rms(detrend(pitch)), max(abs(p) for p in pitch), "%.1f s" % tp if tp else "n/a"))
        hs = number(info, "ocean.hs_m", 0.0)
        th = up_crossing_period(tt, heave)
        rep.add("INFO", "Heave", "a vessel much longer than the waves heaves much less than Hs/4 = %.2f m RMS (sea surface)" % (hs / 4),
                "RMS %.2f m, dominant period %s" % (rms(detrend(heave)), "%.1f s" % th if th else "n/a"))


# ---------------------------------------------------------------------------------------------------------- ROV

def analyze_rov(rep, d, info):
    rep.section("ROV")
    t = d["t_s"]
    free = [i for i in range(len(t)) if d["docked"][i] == 0.0 and d["submerged_fraction"][i] > 0.99]
    if not free:
        rep.todo("ROV flight", "launch the ROV (LARS to depth, then L on the ROV) and fly it")
        return

    hk = number(info, "rov.horizontal_thruster_kN", 2.26)
    vk = number(info, "rov.vertical_thruster_kN", 1.8)
    drag = [float(x) for x in info.get("rov.drag_kN_per_ms2", "2.7;3.5;4.5").split(";")]
    fx = 4 * math.cos(math.radians(45)) * hk
    theory = (math.sqrt(fx / drag[0]), math.sqrt(fx / drag[1]), math.sqrt(3 * vk / drag[2]))
    measured = (max(abs(d["surge_ms"][i]) for i in free), max(abs(d["sway_ms"][i]) for i in free), max(abs(d["heave_ms"][i]) for i in free))
    for axis, ref, th, m in zip(("forward", "sideways", "vertical"), ((2.5, 3.5), (1.5, 3.0), (1.0, 2.5)), theory, measured):
        mkn = m / KNOT
        ok = ref[0] <= mkn <= ref[1]
        rep.add("OK" if ok else "INFO", "Max speed " + axis,
                "work-class ROV ~%.1f-%.1f kn; model theory %.1f kn" % (ref[0], ref[1], th / KNOT),
                "%.2f m/s = %.1f kn" % (m, mkn),
                "" if ok else ("maybe never flown at full thrust on this axis" if mkn < ref[0] else "drag too low for a bluff frame"),
                "" if ok else "fly at full thrust for 20 s on this axis; tune DragKN")

    def hold(flag, value, target, title, unit, limit, wrap=False):
        seg = segments([d[flag][i] == 1.0 for i in range(len(t))], t, 20.0)
        if not seg:
            rep.todo(title, "turn it on and leave the sticks alone for at least 30 s")
            return
        errs = []
        for s, e in seg:
            for i in range(s, e + 1):
                if t[i] - t[s] > 5.0:  # skip the settling right after engaging
                    err = d[value][i] - d[target][i]
                    errs.append(wrap180(err) if wrap else err)
        if not errs:
            return
        r = rms(errs)
        rep.add("OK" if r <= limit else "WARN", title, "RMS error <= %.2f %s (typical spec)" % (limit, unit),
                "RMS %.3f %s, max %.3f %s" % (r, unit, max(abs(x) for x in errs), unit),
                "" if r <= limit else "controller too soft, or disturbed (waves near the surface, tether pull)",
                "" if r <= limit else "raise Kp/Kd of the PID, or test deeper than ~20 m")

    hold("auto_depth", "depth_m", "target_depth_m", "Auto depth hold", "m", 0.3)
    hold("auto_heading", "heading_deg", "target_heading_deg", "Auto heading hold", "deg", 1.5, wrap=True)
    hold("auto_altitude", "altitude_m", "target_altitude_m", "Auto altitude hold", "m", 0.3)

    seg = segments([d["station_keeping"][i] == 1.0 for i in range(len(t))], t, 20.0)
    if seg:
        errs = [math.hypot(d["x_m"][i] - d["station_target_x_m"][i], d["y_m"][i] - d["station_target_y_m"][i])
                for s, e in seg for i in range(s, e + 1) if t[i] - t[s] > 5.0]
        r = rms(errs)
        rep.add("OK" if r <= 0.5 else "WARN", "Station keeping", "horizontal error RMS <= 0.5 m (DVL-aided, typical)",
                "RMS %.2f m, max %.2f m" % (r, max(errs) if errs else 0),
                "" if r <= 0.5 else "position PID too soft, or current/tether pulling",
                "" if r <= 0.5 else "raise StationSurgePID/StationSwayPID Kp and Kd")
    else:
        rep.todo("Station keeping", "G, then leave the sticks alone for 30 s")

    turns = max(abs(d["tether_turns"][i]) for i in free)
    rep.add("OK" if turns < 3 else "WARN", "Tether twist", "< ~3 turns before the pilot unwinds (kinks damage the tether)",
            "%.1f turns" % turns, "" if turns < 3 else "many turns in the same direction",
            "" if turns < 3 else "turn back the other way; real consoles show a turns counter for this reason")


# --------------------------------------------------------------------------------------------------------- LARS

def analyze_lars(rep, d, info, events):
    rep.section("LARS")
    t = d["t_s"]
    states = [int(s) for s in d["state"]]
    if max(states) == 0:
        rep.todo("Launch", "on the support vessel press L and let the TMS reach working depth")
        return

    # Phase durations from the recorded states.
    names = {0: "Stowed", 1: "LiftingToLatch", 2: "Overboarding", 3: "Lowering", 4: "AtDepth", 5: "Recovering", 6: "Inboarding", 7: "LoweringToDeck"}
    durations, start = {}, 0
    for i in range(1, len(states) + 1):
        if i == len(states) or states[i] != states[start]:
            durations.setdefault(names[states[start]], 0.0)
            durations[names[states[start]]] += t[i - 1] - t[start]
            start = i
    rep.add("INFO", "Time per phase", "", ", ".join("%s %.0f s" % (k, v) for k, v in durations.items() if k != "Stowed"))

    swl = number(info, "lars.swl_kN", 150.0)
    peak = max(d["tension_kN"])
    rep.add("OK" if peak <= swl else "FAIL", "Peak line tension", "<= SWL %.0f kN" % swl, "%.1f kN" % peak,
            "" if peak <= swl else "snatch/slam load: lowering too fast through the splash zone, or AHC off in waves",
            "" if peak <= swl else "lower Splash Zone Speed, keep AHC on, or tighten the weather limits")

    splash = [i for i in range(len(t)) if states[i] in (3, 5) and -2.0 <= d["tms_depth_m"][i] <= 3.0]
    if splash:
        rep.add("INFO", "Splash zone", "slamming per DNV-RP-H103: F = 0.5 rho Cs A v^2",
                "max tension %.1f kN while crossing the surface, crossing time %.0f s" % (max(d["tension_kN"][i] for i in splash), len(splash) * (t[1] - t[0])))

    # Heave compensation efficiency: how much of the A-frame tip's vertical motion reaches the TMS.
    sheave_v = [0.0] + [(d["sheave_z_m"][i] - d["sheave_z_m"][i - 1]) / (t[i] - t[i - 1]) for i in range(1, len(t))]
    for ahc, label in ((1.0, "AHC on"), (0.0, "AHC off")):
        idx = [i for i in range(len(t)) if states[i] == 4 and d["ahc"][i] == ahc]
        if len(idx) < 100:
            if ahc == 1.0:
                rep.todo("Heave compensation (AHC on)", "leave the TMS at depth for 30 s")
            else:
                rep.todo("Heave compensation (AHC off)", "with the TMS at depth, press P on the support vessel and wait 30 s")
            continue
        tip = rms(detrend([sheave_v[i] for i in idx]))
        tms = rms(detrend([d["tms_vz_ms"][i] for i in idx]))
        eff = 100.0 * (1.0 - tms / tip) if tip > 1e-4 else 100.0
        tension_sd = rms(detrend([d["tension_kN"][i] for i in idx]))
        if ahc == 1.0:
            rep.add("OK" if eff >= 90 else "WARN", "Heave compensation, " + label, "90-98 % of the tip motion removed (AHC vendors)",
                    "%.0f %% removed (tip %.3f m/s RMS -> TMS %.3f m/s RMS); tension varies +-%.1f kN RMS" % (eff, tip, tms, tension_sd),
                    "" if eff >= 90 else "winch can't keep up with the tip speed",
                    "" if eff >= 90 else "raise Max Compensation Speed")
        else:
            rep.add("INFO", "Heave compensation, " + label, "",
                    "TMS follows the ship: %.3f m/s RMS vertical; tension varies +-%.1f kN RMS" % (tms, tension_sd))

    nogo = [e for e in events if e.get("source") == "lars" and e.get("event") == "NO-GO"]
    rep.add("INFO", "Weather limit events", "", "%d NO-GO periods" % len(nogo))


# --------------------------------------------------------------------------------------------------------- main

def main():
    project = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    if len(sys.argv) > 1:
        folder = sys.argv[1]
    else:
        sessions = sorted(glob.glob(os.path.join(project, "Saved", "SimLogs", "*")))
        if not sessions:
            print("No recordings found in Saved/SimLogs. Press Play in the editor first: recording is automatic.")
            return 1
        folder = sessions[-1]

    info = load_session(os.path.join(folder, "session.txt"))
    events = load_events(os.path.join(folder, "events.csv"))
    rep = Report()
    rep.lines += ["MaritimeSim - simulation run analysis", "session : " + os.path.basename(folder),
                  "sea     : Hs %s m" % info.get("ocean.hs_m", "?")]

    for path in sorted(glob.glob(os.path.join(folder, "vessel_*.csv"))):
        name = os.path.splitext(os.path.basename(path))[0]
        d = load_csv(path)
        if d.get("t_s"):
            analyze_vessel(rep, name, d, info)

    rov = os.path.join(folder, "rov.csv")
    if os.path.exists(rov):
        analyze_rov(rep, load_csv(rov), info)
    lars = os.path.join(folder, "lars.csv")
    if os.path.exists(lars):
        analyze_lars(rep, load_csv(lars), info, events)

    c = rep.counts
    rep.lines += ["", "-" * 100, "summary: %d OK, %d WARN, %d FAIL, %d INFO, %d not tested yet" % (c["OK"], c["WARN"], c["FAIL"], c["INFO"], c["TODO"])]
    text = "\n".join(rep.lines) + "\n"
    with open(os.path.join(folder, "report.txt"), "w", encoding="utf-8") as f:
        f.write(text)
    print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
