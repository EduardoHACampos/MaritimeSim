# MaritimeSim - automatic multiplayer check: starts a host and a client on this PC (editor closed).
# The client takes the second ROV, flies it, switches its lamps on and moves the arm; both log what they see
# (Saved/Logs/NetTest_host.log, NetTest_client.log) and save a picture of that ROV (Saved/NetTest/host.png, client.png).

param([switch]$Arcade,   # -Arcade: the client flies in arcade mode
      [switch]$Roles)    # -Roles: the client sits at the crew stations (arm co-pilot, then LARS operator)
$Extra = "$(if ($Arcade) { '-NetTestArcade' }) $(if ($Roles) { '-NetTestRoles' })"
$Editor = "C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe"
$Project = "C:\Dev\MaritimeSim\MaritimeSim.uproject"
$Logs = "C:\Dev\MaritimeSim\Saved\Logs"
Remove-Item "C:\Dev\MaritimeSim\Saved\NetTest\*.png" -ErrorAction SilentlyContinue

$Common = "-game -windowed -ResX=960 -ResY=540 -NoSound -NoSplash -unattended -log"
$HostProc = Start-Process $Editor -PassThru -ArgumentList "`"$Project`" /Game/Maps/L_Ocean?listen $Common -WinX=0 -WinY=40 -MaritimeNetTest=host $Extra -abslog=`"$Logs\NetTest_host.log`""
Start-Sleep -Seconds 25   # let the host load the map and start listening
$ClientProc = Start-Process $Editor -PassThru -ArgumentList "`"$Project`" 127.0.0.1 $Common -WinX=970 -WinY=40 -MaritimeNetTest=client $Extra -abslog=`"$Logs\NetTest_client.log`""
$ClientProc.WaitForExit(240000) | Out-Null
$HostProc.WaitForExit(120000) | Out-Null
foreach ($p in @($HostProc, $ClientProc)) { if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force } }
Get-ChildItem "C:\Dev\MaritimeSim\Saved\NetTest" -ErrorAction SilentlyContinue | Select-Object -ExpandProperty FullName
