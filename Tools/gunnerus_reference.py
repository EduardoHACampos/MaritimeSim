"""
MaritimeSim - reference motions of R/V Gunnerus from full-scale measurements (NTNU Gunnerus Open Data,
wave-shielding experiment 31 Oct 2023; Wang et al. 2025, Ocean Engineering 320, 120189; data CC BY-NC 4.0).

Reads the Seapath (GNSS + MRU) log at 2 Hz and, for each of the seven cases (the vessel on DP, turned 15 deg
between cases), computes roll / pitch / heave RMS and dominant period. Those are the numbers a simulation of
Gunnerus in the same sea (Hs ~0.7 m, Tp ~6-8 s, two wind seas ~90 deg apart) should reproduce.

    python Tools/gunnerus_reference.py          (Unreal's own python.exe works: no packages needed)

Writes ExternalData/gunnerus/wave-shielding-2023/reference_motions.txt
"""

import csv
import gzip
import math
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = os.path.join(ROOT, "ExternalData", "gunnerus", "wave-shielding-2023")


def rms_detrended(values):
    m = sum(values) / len(values)
    return math.sqrt(sum((v - m) ** 2 for v in values) / len(values))


def up_crossing_period(times, values):
    m = sum(values) / len(values)
    v = [x - m for x in values]
    crossings = [times[i] for i in range(1, len(v)) if v[i - 1] < 0.0 <= v[i]]
    if len(crossings) < 3:
        return float("nan")
    return (crossings[-1] - crossings[0]) / (len(crossings) - 1)


def seconds(stamp):
    # "2023-10-31T10:00:00.241Z" -> seconds of the day
    hh, mm, ss = stamp[11:-1].split(":")
    return int(hh) * 3600 + int(mm) * 60 + float(ss)


def main():
    cases = {}
    with open(os.path.join(DATA, "cases.csv"), newline="") as f:
        for row in csv.DictReader(f):
            cases[int(row["case"])] = row

    series = {}
    with gzip.open(os.path.join(DATA, "data", "seapath_2hz.csv.gz"), "rt", newline="") as f:
        for row in csv.DictReader(f):
            case = int(float(row["case"] or 0))
            if case == 0:
                continue  # turning between cases
            try:
                sample = (seconds(row["time_utc"]), float(row["roll_deg"]), float(row["pitch_deg"]), -float(row["heave_down_m"]))
            except ValueError:
                continue  # empty cell
            series.setdefault(case, []).append(sample)

    buoy = []
    with open(os.path.join(DATA, "data", "wave_buoy_params.csv"), newline="") as f:
        for row in csv.DictReader(f):
            buoy.append("  %s  Hm0 %.2f m  Tp %.1f s  Tm02 %.1f s  mean dir %s deg" % (
                row["time_utc"][11:16], float(row["hm0_m"]), float(row["tp_s"]), float(row["tm02_s"]), row["mean_dir_deg"]))

    lines = [
        "R/V Gunnerus - measured motions on DP (Seapath MRU, 2 Hz), 31 Oct 2023, Breisundet (Norway)",
        "Vessel: Loa 36.25 m, B 9.6 m, T 2.7 m, displacement 543.8 t (paper Table 2)",
        "Sea: two wind seas ~6 s, ~90 deg apart; RangeFinder Hs ~0.7 m (paper uses this); WaveX Hm0 ~1.7 m",
        "Wave buoy (sheltered side) blocks:",
    ] + buoy + [
        "",
        "case  angle to wave1  wave2   roll RMS  period   pitch RMS  period   heave RMS  period   samples",
    ]
    for case in sorted(series):
        s = series[case]
        t = [x[0] for x in s]
        roll = [x[1] for x in s]
        pitch = [x[2] for x in s]
        heave = [x[3] for x in s]
        c = cases[case]
        lines.append("%4d   %6s deg     %5s deg   %5.2f deg %5.1f s   %5.2f deg %5.1f s   %5.3f m  %5.1f s   %d" % (
            case, c["angle_to_wave1_deg"], c["angle_to_wave2_deg"],
            rms_detrended(roll), up_crossing_period(t, roll),
            rms_detrended(pitch), up_crossing_period(t, pitch),
            rms_detrended(heave), up_crossing_period(t, heave), len(s)))

    text = "\n".join(lines) + "\n"
    with open(os.path.join(DATA, "reference_motions.txt"), "w", encoding="utf-8") as f:
        f.write(text)
    print(text)


if __name__ == "__main__":
    main()
