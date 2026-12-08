# MaritimeSim - automatic check of the demo scenarios (editor closed): a scripted pilot plays each one.
# Results in Saved/Logs/ScenarioTest.log (lines with [ScenarioTest]), pictures in Saved/ScenarioTest/.
#   -Only valve   runs a single scenario (launch, deep, valve, current, dp, joint)

param([string]$Only = "")

$Editor = "C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe"
$Project = "C:\Dev\MaritimeSim\MaritimeSim.uproject"
$Log = "C:\Dev\MaritimeSim\Saved\Logs\ScenarioTest.log"
Remove-Item "C:\Dev\MaritimeSim\Saved\ScenarioTest\*.png" -ErrorAction SilentlyContinue
$Arg = if ($Only) { "-MaritimeScenarioTest=$Only" } else { "-MaritimeScenarioTest" }
$Proc = Start-Process $Editor -PassThru -ArgumentList "`"$Project`" -game -windowed -ResX=1280 -ResY=720 -NoSound -NoSplash -unattended -log $Arg -abslog=`"$Log`""
$Proc.WaitForExit(2700000) | Out-Null
if (-not $Proc.HasExited) { Stop-Process -Id $Proc.Id -Force }
Select-String -Path $Log -Pattern "\[ScenarioTest\]|\[Scenario\]" | ForEach-Object { $_.Line.Substring($_.Line.IndexOf('[Scenario')) }
