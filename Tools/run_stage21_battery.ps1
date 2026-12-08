# Stage 21, round 4: bubbles, silt and silt-out, seabed rocks, umbilical drag from the simulated cable, recovery that takes
# the weight only in the ring, GO/NO-GO with hysteresis. Build, then fx, cable, scripted scenarios, keyboard scenarios,
# weather, sea, controls, multiplayer, 15 min monkey (seed 4). Summary in Saved\Logs\battery21d_summary.txt. Editor closed.
$S = "C:\Dev\MaritimeSim\Saved\Logs"
$T = "C:\Dev\MaritimeSim\Tools"
$Out = "$S\battery21d_summary.txt"
"started $(Get-Date)" | Out-File $Out -Encoding utf8
& "C:\Program Files\Epic Games\UE_5.8\Engine\Build\BatchFiles\Build.bat" MaritimeSimEditor Win64 Development "-Project=C:\Dev\MaritimeSim\MaritimeSim.uproject" -WaitMutex *> "$S\build11.log"
"build: " + ((Select-String -Path "$S\build11.log" -Pattern "Result:" | Select-Object -Last 1).Line) | Out-File $Out -Append -Encoding utf8
Select-String -Path "$S\build11.log" -Pattern "error|warning C" | Select-Object -First 15 | ForEach-Object { $_.Line } | Out-File $Out -Append -Encoding utf8
if (-not ((Get-Content "$S\build11.log" -Raw) -match "Result: Succeeded")) { "build failed, stopping" | Out-File $Out -Append -Encoding utf8; exit 1 }

"===== fx $(Get-Date -Format HH:mm) =====" | Out-File $Out -Append -Encoding utf8
powershell -ExecutionPolicy Bypass -File "$T\run_playtest.ps1" -Mode fx -Tag _r4 | Select-String -Pattern "PASS|FAIL|RESULT" | Out-String -Width 400 | Out-File $Out -Append -Encoding utf8

"===== cable $(Get-Date -Format HH:mm) =====" | Out-File $Out -Append -Encoding utf8
powershell -ExecutionPolicy Bypass -File "$T\run_playtest.ps1" -Mode cable -Tag _r4 | Select-String -Pattern "PASS|FAIL|RESULT|recovery started|took the weight" | Out-String -Width 400 | Out-File $Out -Append -Encoding utf8

"===== scripted scenarios $(Get-Date -Format HH:mm) =====" | Out-File $Out -Append -Encoding utf8
powershell -ExecutionPolicy Bypass -File "$T\run_scenario_test.ps1" | Select-String -Pattern "PASS|FAIL|RESULT|passed|failed" | Out-String -Width 400 | Out-File $Out -Append -Encoding utf8

"===== keyboard scenarios $(Get-Date -Format HH:mm) =====" | Out-File $Out -Append -Encoding utf8
powershell -ExecutionPolicy Bypass -File "$T\run_playtest.ps1" -Mode scenarios -Tag _r4 | Select-String -Pattern "PASS|FAIL|RESULT" | Out-String -Width 400 | Out-File $Out -Append -Encoding utf8

"===== weather $(Get-Date -Format HH:mm) =====" | Out-File $Out -Append -Encoding utf8
powershell -ExecutionPolicy Bypass -File "$T\run_playtest.ps1" -Mode weather -Tag _r4 | Select-String -Pattern "PASS|FAIL|RESULT|\[weather\]" | Out-String -Width 400 | Out-File $Out -Append -Encoding utf8

"===== sea $(Get-Date -Format HH:mm) =====" | Out-File $Out -Append -Encoding utf8
powershell -ExecutionPolicy Bypass -File "$T\run_sea_test.ps1" | Select-String -Pattern "SeaTest" | Out-String -Width 400 | Out-File $Out -Append -Encoding utf8

"===== controls $(Get-Date -Format HH:mm) =====" | Out-File $Out -Append -Encoding utf8
powershell -ExecutionPolicy Bypass -File "$T\run_playtest.ps1" -Mode controls -Tag _r4 | Select-String -Pattern "FAIL|RESULT" | Out-String -Width 300 | Out-File $Out -Append -Encoding utf8

"===== multiplayer $(Get-Date -Format HH:mm) =====" | Out-File $Out -Append -Encoding utf8
powershell -ExecutionPolicy Bypass -File "$T\run_playtest.ps1" -Mode mp -Tag _r4 | Select-String -Pattern "FAIL|RESULT" | Out-String -Width 300 | Out-File $Out -Append -Encoding utf8

"===== monkey 15 min seed 4 $(Get-Date -Format HH:mm) =====" | Out-File $Out -Append -Encoding utf8
powershell -ExecutionPolicy Bypass -File "$T\run_playtest.ps1" -Mode monkey -Minutes 15 -Seed 4 -Tag _r4 | Select-String -Pattern "watchdog|monkey RESULT" | Out-String -Width 500 | Out-File $Out -Append -Encoding utf8
"finished $(Get-Date)" | Out-File $Out -Append -Encoding utf8
