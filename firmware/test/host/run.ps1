# Build and run the host unit tests with Cygwin gcc. Exit code 0 = all passed.
#   powershell -NoProfile -File firmware\test\host\run.ps1 [-Release]
# -Release (R2): the same tests compiled without CONFIG_LIFEPUCK_DEV_BUILD (-DLP_HOST_RELEASE, stubs\sdkconfig.h) into
# host_tests_release.exe; the dev-only tests are left out and the release-only ones run instead.
param([switch]$Release)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$main = Join-Path $here '..\..\main'
$gcc = 'C:\cygwin64\bin\gcc.exe'
if (-not (Test-Path $gcc)) { Write-Host "run.ps1: $gcc not found"; exit 2 }
$env:PATH = "C:\cygwin64\bin;$env:PATH"   # cygwin1.dll for gcc and the test binary
$exe = Join-Path $here 'host_tests.exe'
$srcs = @((Join-Path $here 'test_main.c'), (Join-Path $main 'bl_gamma.c'), (Join-Path $main 'battery_math.c'),
          (Join-Path $main 'screendump_fmt.c'), (Join-Path $here 'test_phase2b.c'), (Join-Path $here 'import_stock.c'),
          (Join-Path $main 'game.c'), (Join-Path $main 'counter_input.c'), (Join-Path $main 'settings.c'),
          (Join-Path $main 'persist.c'), (Join-Path $main 'savepol.c'), (Join-Path $main 'autooff.c'),
          (Join-Path $here 'test_store.c'), (Join-Path $main 'store.c'), (Join-Path $here 'test_power.c'),
          (Join-Path $here 'test_phase3.c'), (Join-Path $main 'counter_layout.c'), (Join-Path $main 'dial_geom.c'),
          (Join-Path $here 'test_phase4.c'), (Join-Path $main 'imgslot.c'), (Join-Path $main 'imgupload.c'),
          # Phase 4.1: the captive DNS answer, the AP's channel, web.c over a stub esp_http_server (stubs/esp_http_server.h)
          (Join-Path $here 'test_phase4_1.c'), (Join-Path $main 'dns_reply.c'), (Join-Path $main 'wifi_chan.c'),
          (Join-Path $main 'web.c'),
          # Phase 4.3: the portal's hosts, paths and answers, the DNS policy, web.c's validation and sessions
          (Join-Path $here 'test_phase4_3.c'), (Join-Path $main 'portal.c'),
          # Phase 4.4: the open portal, the gz page, the heap guard, the hint line, the CHANNEL step
          (Join-Path $here 'test_phase4_4.c'), (Join-Path $main 'wifi_hint.c'), (Join-Path $main 'wifi_step.c'),
          # Phase 5 batch 5.1: bursts, undo, the History rows, the coin
          (Join-Path $here 'test_phase5_1.c'), (Join-Path $main 'coin.c'),
          # Phase 5 batch 5.0: the heap guard's boundary, the probe counters, the Set Life burst case (5.1 G3)
          (Join-Path $here 'test_phase5_0.c'), (Join-Path $main 'wifi_probe.c'),
          # Phase 5 batch 5.2: the timer-end alert's flash phase, the one-shot end flag, the boot fixup
          (Join-Path $here 'test_phase5_2.c'), (Join-Path $main 'alert.c'),
          # Phase 5 batch 5.3: the qol blob, the derived mode, batt_ui, and the fakes through the real battery.c
          (Join-Path $here 'test_phase5_3.c'), (Join-Path $main 'batt_ui.c'),
          # Phase 5 batch 5.4: the percent fix, bl_ctl, autodim (test_power.c runs the dim's poll in the real power.c,
          # test_phase5_4.c the swallow in the real touch.c)
          (Join-Path $here 'test_phase5_4.c'), (Join-Path $main 'autodim.c'), (Join-Path $main 'bl_ctl.c'),
          # Phase 5 batch 5.5: Update mode's offer and request (test_power.c runs power_enter_download in the real power.c)
          (Join-Path $main 'update_gate.c'),
          # R2 test hardening: the persistence layouts, battery maths over the full range, the upload paths
          (Join-Path $here 'test_r2.c'))
$rel = @()
if ($Release) { $exe = Join-Path $here 'host_tests_release.exe'; $rel = @('-DLP_HOST_RELEASE') }
& $gcc -std=c11 -Wall -Wextra -Werror -O2 "-Dasm=__asm__" @rel -I $main -I $here -I (Join-Path $here 'stubs') -o $exe @srcs -lm
if ($LASTEXITCODE -ne 0) { Write-Host "run.ps1: compile failed"; exit 3 }
& $exe
$hc = $LASTEXITCODE
Write-Host "$(Split-Path -Leaf $exe) exit $hc"   # gate round 2: the product executable's own exit code
exit $hc
