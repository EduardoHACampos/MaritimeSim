# MaritimeSim - the test battery with the CPU temperature watched (MSI Afterburner's shared memory, read only).
# Every game copy runs at 60 FPS. If the CPU stays at HotC or more for HotSeconds, the running test is closed, the PC
# cools down to CoolC, and the same test runs again lighter (level 1: 40 FPS, 1600x900, 8 logical cores; level 2: 30 FPS,
# 1280x720, 6 logical cores). Between tests it waits for CoolC. Compiling uses 4 cores at low priority.
# Summary: Saved\Logs\battery_cool_summary.txt; temperatures and actions: Saved\Logs\battery_cool_log.txt. Editor closed.
param([string[]]$Steps = @("build", "fx", "cable", "scripted", "keyboard", "weather", "sea", "controls", "mp", "monkey"),
      [int]$HotC = 88, [int]$HotSeconds = 8, [int]$CoolC = 72, [int]$MonkeySeed = 4, [int]$MonkeyMinutes = 15)
# From "powershell -File ... -Steps a,b,c" the list arrives as one string: split it.
$Steps = @($Steps | ForEach-Object { $_ -split "," } | ForEach-Object { $_.Trim() } | Where-Object { $_ })

$Root = "C:\Dev\MaritimeSim"
$Logs = "$Root\Saved\Logs"
$T = "$Root\Tools"
$Editor = "C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe"
$Project = "$Root\MaritimeSim.uproject"
$Out = "$Logs\battery_cool_summary.txt"
$Trace = "$Logs\battery_cool_log.txt"
$Level = 0
"started $(Get-Date)" | Out-File $Out -Encoding utf8
"started $(Get-Date)" | Out-File $Trace -Encoding utf8
Add-Type -AssemblyName System.Core

