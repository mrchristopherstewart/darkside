# Build and run the offline redraw profiler (perf_main.c) with Cygwin gcc. No device contact.
#   powershell -NoProfile -File firmware\test\sim\run_perf.ps1 [-Opt Os|O2] [-Reps N] [-Src <firmware dir>] [-Frames <dir>]
# LVGL 8.4 is compiled from firmware\managed_components\lvgl__lvgl with the device's LVGL configuration
# (firmware\build\config\sdkconfig.h), at -Os (the device's CONFIG_COMPILER_OPTIMIZATION_SIZE) or -O2; objects are
# cached per level in test\sim\build\lvgl_<Opt>\. -Src: the UI sources to profile (default: this firmware tree; e.g.
# a `git archive` of an older commit for a before/after comparison). Host times are relative costs only.
# -Trace: LVGL and the UI built with -finstrument-functions; each window prints the functions one refresh entered
# ("fn <address> <calls>"; resolve them with Cygwin nm on build\perf_<Opt>_trace.exe).
param([ValidateSet('Os', 'O2')][string]$Opt = 'Os', [int]$Reps = 400, [string]$Src, [string]$Frames, [switch]$Trace)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$fwWin = (Resolve-Path (Join-Path $here '..\..')).Path
$gcc = 'C:\cygwin64\bin\gcc.exe'
if (-not (Test-Path $gcc)) { Write-Host "run_perf.ps1: $gcc not found"; exit 2 }
if (-not (Test-Path "$fwWin\build\config\sdkconfig.h")) { Write-Host "run_perf.ps1: build the dev firmware first"; exit 2 }
if (-not $Src) { $Src = $fwWin }
$srcWin = (Resolve-Path $Src).Path
$env:PATH = "C:\cygwin64\bin;$env:PATH"
$env:CYGWIN = 'nodosfilewarning'
function Cyg([string]$p) { $p = $p -replace '\\', '/'; return '/cygdrive/' + $p.Substring(0, 1).ToLower() + $p.Substring(2) }
$fw = Cyg $fwWin
$sw = Cyg $srcWin
$tag = if ($Trace) { "${Opt}_trace" } else { $Opt }
$bld = "$fwWin\test\sim\build\lvgl_$tag"
New-Item -ItemType Directory -Force $bld | Out-Null
$inc = @('-I', "$fw/test/sim/stubs", '-I', "$fw/test/sim", '-I', "$fw/build/config", '-I', "$fw/managed_components/lvgl__lvgl", '-I', "$sw/main", '-I', "$sw/main/ui")
$def = @('-DLV_CONF_KCONFIG_EXTERNAL_INCLUDE=<sdkconfig.h>')
$ins = @(); if ($Trace) { $ins = @('-finstrument-functions') }
$stamp = (Get-FileHash "$fwWin\build\config\sdkconfig.h" -Algorithm SHA256).Hash
$stampFile = "$bld\sdkconfig.sha"
if (-not (Test-Path $stampFile) -or (Get-Content $stampFile) -ne $stamp) { Remove-Item "$bld\*.o" -ErrorAction SilentlyContinue; Set-Content -LiteralPath $stampFile -Value $stamp }
$objs = @()
foreach ($f in Get-ChildItem "$fwWin\managed_components\lvgl__lvgl\src" -Recurse -Filter *.c) {
  $rel = $f.FullName.Substring("$fwWin\managed_components\lvgl__lvgl\src\".Length) -replace '[\\/]', '_'
  $o = "$bld\$rel.o"
  if (-not (Test-Path $o)) {
    & $gcc -std=gnu11 "-$Opt" -w @ins @def @inc -c (Cyg $f.FullName) -o (Cyg $o)
    if ($LASTEXITCODE -ne 0) { Write-Host "run_perf.ps1: LVGL compile failed: $($f.FullName)"; exit 3 }
  }
  $objs += (Cyg $o)
}
$ours = @('main/app.c', 'main/game.c', 'main/counter_input.c', 'main/settings.c', 'main/persist.c',
          'main/counter_layout.c', 'main/dial_geom.c', 'main/ui/ui.c', 'main/ui/ui_theme.c', 'main/ui/ui_icons.c',
          'main/ui/ui_dial.c', 'main/ui/ui_counter.c', 'main/ui/ui_screens.c', 'main/ui/ui_bringup.c',
          'main/imgslot.c', 'main/imgupload.c', 'main/images.c', 'main/ui/ui_wifi.c',
          'main/wifi_chan.c', 'main/wifi_step.c', 'main/wifi_hint.c',     # Phase 4.4 (only if -Src has them)
          'main/coin.c', 'main/ui/ui_coin.c',                             # Phase 5 batch 5.1 (likewise)
          'main/alert.c',                                                 # Phase 5 batch 5.2 (likewise)
          'main/batt_ui.c', 'main/ui/ui_lowbatt.c', 'main/ui/ui_poweroff.c', # Phase 5 batches 5.3 and 5.6 (likewise)
          'main/update_gate.c', 'main/ui/ui_update.c',                    # Phase 5 batch 5.5 (likewise)
          'main/ui/ui_splash.c', 'main/ui/ui_splash_img.c') |             # the boot splash (likewise)
        Where-Object { Test-Path "$srcWin\$_" } | ForEach-Object { "$sw/$_" }   # Phase 4 files only if -Src has them
if (Test-Path "$srcWin\main\images.c") { $ours += @("$fw/test/sim/sim_flash.c", "$fw/test/sim/sim_wifi.c"); $tdef0 = @('-DPERF_IMAGES') } else { $tdef0 = @() }
$fonts = Get-ChildItem "$srcWin\main\fonts" -Filter *.c | ForEach-Object { Cyg $_.FullName }
$exe = "$fwWin\test\sim\build\perf_$tag.exe"
$tdef = @() + $tdef0; if ($Trace) { $tdef += @('-DPERF_TRACE') }
& $gcc -std=gnu11 "-$Opt" -w @tdef @def @inc "$fw/test/sim/perf_main.c" @ins @ours @fonts @objs -lm -o (Cyg $exe)
if ($LASTEXITCODE -ne 0) { Write-Host "run_perf.ps1: perf compile failed"; exit 3 }
$a = @("$Reps")
if ($Frames) { New-Item -ItemType Directory -Force $Frames | Out-Null; $a += (Cyg (Resolve-Path $Frames).Path) }
& $exe @a
exit $LASTEXITCODE
