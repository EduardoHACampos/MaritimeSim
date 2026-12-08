# MaritimeSim - runs the automatic underwater lighting test (AUnderwaterTestRig) and lists the pictures.
# The editor must be closed. Pictures go to Saved\UnderwaterTest\ (13 PNGs), GPU timings to the log.
#   powershell -ExecutionPolicy Bypass -File Tools\run_underwater_test.ps1
param([int]$Width = 1280, [int]$Height = 720)

$Project = Split-Path -Parent $PSScriptRoot
$Editor = "C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe"
$Out = Join-Path $Project "Saved\UnderwaterTest"
if (Test-Path $Out) { Get-ChildItem $Out -Filter *.png | Remove-Item }

$args = @("`"$Project\MaritimeSim.uproject`"", "-game", "-windowed", "-ResX=$Width", "-ResY=$Height", "-UnderwaterTest", "-NoSound", "-NoSplash")
$p = Start-Process -FilePath $Editor -ArgumentList $args -PassThru
if (-not $p.WaitForExit(600000)) { Stop-Process -Id $p.Id; Write-Host "timed out" }
Get-ChildItem $Out -Filter *.png | Sort-Object Name | ForEach-Object { $_.FullName }