function Read-Sensor([string]$Name) {
  try {
    $mmf = [System.IO.MemoryMappedFiles.MemoryMappedFile]::OpenExisting("MAHMSharedMemory", [System.IO.MemoryMappedFiles.MemoryMappedFileRights]::Read)
    $v = $mmf.CreateViewAccessor(0, 0, [System.IO.MemoryMappedFiles.MemoryMappedFileAccess]::Read)
    $hs = $v.ReadUInt32(8); $n = $v.ReadUInt32(12); $es = $v.ReadUInt32(16)
    $bytes = New-Object byte[] 260
    for ($i = 0; $i -lt $n; $i++) {
      $b = $hs + $i * $es
      [void]$v.ReadArray($b, $bytes, 0, 260)
      if ([System.Text.Encoding]::ASCII.GetString($bytes).Split([char]0)[0] -eq $Name) {
        $x = $v.ReadSingle($b + 1300); $v.Dispose(); $mmf.Dispose()
        if ($x -gt 1e30) { return $null } else { return [double]$x }
      }
    }
    $v.Dispose(); $mmf.Dispose()
  } catch {}
  return $null
}
function Note([string]$Line) { "$(Get-Date -Format HH:mm:ss)  $Line" | Out-File $Trace -Append -Encoding utf8 }
function Wait-Cool {
  $t0 = Get-Date
  while ($true) {
    $c = Read-Sensor "CPU temperature"
    if ($c -eq $null -or $c -le $CoolC -or ((Get-Date) - $t0).TotalMinutes -gt 10) { Note ("cool enough: CPU {0} C" -f $c); return }
    Start-Sleep -Seconds 5
  }
}
function Stop-Games {
  Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -in @("UnrealEditor", "ShaderCompileWorker", "cl", "link", "UnrealBuildTool", "dotnet") } |
    ForEach-Object { Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue }
}
function Level-Args {
  switch ($Level) {
    0 { @{ W = 1920; H = 1080; Fps = 60; Mask = 0 } }
    1 { @{ W = 1600; H = 900;  Fps = 40; Mask = 0xFF } }
    default { @{ W = 1280; H = 720;  Fps = 30; Mask = 0x3F } }
  }
}
# Runs one command line (a PowerShell script or an exe) and watches it: priority, cores and temperature.
function Run-Watched([string]$Label, [scriptblock]$MakeStart, [int]$TimeoutMin) {
  $hotAtLightest = 0
  while ($true) {
    Wait-Cool
    $L = Level-Args
    Note "$Label at level $Level ($($L.Fps) FPS, $($L.W)x$($L.H))"
    $start = & $MakeStart $L
    $proc = Start-Process -FilePath $start.File -ArgumentList $start.Args -PassThru -NoNewWindow -RedirectStandardOutput $start.OutFile
    $hotSince = $null; $aborted = $false; $t0 = Get-Date; $lastNote = Get-Date; $maxC = 0
    while (-not $proc.HasExited) {
      Start-Sleep -Seconds 2
      foreach ($g in (Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -in @("UnrealEditor", "cl", "ShaderCompileWorker") })) {
        try { if ($g.PriorityClass -ne 'BelowNormal') { $g.PriorityClass = 'BelowNormal' } } catch {}
        if ($L.Mask -ne 0 -and $g.ProcessName -eq "UnrealEditor") { try { if ([int64]$g.ProcessorAffinity -ne $L.Mask) { $g.ProcessorAffinity = [IntPtr]$L.Mask } } catch {} }
      }
      $c = Read-Sensor "CPU temperature"
      if ($c -ne $null) { $maxC = [Math]::Max($maxC, $c) }
      if (((Get-Date) - $lastNote).TotalSeconds -ge 30) {
        $lastNote = Get-Date
        Note ("{0}: CPU {1:N0} C, {2:N0} W, GPU {3:N0} C, {4:N0} FPS" -f $Label, $c, (Read-Sensor "CPU power"), (Read-Sensor "GPU1 temperature"), (Read-Sensor "Framerate"))
      }
      if ($c -ne $null -and $c -ge $HotC) {
        if ($hotSince -eq $null) { $hotSince = Get-Date }
        elseif (((Get-Date) - $hotSince).TotalSeconds -ge $HotSeconds) { $aborted = $true; break }
      } else { $hotSince = $null }
      if (((Get-Date) - $t0).TotalMinutes -gt $TimeoutMin) { Note "$Label timed out"; break }
    }
    if ($aborted) {
      Note ("{0}: TOO HOT ({1:N0} C for {2} s) - closing it, cooling down, running it again lighter" -f $Label, $c, $HotSeconds)
      Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
      Stop-Games
      "  ($Label stopped at level ${Level}: CPU over $HotC C; again lighter)" | Out-File $Out -Append -Encoding utf8
      if ($Level -eq 2) {
        $hotAtLightest++
        if ($hotAtLightest -ge 2) { Note "$Label too hot even at the lightest level, twice: skipped"; "  ($Label SKIPPED: too hot even at the lightest level)" | Out-File $Out -Append -Encoding utf8; return }
      }
      $script:Level = [Math]::Min($Level + 1, 2)
      continue
    }
    if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue; Stop-Games }
    Note ("{0} done, hottest CPU {1:N0} C" -f $Label, $maxC)
    return
  }
}
function Playtest([string]$Mode, [string]$Pattern, [string]$More = "") {
  $file = "$Logs\cool_$Mode.txt"
  Run-Watched $Mode {
    param($L)
    @{ File = "powershell.exe"; OutFile = $file; Args = "-ExecutionPolicy Bypass -File `"$T\run_playtest.ps1`" -Mode $Mode -Tag _cool -Width $($L.W) -Height $($L.H) $More -Extra `"-ExecCmds=\`"t.MaxFPS $($L.Fps)\`"`"" }
  } 120
  "===== $Mode $(Get-Date -Format HH:mm) (level $Level) =====" | Out-File $Out -Append -Encoding utf8
  Select-String -Path $file -Pattern $Pattern | ForEach-Object { $_.Line } | Out-File $Out -Append -Encoding utf8 -Width 400
}
function Direct([string]$Label, [string]$Switch, [string]$LogName, [string]$Pattern) {
  $log = "$Logs\$LogName"
  Run-Watched $Label {
    param($L)
    @{ File = $Editor; OutFile = "$Logs\cool_$Label.out.txt"; Args = "`"$Project`" -game -windowed -ResX=$($L.W) -ResY=$($L.H) -NoSound -NoSplash -unattended -log $Switch -ExecCmds=`"t.MaxFPS $($L.Fps)`" -abslog=`"$log`"" }
  } 60
  "===== $Label $(Get-Date -Format HH:mm) (level $Level) =====" | Out-File $Out -Append -Encoding utf8
  if (Test-Path $log) { Select-String -Path $log -Pattern $Pattern | ForEach-Object { $_.Line.Substring([Math]::Max(0, $_.Line.IndexOf('['))) } | Out-File $Out -Append -Encoding utf8 -Width 400 }
}

