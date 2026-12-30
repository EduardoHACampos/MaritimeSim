"""
MaritimeSim - telemetry console (the "surface computer" listening to the vessel network).

Listens on one UDP port per device, exactly like software on a real vessel listens to its instruments, checks each
NMEA sentence's checksum, decodes it and shows it live; the ROV stream is de-multiplexed channel by channel.
Every received line is also written to Saved/Telemetry/telemetry_<date_time>.log for later analysis.

The simulator opens this automatically in a cmd window when Play starts (UTelemetrySubsystem), in the editor and in
the packaged game, and passes "--parent <pid>": the console closes itself when that process ends. By hand:
    "C:/Program Files/Epic Games/UE_5.8/Engine/Binaries/ThirdParty/Python3/Win64/python.exe" Tools/telemetry_console.py

Standard library only (socket, select): runs with Unreal's bundled Python.
"""

import collections
import datetime
import os
import select
import socket
import sys
import time

PORTS = collections.OrderedDict([
    (10110, "GNSS (DGNSS receiver)"),
    (10111, "Gyro compass"),
    (10112, "MRU (motion reference unit)"),
    (10113, "Echo sounder"),
    (10120, "ROV umbilical MUX"),
    (10130, "LARS / winch"),
])
MUX_CHANNELS = {0: "Heartbeat", 1: "AHRS / gyro", 2: "Depth sensor", 3: "DVL (PD6)", 4: "Altimeter", 5: "Thrusters", 6: "Manipulator"}
STALE_S = 3.0

GREEN, YELLOW, RED, CYAN, GREY, BOLD, RESET = "\x1b[92m", "\x1b[93m", "\x1b[91m", "\x1b[96m", "\x1b[90m", "\x1b[1m", "\x1b[0m"


# ------------------------------------------------------------------------------------------------------- decoding

def nmea_checksum_ok(line):
    """NMEA 0183: XOR of every character between '$' and '*', written as two hex digits after the '*'."""
    if not line.startswith("$") or "*" not in line:
        return None
    body, given = line[1:].split("*", 1)
    value = 0
    for ch in body:
        value ^= ord(ch)
    try:
        return value == int(given[:2], 16)
    except ValueError:
        return False


def nmea_fields(line):
    return line[1:].split("*", 1)[0].split(",")


def lat_lon(value, hemisphere, degree_digits):
    """'ddmm.mmmm' -> degrees and minutes for display."""
    try:
        degrees = int(value[:degree_digits])
        minutes = float(value[degree_digits:])
    except ValueError:
        return "?"
    return "%d deg %06.3f' %s" % (degrees, minutes, hemisphere)


def decode_nmea(line):
    f = nmea_fields(line)
    kind = f[0][2:] if len(f[0]) >= 5 else f[0]
    try:
        if kind == "GGA":
            quality = {"0": "no fix", "1": "GNSS", "2": "DGNSS", "4": "RTK"}.get(f[6], f[6])
            return "%s  %s   fix %s, %s sats, HDOP %s" % (lat_lon(f[2], f[3], 2), lat_lon(f[4], f[5], 3), quality, f[7], f[8])
        if kind == "VTG":
            return "course over ground %s deg, speed %s kn" % (f[1], f[5])
        if kind == "ZDA":
            return "UTC %s:%s:%s  %s-%s-%s" % (f[1][0:2], f[1][2:4], f[1][4:6], f[4], f[3], f[2])
        if kind == "HDT":
            return "true heading %s deg" % f[1]
        if kind == "ROT":
            return "rate of turn %s deg/min (%.2f deg/s)" % (f[1], float(f[1]) / 60.0)
        if kind == "DPT":
            return "%s m below transducer + %s m transducer depth = %.1f m of water" % (f[1], f[2], float(f[1]) + float(f[2]))
        if f[0] == "PRDID":
            return "pitch %s  roll %s  heading %s deg" % (f[1], f[2], f[3])
        if f[0] == "PTHR":
            return "horizontal %s %s %s %s N, vertical %s N each" % tuple(f[1:6])
        if f[0] == "PMANIP":
            return "swing %s  shoulder %s  elbow %s  wrist %s  rotate %s deg  jaw %s cm  %s" % (
                f[1], f[2], f[3], f[4], f[5], f[6], "stowed" if f[7] == "1" else "OUT (not stowed)")
        if f[0] == "PLARS":
            return "%s  A-frame %s deg  umbilical %s m  depth %s m  tension %s kN  AHC %s  %s" % (
                f[2], f[3], f[4], f[5], f[6], "on" if f[7] == "1" else "OFF", "GO" if f[8] == "1" else "NO-GO")
    except (IndexError, ValueError):
        return "(malformed)"
    return ""


