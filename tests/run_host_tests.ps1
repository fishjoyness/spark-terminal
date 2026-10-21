$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$outputDirectory = Join-Path $root 'build-host-tests'
New-Item -ItemType Directory -Force -Path $outputDirectory | Out-Null
$binary = Join-Path $outputDirectory 'firmware_logic_tests.exe'
$catalogSource = Join-Path (Split-Path -Parent $root) `
    'spark_backend\docs\study-terminal-activity-catalog.json'
$catalogGenerator = Join-Path $root 'tools\generate_activity_catalog.py'
$catalogOutput = Join-Path $root 'main\data\activity_catalog_generated.inc'

& python $catalogGenerator $catalogSource $catalogOutput
if ($LASTEXITCODE -ne 0) { throw 'Activity catalog generation failed.' }

& g++ -std=c++17 -Wall -Wextra -Werror -DSPARK_BUILD_EPOCH_UTC=0 `
    -I (Join-Path $root 'main') `
    (Join-Path $PSScriptRoot 'firmware_logic_tests.cpp') `
    (Join-Path $root 'main\app\app_state.cpp') `
    (Join-Path $root 'main\app\deep_sleep_model.cpp') `
    (Join-Path $root 'main\app\focus_outbox_model.cpp') `
    (Join-Path $root 'main\power\battery_model.cpp') `
    (Join-Path $root 'main\app\alarm_model.cpp') `
    (Join-Path $root 'main\app\local_clock.cpp') `
    (Join-Path $root 'main\app\terminal_sync_model.cpp') `
    (Join-Path $root 'main\app\timer_model.cpp') `
    (Join-Path $root 'main\app\weekly_stats.cpp') `
    (Join-Path $root 'main\data\activity_catalog.cpp') `
    (Join-Path $root 'main\ui\font.cpp') `
    (Join-Path $root 'main\ui\canvas.cpp') `
    (Join-Path $root 'main\ui\schedule_layout.cpp') `
    (Join-Path $root 'main\ui\text_viewport.cpp') `
    (Join-Path $root 'main\ui\weekly_summary.cpp') `
    (Join-Path $root 'main\ui\screens\common.cpp') `
    (Join-Path $root 'main\ui\screens\splash_screen.cpp') `
    (Join-Path $root 'main\ui\screens\home_screen.cpp') `
    (Join-Path $root 'main\ui\screens\schedule_screen.cpp') `
    (Join-Path $root 'main\ui\screens\achievement_screen.cpp') `
    (Join-Path $root 'main\ui\screens\system_screen.cpp') `
    (Join-Path $root 'main\ui\screens\timer_screen.cpp') `
    (Join-Path $root 'main\ui\screens\alarm_screen.cpp') `
    (Join-Path $root 'main\ui\screens\voice_screen.cpp') `
    (Join-Path $root 'main\ui\assets\ui_font_data.cpp') `
    (Join-Path $root 'main\ui\assets\ui_font_cjk18_data.cpp') `
    (Join-Path $root 'main\ui\assets\spark_logo_data.cpp') `
    -o $binary
if ($LASTEXITCODE -ne 0) { throw 'Host test compilation failed.' }

& $binary
if ($LASTEXITCODE -ne 0) { throw 'Firmware logic tests failed.' }
