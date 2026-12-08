# MaritimeSim - packages the game (RunUAT BuildCookRun, Development, cook included) with the CPU temperature watched
# (MSI Afterburner's shared memory, read only). The cook, the shader compilers and the C++ compiler run at low priority on
# 12 logical cores; if the CPU stays at HotC or more for HotSeconds they are squeezed onto 8, then 6 cores (nothing is
# killed or restarted). Output: C:\Dev\MaritimeSim_Build\Windows\MaritimeSim.exe. Log: Saved\Logs\package_cool_log.txt
# (temperatures) and Saved\Logs\package_cool.txt (RunUAT). Editor closed.
param([int]$HotC = 88, [int]$HotSeconds = 8, [switch]$SkipCook)

$Root = "C:\Dev\MaritimeSim"
$Logs = "$Root\Saved\Logs"
$Trace = "$Logs\package_cool_log.txt"
$RunUat = "C:\Program Files\Epic Games\UE_5.8\Engine\Build\BatchFiles\RunUAT.bat"
$Masks = @(0xFFF, 0xFF, 0x3F)	# 12, 8, 6 logical cores
$Level = 0
Add-Type -AssemblyName System.Core
"started $(Get-Date)" | Out-File $Trace -Encoding utf8
function Note([string]$Line) { "$(Get-Date -Format HH:mm:ss)  $Line" | Out-File $Trace -Append -Encoding utf8 }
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

$cook = if ($SkipCook) { "-skipcook" } else { "-cook" }
$UatArgs = "BuildCookRun -project=$Root\MaritimeSim.uproject -noP4 -platform=Win64 -clientconfig=Development -build $cook -stage -pak -archive -archivedirectory=C:\Dev\MaritimeSim_Build -utf8output -unattended"
Note "RunUAT $UatArgs"
$proc = Start-Process -FilePath $RunUat -ArgumentList $UatArgs -PassThru -NoNewWindow -RedirectStandardOutput "$Logs\package_cool.txt"
$null = $proc.Handle	# so that ExitCode is kept (a Start-Process quirk)
$hotSince = $null; $lastNote = Get-Date; $maxC = 0
$names = @("UnrealEditor-Cmd", "UnrealEditor", "ShaderCompileWorker", "cl", "link")	# not dotnet: other programs use it too
while (-not $proc.HasExited) {
  Start-Sleep -Seconds 3
  foreach ($g in (Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -in $names })) {
    try { if ($g.PriorityClass -ne 'BelowNormal') { $g.PriorityClass = 'BelowNormal' } } catch {}
    try { if ([int64]$g.ProcessorAffinity -ne $Masks[$Level]) { $g.ProcessorAffinity = [IntPtr]$Masks[$Level] } } catch {}
  }
  $c = Read-Sensor "CPU temperature"
  if ($c -ne $null) {
    if ($c -gt $maxC) { $maxC = $c }
    if ($c -ge $HotC) {
      if ($hotSince -eq $null) { $hotSince = Get-Date }
      elseif (((Get-Date) - $hotSince).TotalSeconds -ge $HotSeconds -and $Level -lt 2) {
        $Level++; $hotSince = $null
        Note ("TOO HOT ({0:N0} C): squeezing onto {1} logical cores" -f $c, @(12, 8, 6)[$Level])
      }
    } else { $hotSince = $null }
  }
  if (((Get-Date) - $lastNote).TotalSeconds -ge 30) {
    $lastNote = Get-Date
    Note ("package: CPU {0:N0} C, level {1}" -f $c, $Level)
  }
}
$proc.WaitForExit()
Note ("package finished, exit code {0}, hottest CPU {1:N0} C" -f $proc.ExitCode, $maxC)
exit $proc.ExitCode