foreach ($s in $Steps) {
  switch ($s) {
    "import" {
      # Imports what Tools/split_rov_camera.py (etc.) wrote: Scripts/Editor/import_models.py, headless (the editor must be closed).
      Run-Watched "import" { param($L) @{ File = "C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe"; OutFile = "$Logs\import_models_cool.txt";
        Args = "`"$Project`" -run=pythonscript -script=`"$Root\Scripts\Editor\import_models.py`" -unattended -nop4 -nosplash" } } 40
      "===== import $(Get-Date -Format HH:mm) =====" | Out-File $Out -Append -Encoding utf8
      Select-String -Path "$Logs\import_models_cool.txt" -Pattern "import_models\]|Error:" | Select-Object -First 30 | ForEach-Object { $_.Line } | Out-File $Out -Append -Encoding utf8 -Width 300
    }
    "build" {
      Run-Watched "build" { param($L) @{ File = "C:\Program Files\Epic Games\UE_5.8\Engine\Build\BatchFiles\Build.bat"; OutFile = "$Logs\build12.log";
        Args = "MaritimeSimEditor Win64 Development `"-Project=$Project`" -WaitMutex -MaxParallelActions=$(if ($Level -ge 1) { 2 } else { 4 })" } } 30
      $ok = (Get-Content "$Logs\build12.log" -Raw) -match "Result: Succeeded"
      "build: $(if ($ok) { 'Succeeded' } else { 'FAILED' })" | Out-File $Out -Append -Encoding utf8
      Select-String -Path "$Logs\build12.log" -Pattern "error|warning C" | Select-Object -First 20 | ForEach-Object { $_.Line } | Out-File $Out -Append -Encoding utf8
      if (-not $ok) { "stopping: the build failed" | Out-File $Out -Append -Encoding utf8; exit 1 }
    }
    "fx"       { Playtest "fx" "PASS|FAIL|RESULT" }
    "cable"    { Playtest "cable" "PASS|FAIL|RESULT|recovery started|took the weight" }
    "scripted" { Direct "scripted" "-MaritimeScenarioTest" "ScenarioTest.log" "\[ScenarioTest\].*(PASS|FAIL|RESULT|passed|failed)" }
    "keyboard" { Playtest "scenarios" "PASS|FAIL|RESULT" }
    "weather"  { Playtest "weather" "PASS|FAIL|RESULT|\[weather\]" }
    "sea"      { Direct "sea" "-MaritimeSeaTest" "SeaTest.log" "\[SeaTest\]" }
    "controls" { Playtest "controls" "FAIL|RESULT" }
    "mp"       { Playtest "mp" "FAIL|RESULT" }
    "monkey"   { Playtest "monkey" "watchdog|monkey RESULT" "-Minutes $MonkeyMinutes -Seed $MonkeySeed" }
  }
}
"finished $(Get-Date)" | Out-File $Out -Append -Encoding utf8
Note "finished"
