param([string]$Mode = "controls",   # controls | scenarios | soak | mp | cable | monkey | weather | fx
      [string]$Only = "",            # scenarios: a single one (launch, deep, valve, current, dp, joint)
      [int]$Width = 1920, [int]$Height = 1080,
      [int]$Minutes = 60,            # soak / monkey: how long
      [int]$Seed = 1,                # monkey: the random sequence (the same seed plays the same run)
      [switch]$Lag,                  # mp: a bad internet on both copies (100 ms each way, +-30 ms, 5 % lost)
      [string]$Extra = "",           # more command line, e.g. -ExecCmds="scalability 0"
      [string]$Tag = "",             # suffix for the log name (several runs of one mode)
      [switch]$Packaged)             # run the packaged game (C:\Dev\MaritimeSim_Build) instead of the project
# MaritimeSim - playtest robot (editor closed). It presses keys, moves gamepad sticks and the mouse and clicks the
# menu through Slate, the same way real input goes, instead of calling the vehicles' functions like the other tests.
#   -Mode controls    every key of ship, LARS, ROV, arm, mouse, gamepad, menu and crew stations, PASS / FAIL each
#   -Mode scenarios   the six scenarios with the keyboard only; pictures, frame rate, key presses
#   -Mode soak        the six scenarios over and over for -Minutes; memory, objects and frame rate every minute
#   -Mode cable       launch, release, dive, fly and recover while measuring the umbilical (stretch, bounces, whip)
#   -Mode monkey      random keys, sticks, mouse and menu for -Minutes (a new scenario every 2.5 min) with a watchdog:
#                     NaN, through the seabed or a hull, impossible speeds, cable too long, A-frame stroke, hitches
#   -Mode weather     dynamic weather for 8 min: wind, sea and clouds change, the sea never jumps
#   -Mode fx          launch bubbles, silt the thrusters stir up near the bottom, the umbilical's drag, near-surface air
#   -Mode mp          two copies on this PC: "Host a session" in one, type 127.0.0.1 + "Join" in the other, drive,
#                     then the arm co-pilot and LARS operator stations from the menu, then leave (-Lag: bad internet)
# Results: lines with [Playtest] in Saved\Logs\Playtest_<mode><tag>.log; pictures in Saved\Playtest (packaged:
# C:\Dev\MaritimeSim_Build\Windows\MaritimeSim\Saved\Playtest).
# Frames for the README animations: -Extra "-UseFixedTimeStep -PlaytestRecord=launch,recovery" saves a picture every
# frame while the step's name has one of the words ("all" = the whole run; -PlaytestRecordEvery=2 = every other frame)
# into Saved\Playtest\rec, each frame exactly 1/30 s of simulated time.

$Editor = "C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe"
$Project = "C:\Dev\MaritimeSim\MaritimeSim.uproject"
$Logs = "C:\Dev\MaritimeSim\Saved\Logs"
$Shots = if ($Packaged) { "C:\Dev\MaritimeSim_Build\Windows\MaritimeSim\Saved\Playtest" } else { "C:\Dev\MaritimeSim\Saved\Playtest" }
New-Item -ItemType Directory -Force $Shots | Out-Null
New-Item -ItemType Directory -Force $Logs | Out-Null
$Common = "-windowed -NoSound -NoSplash -unattended -log $Extra"
if ($Packaged) {
  $Exe = "C:\Dev\MaritimeSim_Build\Windows\MaritimeSim.exe"
  $Front = ""
} else {
  $Exe = $Editor
  $Front = "`"$Project`" -game"
}

function Show-Results([string]$LogFile) {
  if (Test-Path $LogFile) {
    Select-String -Path $LogFile -Pattern "\[Playtest" | ForEach-Object { $_.Line.Substring($_.Line.IndexOf('[Playtest')) }
  } else { "no log: $LogFile" }
}

if ($Mode -eq "mp") {
  Remove-Item "$Shots\mp_*.png" -ErrorAction SilentlyContinue
  $Net = if ($Lag) { "-PktLag=100 -PktLagVariance=30 -PktLoss=5" } else { "" }
  $HostLog = "$Logs\Playtest_mphost$Tag.log"
  $JoinLog = "$Logs\Playtest_mpjoin$Tag.log"
  $HostProc = Start-Process $Exe -PassThru -ArgumentList "$Front $Common $Net -ResX=960 -ResY=540 -WinX=0 -WinY=40 -MaritimePlaytest=mphost -abslog=`"$HostLog`""
  Start-Sleep -Seconds 45   # the host loads, clicks Host and reloads the map as a listen server
  $JoinProc = Start-Process $Exe -PassThru -ArgumentList "$Front $Common $Net -ResX=960 -ResY=540 -WinX=960 -WinY=40 -MaritimePlaytest=mpjoin -abslog=`"$JoinLog`""
  $JoinProc.WaitForExit(360000) | Out-Null
  $HostProc.WaitForExit(120000) | Out-Null
  foreach ($p in @($HostProc, $JoinProc)) { if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force } }
  "----- host -----"; Show-Results $HostLog
  "----- client -----"; Show-Results $JoinLog
} else {
  $Prefix = if ($Mode -eq "controls") { "c" } elseif ($Mode -eq "cable") { "k" } elseif ($Mode -eq "monkey") { "monkey" } elseif ($Mode -eq "weather") { "w" } elseif ($Mode -eq "fx") { "x" } else { "s" }
  if ($Mode -ne "soak") { Remove-Item "$Shots\$Prefix*.png" -ErrorAction SilentlyContinue }
  $LogFile = "$Logs\Playtest_$Mode$Tag.log"
  $Arg = "-MaritimePlaytest=$Mode -SoakMinutes=$Minutes -MonkeySeed=$Seed"
  if ($Only) { $Arg += " -PlaytestOnly=$Only" }
  $Proc = Start-Process $Exe -PassThru -ArgumentList "$Front $Common -ResX=$Width -ResY=$Height -WinX=0 -WinY=0 $Arg -abslog=`"$LogFile`""
  $Wait = if ($Mode -eq "soak" -or $Mode -eq "monkey") { ($Minutes + 20) * 60000 } else { 4500000 }
  $Proc.WaitForExit($Wait) | Out-Null
  if (-not $Proc.HasExited) { Stop-Process -Id $Proc.Id -Force }
  Show-Results $LogFile
}
