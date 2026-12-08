# MaritimeSim - automatic sea state + wind check (editor closed): five sea states with the ship drifting freely,
# then DP in a rough sea with wind and current. Results in Saved/Logs/SeaTest.log (lines with [SeaTest]),
# pictures in Saved/SeaTest/.

param([switch]$DPOnly)   # -DPOnly: only the DP part, from rest (5 min)

$Editor = "C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe"
$Project = "C:\Dev\MaritimeSim\MaritimeSim.uproject"
$Log = "C:\Dev\MaritimeSim\Saved\Logs\SeaTest.log"
Remove-Item "C:\Dev\MaritimeSim\Saved\SeaTest\*.png" -ErrorAction SilentlyContinue
$Arg = if ($DPOnly) { "-MaritimeSeaTest=dp" } else { "-MaritimeSeaTest" }
$Proc = Start-Process $Editor -PassThru -ArgumentList "`"$Project`" -game -windowed -ResX=1280 -ResY=720 -NoSound -NoSplash -unattended -log $Arg -abslog=`"$Log`""
$Proc.WaitForExit(960000) | Out-Null
if (-not $Proc.HasExited) { Stop-Process -Id $Proc.Id -Force }
Select-String -Path $Log -Pattern "\[SeaTest\]" | ForEach-Object { $_.Line.Substring($_.Line.IndexOf('[SeaTest]')) }
Get-ChildItem "C:\Dev\MaritimeSim\Saved\SeaTest" -ErrorAction SilentlyContinue | Select-Object -ExpandProperty FullName