def decode_tss1(line):
    """TSS1 ':XXAAAA MHHHHQMRRRR MPPPP' - fixed width, no checksum (that's how the format is)."""
    try:
        sign = lambda c: -1.0 if c == "-" else 1.0
        heave = sign(line[8]) * int(line[9:13]) / 100.0
        status = {"F": "fully aided", "f": "aided, settling", "H": "heading aided", "U": "unaided"}.get(line[13], line[13])
        roll = sign(line[14]) * int(line[15:19]) / 100.0
        pitch = sign(line[20]) * int(line[21:25]) / 100.0
        accel = int(line[3:7], 16)
        accel = (accel - 65536 if accel >= 32768 else accel) * 0.0625 / 100.0
        return "heave %+.2f m  roll %+.2f deg  pitch %+.2f deg  vert.accel %+.2f m/s2  (%s)" % (heave, roll, pitch, accel, status)
    except (IndexError, ValueError):
        return "(malformed TSS1)"


def decode_mux(channel, payload):
    if channel == 0:
        return "watchdog counter " + payload.split(",")[-1]
    if channel == 2 and payload.startswith("*0001"):
        dbar = float(payload[5:])
        return "%.3f dbar = %.2f m depth" % (dbar, dbar * 0.9929)
    if channel == 3 and payload.startswith(":BI"):
        p = payload.split(",")
        lock = "bottom lock" if p[4].strip() == "A" else "NO bottom lock"
        return "fwd %+.2f  stbd %+.2f  up %+.2f m/s  %s" % (int(p[2]) / 1000.0, int(p[1]) / 1000.0, int(p[3]) / 1000.0, lock)
    if channel == 3 and payload.startswith(":BD"):
        p = payload.split(",")
        return "moved E %.1f  N %.1f  U %.1f m, range to bottom %.2f m" % (float(p[1]), float(p[2]), float(p[3]), float(p[4]))
    if channel == 4 and payload.endswith("m"):
        return "altitude %.2f m above the seabed" % float(payload[:-1])
    if payload.startswith("$"):
        return decode_nmea(payload)
    return ""


# ------------------------------------------------------------------------------------------------------- console

class Port:
    def __init__(self, number, name):
        self.number, self.name = number, name
        self.times = collections.deque()
        self.last = 0.0
        self.ok = self.bad = 0
        self.lines = collections.OrderedDict()  # sentence key -> (raw, decoded)


def parent_watch():
    """'--parent <pid>' (the simulator that opened this console): returns a function telling whether it still runs."""
    try:
        pid = int(sys.argv[sys.argv.index("--parent") + 1])
        import _winapi  # built into CPython on Windows (subprocess uses it)
        handle = _winapi.OpenProcess(0x00100000, False, pid)  # SYNCHRONIZE: enough to wait on it
    except (ValueError, IndexError, ImportError, OSError):
        return lambda: True
    return lambda: _winapi.WaitForSingleObject(handle, 0) != 0  # 0 = WAIT_OBJECT_0: the process has ended


