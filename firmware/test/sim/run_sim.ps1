# Build and run the offline UI simulator (sim_main.c) with Cygwin gcc. No device contact.
#   powershell -NoProfile -File firmware\test\sim\run_sim.ps1 [-Out <dir>] [-Blobs <dir>] [-Release] [-Soak <n>] [-Seed <s>]
# -Release (R2): the same sim compiled without CONFIG_LIFEPUCK_DEV_BUILD, from the release build's configuration
# (firmware\build-release\config\sdkconfig.h, so build the release firmware first). Its LVGL objects are cached apart
# (test\sim\build\lvgl-release), the binary is sim-release.exe and the default -Out is test\sim\build\out-release.
# -Soak <n> (R2): the touch fuzz and soak (sim_r2b.inc) runs n random actions instead of its default; -Seed <s> fixes
# its seed (default: the fixed 0x5EED2026; with -Soak and no -Seed, a new one from the clock, printed).
# LVGL 8.4 is compiled from firmware\managed_components\lvgl__lvgl with the DEVICE's LVGL configuration
# (firmware\build\config\sdkconfig.h, so build the dev firmware first); objects are cached in test\sim\build\.
# -Blobs: a folder with settings.bin and game.bin to load at boot (the import image's blobs). -Out: where the frame
# dumps go (default test\sim\build\out, emptied first); each dump is stitched to <name>.png with stitch_screen.py,
# 28-pattern is checked with check_pattern.py, and the 78 test-value frames in <Out>\numbers with check_counter.py
# numbers (A1, against tools\scripts\ux_geometry.json). Exit 0 = every check passed.
param([string]$Out, [string]$Blobs, [switch]$Release, [int]$Soak = 0, [string]$Seed)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$fwWin = (Resolve-Path (Join-Path $here '..\..')).Path
$root = Split-Path -Parent $fwWin
$gcc = 'C:\cygwin64\bin\gcc.exe'
if (-not (Test-Path $gcc)) { Write-Host "run_sim.ps1: $gcc not found"; exit 2 }
$cfg = if ($Release) { 'build-release' } else { 'build' }
if (-not (Test-Path "$fwWin\$cfg\config\sdkconfig.h")) { Write-Host "run_sim.ps1: build the $(if ($Release) { 'release' } else { 'dev' }) firmware first ($cfg\config\sdkconfig.h)"; exit 2 }
$env:PATH = "C:\cygwin64\bin;$env:PATH"
$env:CYGWIN = 'nodosfilewarning'
function Cyg([string]$p) { $p = $p -replace '\\', '/'; return '/cygdrive/' + $p.Substring(0, 1).ToLower() + $p.Substring(2) }
$fw = Cyg $fwWin
$bld = "$fwWin\test\sim\build"
$lvd = if ($Release) { "$bld\lvgl-release" } else { "$bld\lvgl" }
New-Item -ItemType Directory -Force $lvd | Out-Null
$inc = @('-I', "$fw/test/sim/stubs", '-I', "$fw/test/sim", '-I', "$fw/$cfg/config", '-I', "$fw/managed_components/lvgl__lvgl", '-I', "$fw/main", '-I', "$fw/main/ui")
$def = @('-DLV_CONF_KCONFIG_EXTERNAL_INCLUDE=<sdkconfig.h>')
# R4: the version the firmware builds with (ESP-IDF reads PROJECT_VER from version.txt), for System's version line: a
# C string literal in a generated header (sim_fw_version.h, force-included), so no quote crosses the command line
$verLines = @(if (Test-Path "$fwWin\version.txt") { Get-Content "$fwWin\version.txt" | ForEach-Object { $_.Trim() } | Where-Object { $_ } })
if ($verLines.Count -eq 0) { Write-Host "run_sim.ps1: firmware\version.txt is missing or empty"; exit 2 }
if ($verLines.Count -gt 1) { Write-Host "run_sim.ps1: firmware\version.txt has $($verLines.Count) non-empty lines (one version only)"; exit 2 }
$ver = $verLines[0]
if ($ver -notmatch '^[0-9A-Za-z.+_-]{1,31}$') { Write-Host "run_sim.ps1: firmware\version.txt '$ver' is not a plain version"; exit 2 }
$verH = "$bld\sim_fw_version.h"
New-Item -ItemType Directory -Force $bld | Out-Null
Set-Content -LiteralPath $verH -Value "#define SIM_FW_VERSION `"$ver`""
$def += @('-include', (Cyg $verH))

# LVGL: compile what changed (the sdkconfig.h stamp invalidates the cache).
$stamp = (Get-FileHash "$fwWin\$cfg\config\sdkconfig.h" -Algorithm SHA256).Hash
$stampFile = "$lvd\sdkconfig.sha"
if (-not (Test-Path $stampFile) -or (Get-Content $stampFile) -ne $stamp) { Remove-Item "$lvd\*.o" -ErrorAction SilentlyContinue; Set-Content -LiteralPath $stampFile -Value $stamp }
$lv = Get-ChildItem "$fwWin\managed_components\lvgl__lvgl\src" -Recurse -Filter *.c
$objs = @()
foreach ($f in $lv) {
  $rel = $f.FullName.Substring("$fwWin\managed_components\lvgl__lvgl\src\".Length) -replace '[\\/]', '_'
  $o = "$lvd\$rel.o"
  if (-not (Test-Path $o)) {
    & $gcc -std=gnu11 -O1 -w @def @inc -c (Cyg $f.FullName) -o (Cyg $o)
    if ($LASTEXITCODE -ne 0) { Write-Host "run_sim.ps1: LVGL compile failed: $($f.FullName)"; exit 3 }
  }
  $objs += (Cyg $o)
}
$ours = @('test/sim/sim_main.c', 'main/app.c', 'main/game.c', 'main/counter_input.c', 'main/settings.c', 'main/persist.c',
          'main/counter_layout.c', 'main/dial_geom.c', 'main/ui/ui.c', 'main/ui/ui_theme.c', 'main/ui/ui_icons.c',
          'main/ui/ui_dial.c', 'main/ui/ui_counter.c', 'main/ui/ui_screens.c', 'main/ui/ui_bringup.c',
          # Phase 4: the real image-slot code over a RAM images partition, the Wi-Fi screen over a stand-in Wi-Fi mode
          'main/imgslot.c', 'main/imgupload.c', 'main/images.c', 'main/ui/ui_wifi.c', 'test/sim/sim_flash.c',
          'test/sim/sim_wifi.c',
          # Phase 4.1: the draw-buffer swap of Wi-Fi mode (D7.1)
          'main/drawbuf.c',
          # Phase 4.4: the CHANNEL item's vetted list and step flag (images.c refuses writes while a step is pending)
          'main/wifi_chan.c', 'main/wifi_step.c', 'main/wifi_hint.c',
          # Phase 5 batch 5.1: the coin flip
          'main/coin.c', 'main/ui/ui_coin.c',
          # Phase 5 batch 5.2: the timer-end alert's flash phase
          'main/alert.c',
          # Phase 5 batch 5.3: the plate's shown value and the 10 % warning
          'main/batt_ui.c', 'main/ui/ui_lowbatt.c', 'main/ui/ui_poweroff.c',
          # Phase 5 batch 5.5: Update mode's offer and request (the real update_gate.c) and its confirm over System
          'main/update_gate.c', 'main/ui/ui_update.c',
          # The boot splash (DARKSIDE) and its image
          'main/ui/ui_splash.c', 'main/ui/ui_splash_img.c') | ForEach-Object { "$fw/$_" }
# The Phase 3 fonts are compiled once into objects, like LVGL (they change only when tools\make_lp_digits.py runs).
foreach ($f in Get-ChildItem "$fwWin\main\fonts" -Filter *.c) {
  $o = "$lvd\font_$($f.BaseName).o"
  if (-not (Test-Path $o) -or (Get-Item $o).LastWriteTime -lt $f.LastWriteTime) {
    & $gcc -std=gnu11 -O1 -w @def @inc -c (Cyg $f.FullName) -o (Cyg $o)
    if ($LASTEXITCODE -ne 0) { Write-Host "run_sim.ps1: font compile failed: $($f.FullName)"; exit 3 }
  }
  $objs += (Cyg $o)
}
$exe = if ($Release) { "$bld\sim-release.exe" } else { "$bld\sim.exe" }
$relw = @()
if ($Release) { $relw += '-Wno-unused-function' }   # R2: the dev run's helpers that only its checks call
& $gcc -std=gnu11 -O1 -Wall -Wextra -Werror -Wno-unused-parameter @relw @def @inc @ours @objs -lm -o (Cyg $exe)
if ($LASTEXITCODE -ne 0) { Write-Host "run_sim.ps1: sim compile failed"; exit 3 }

# Finding 3 (Dwight's Phase 4 gate): a failed LVGL allocation aborts (LVGL's assert handler is main/lp_lv_assert.h).
# (stderr is not an error here, and Cygwin's stack dump of the abort lands in the build folder)
$eap = $ErrorActionPreference; $ErrorActionPreference = 'Continue'; Push-Location -LiteralPath $bld
$ao = @(& $exe '--assert-test' 2>&1 | ForEach-Object { "$_" }); $ac = $LASTEXITCODE
Pop-Location; $ErrorActionPreference = $eap
$aok = $ac -ne 0 -and -not ($ao -match 'NOT aborted') -and ($ao -match 'assert test: lv_mem_alloc')
Write-Host ("lvgl assert test: exit {0}: {1}" -f $ac, $(if ($aok) { 'PASS (aborted)' } else { 'FAIL: ' + ($ao -join ' / ') }))
if (-not $aok) { exit 1 }
if (-not $Out) { $Out = if ($Release) { "$bld\out-release" } else { "$bld\out" } }
if (Test-Path $Out) { Remove-Item -Recurse -Force $Out }
New-Item -ItemType Directory -Force $Out | Out-Null
$simArgs = @((Cyg (Resolve-Path $Out).Path))
if ($Blobs) { $simArgs += (Cyg (Resolve-Path $Blobs).Path) }
$env:LP_SOAK = if ($Soak -gt 0) { "$Soak" } else { $null }   # R2: read by sim_r2b.inc
$env:LP_SOAK_SEED = if ($Seed) { $Seed } else { $null }
& $exe @simArgs
$code = $LASTEXITCODE
Write-Host "$(Split-Path -Leaf $exe) exit $code"   # gate round 2: the product executable's own exit code, apart from the checkers'
$py = "$root\.venv\Scripts\python.exe"
foreach ($d in Get-ChildItem -LiteralPath $Out -Directory | Where-Object { $_.Name -ne 'numbers' }) {
  $r = & $py -I "$root\tools\scripts\stitch_screen.py" $d.FullName "$($d.FullName).png" 2>&1
  Write-Host ("stitch {0}: {1}" -f $d.Name, (($r | Select-Object -Last 1) -join ''))
}
$r = & $py -I "$root\tools\scripts\check_pattern.py" "$Out\28-pattern" 2>&1
$cp = $LASTEXITCODE
Write-Host ("check_pattern 28-pattern: exit {0}: {1}" -f $cp, (($r | Select-Object -Last 1) -join ''))
if ($code -eq 0 -and $cp -ne 0) { $code = 1 }
# The boot splash: the dumped frame against firmware\assets\splash240.png, pixel by pixel, in RGB565.
$r = & $py -I "$root\tools\scripts\check_splash.py" "$Out\r5-splash" 2>&1
$cs = $LASTEXITCODE
Write-Host ("check_splash r5-splash: exit {0}: {1}" -f $cs, (($r | Select-Object -Last 1) -join ''))
if ($code -eq 0 -and $cs -ne 0) { $code = 1 }
# A1 offline: the 78 Appendix A values against tools\scripts\ux_geometry.json (the spec's final_table.json), +-3 px.
$r = & $py -I "$root\tools\scripts\check_counter.py" numbers "$Out\numbers" 2>&1
$cn = $LASTEXITCODE
$r | Where-Object { $_ -match 'FAIL' } | ForEach-Object { Write-Host "  $_" }
Write-Host ("check_counter numbers: exit {0}: {1}" -f $cn, (($r | Select-Object -Last 1) -join ''))
if ($code -eq 0 -and $cn -ne 0) { $code = 1 }
exit $code
