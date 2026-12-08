# MaritimeSim - ship motions against R/V Gunnerus' measured data (editor closed): the trial day's sea, the ship on DP
# at three of the trial's headings, roll / pitch / heave RMS and period next to the measured values (~10 min).
# Results in Saved/Logs/MotionTest.log (lines with [MotionTest]).

param([switch]$DecayOnly)   # -DecayOnly: only the still-water roll and pitch decay tests (~1.5 min)

$Editor = "C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe"
$Project = "C:\Dev\MaritimeSim\MaritimeSim.uproject"
$Log = "C:\Dev\MaritimeSim\Saved\Logs\MotionTest.log"
$Proc = Start-Process $Editor -PassThru -ArgumentList "`"$Project`" -game -windowed -ResX=960 -ResY=540 -NoSound -NoSplash -unattended -log $(if ($DecayOnly) { '-MaritimeMotionTest=decay' } else { '-MaritimeMotionTest' }) -abslog=`"$Log`""
$Proc.WaitForExit(900000) | Out-Null
if (-not $Proc.HasExited) { Stop-Process -Id $Proc.Id -Force }
Select-String -Path $Log -Pattern "\[MotionTest\]" | ForEach-Object { $_.Line.Substring($_.Line.IndexOf('[MotionTest]')) }