def main():
    os.system("")  # turn on ANSI colours in the Windows console
    os.system("title MaritimeSim Telemetry")
    project = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    log_dir = os.path.join(project, "Saved", "Telemetry")
    os.makedirs(log_dir, exist_ok=True)
    log_path = os.path.join(log_dir, "telemetry_%s.log" % datetime.datetime.now().strftime("%Y-%m-%d_%H-%M-%S"))
    log = open(log_path, "w", encoding="utf-8", buffering=1)

    ports, sockets = {}, {}
    for number, name in PORTS.items():
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            # Loopback only: the simulator sends to 127.0.0.1, and listening on every network (0.0.0.0) makes the
            # Windows Firewall ask the player to allow Python on public and private networks.
            s.bind(("127.0.0.1", number))
        except OSError:
            print("Port %d is already in use: another telemetry console is probably open. Closing in 5 s." % number)
            time.sleep(5)
            return 1
        s.setblocking(False)
        sockets[s] = number
        ports[number] = Port(number, name)

    parent_alive = parent_watch()
    start = time.time()
    next_draw = next_parent_check = 0.0
    while True:
        readable, _, _ = select.select(list(sockets), [], [], 0.1)
        now = time.time()
        for s in readable:
            try:
                data, _ = s.recvfrom(4096)
            except OSError:
                continue
            port = ports[sockets[s]]
            for line in data.decode("utf-8", "replace").splitlines():
                line = line.strip()
                if not line:
                    continue
                log.write("%.2f %d %s\n" % (now - start, port.number, line))
                port.times.append(now)
                port.last = now
                if port.number == 10112:
                    port.lines["TSS1"] = (line, decode_tss1(line))
                elif port.number == 10120 and line.startswith("MUX:"):
                    _, channel, payload = line.split(":", 2)
                    ch = int(channel)
                    ok = nmea_checksum_ok(payload)
                    if ok is not None:
                        port.ok += ok
                        port.bad += not ok
                    key = "CH%02d %s" % (ch, payload[:6] if payload.startswith(("$", ":")) else "")
                    port.lines[key] = (payload, decode_mux(ch, payload))
                else:
                    ok = nmea_checksum_ok(line)
                    if ok is not None:
                        port.ok += ok
                        port.bad += not ok
                    port.lines[nmea_fields(line)[0] if line.startswith("$") else line[:6]] = (line, decode_nmea(line))

        if now >= next_draw:
            next_draw = now + 0.5
            draw(ports, now, log_path)

        if now >= next_parent_check:
            next_parent_check = now + 1.0
            if not parent_alive():
                print("\nThe simulator has closed: closing the telemetry console (raw log kept: %s)." % os.path.basename(log_path))
                time.sleep(3)
                return 0


def draw(ports, now, log_path):
    out = ["%sMARITIMESIM - TELEMETRY CONSOLE%s   %s UTC   %s(Ctrl+C to close)%s" % (
        BOLD, RESET, datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%d %H:%M:%S"), GREY, RESET),
        "%sUDP, one port per device (vessel network, IEC 61162-450 style). Raw log: %s%s" % (GREY, os.path.basename(log_path), RESET),
        ""]
    for port in ports.values():
        while port.times and now - port.times[0] > 5.0:
            port.times.popleft()
        rate = len(port.times) / 5.0
        age = now - port.last if port.last else None
        if age is None:
            status = RED + "NO DATA" + RESET
        elif age > STALE_S:
            status = YELLOW + "STALE %.0f s" % age + RESET
        else:
            status = GREEN + "OK" + RESET
        checks = port.ok + port.bad
        checksum = ("checksum %3.0f%% ok" % (100.0 * port.ok / checks)) if checks else ("no checksum (TSS1)" if port.number == 10112 else "")
        out.append("%s[%d]%s %-30s %5.1f lines/s   %-20s %s" % (CYAN, port.number, RESET, port.name, rate, checksum, status))
        for key, (raw, decoded) in sorted(port.lines.items()):
            prefix = ""
            if port.number == 10120:
                ch = int(key[2:4])
                prefix = "%-13s " % MUX_CHANNELS.get(ch, "CH%02d" % ch)
            out.append("    %s%s%-44s%s %s" % (prefix, GREY, raw[:44], RESET, decoded))
        out.append("")
    sys.stdout.write("\x1b[H\x1b[2J" + "\n".join(line[:170] for line in out) + "\n")
    sys.stdout.flush()


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        pass
