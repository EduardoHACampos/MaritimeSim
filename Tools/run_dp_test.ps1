# MaritimeSim - automatic DP check (editor closed): strong current, 30 s of free drift, then DP for two minutes.
# Results in Saved/Logs/DPTest.log (lines with [DPTest]).

$Editor = "C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe"
$Project = "C:\Dev\MaritimeSim\MaritimeSim.uproject"
$Log = "C:\Dev\MaritimeSim\Saved\Logs\DPTest.log"
$Proc = Start-Process $Editor -PassThru -ArgumentList "`"$Project`" -game -windowed -ResX=960 -ResY=540 -NoSound -NoSplash -unattended -log -MaritimeDPTest -abslog=`"$Log`""
$Proc.WaitForExit(560000) | Out-Null
if (-not $Proc.HasExited) { Stop-Process -Id $Proc.Id -Force }
Select-String -Path $Log -Pattern "\[DPTest\]" | ForEach-Object { $_.Line.Substring($_.Line.IndexOf('[DPTest]')) }
