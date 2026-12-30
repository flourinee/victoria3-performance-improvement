param([switch]$TaskTiming, [switch]$ValueStudy, [string]$Toolchain = $env:V3_TOOLCHAIN,
      [switch]$QueueRuns, [switch]$QueueRanges, [switch]$LiveMarket,
      [switch]$PostStudy, [switch]$ProducerWindow, [switch]$ScopeStudy, [switch]$OrderedBatch, [switch]$AiSchedule)
$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot
if (-not $Toolchain -and (Test-Path -LiteralPath '.local\toolchain.txt')) {
    $Toolchain = (Get-Content -LiteralPath '.local\toolchain.txt' | Where-Object { $_.Trim() } | Select-Object -First 1)
    if ($Toolchain) { $Toolchain = $Toolchain.Trim() }
}
if (-not $Toolchain) {
    $gxx = Get-Command g++.exe -ErrorAction SilentlyContinue
    if ($gxx) { $Toolchain = Split-Path -Parent $gxx.Source }
}
if (-not $Toolchain) { $Toolchain = 'C:\msys64\ucrt64\bin' }
if (-not (Test-Path -LiteralPath (Join-Path $Toolchain 'g++.exe'))) {
    throw "MSYS2 UCRT64 g++.exe not found in '$Toolchain'. Pass -Toolchain, set V3_TOOLCHAIN, or write the path to .local/toolchain.txt."
}
$out = 'dist\V3Performance'
New-Item -ItemType Directory -Force -Path $out, '.local' | Out-Null
$env:Path = "$toolchain;$env:Path"
$env:TMP = $env:TEMP = (Resolve-Path .local).Path
function Build-Target {
    & "$toolchain\g++.exe" -std=c++20 -O3 -Wall -Wextra -static -s '-Wl,--no-insert-timestamp' @args
    if ($LASTEXITCODE -ne 0) { throw "Compile failed: $args" }
}
Build-Target -shared native/scheduling/worker.cpp '-Wl,--out-implib,.local/scheduler.a' -o "$out\V3Scheduler.dll"
Build-Target -shared native/memory/options.cpp native/memory/task_objects.cpp '-Wl,--out-implib,.local/memory.a' -o "$out\V3Memory.dll"
$mh = 'third_party\minhook'
foreach ($source in 'buffer', 'hook', 'trampoline', 'hde\hde64') {
    $obj = Split-Path $source -Leaf
    & "$toolchain\gcc.exe" -O2 -I "$mh\include" -c "$mh\src\$source.c" -o ".local\$obj.o"
    if ($LASTEXITCODE -ne 0) { throw "MinHook compilation failed: $source" }
}
$traceFlags = @()
Build-Target native/scheduling/dual_test.cpp -o .local/dual_test.exe
Build-Target native/scheduling/incremental_test.cpp -o .local/incremental_test.exe
& .local\incremental_test.exe
if ($LASTEXITCODE) { throw 'Incremental scheduling checks failed' }
Build-Target native/scheduling/census_test.cpp -o .local/census_test.exe
& .local\census_test.exe
if ($LASTEXITCODE) { throw 'Population census checks failed' }
& .local\dual_test.exe
if ($LASTEXITCODE) { throw 'Dual chain CPU checks failed' }
$traceSource = @()
$postFlags = @()
if ($ScopeStudy) {
    if ($TaskTiming -or $QueueRuns -or $QueueRanges -or $LiveMarket -or $PostStudy -or $ProducerWindow) {
        throw 'Build ScopeStudy separately'
    }
    $postFlags = @('-DV3_SCOPE_STUDY','native/diag/scope_study.cpp')
    Build-Target native/diag/scope_study_test.cpp -o .local/scope_study_test.exe
    & .local\scope_study_test.exe
    if ($LASTEXITCODE) { throw 'Scope study checks failed' }
}
if ($ProducerWindow) {
    if ($TaskTiming -or $QueueRuns -or $QueueRanges -or $LiveMarket -or $PostStudy) {
        throw 'Build ProducerWindow separately'
    }
    $postFlags = @('-DV3_PRODUCER_WINDOW','native/cuda/producer_window.cpp')
    Build-Target native/cuda/producer_window_test.cpp -o .local/producer_window_test.exe
    & .local\producer_window_test.exe
    if ($LASTEXITCODE) { throw 'Producer window tests failed' }
}
if ($PostStudy) {
    if ($TaskTiming -or $QueueRuns -or $QueueRanges -or $LiveMarket) { throw 'Build PostStudy separately' }
    $postFlags = @('-DV3_POST_STUDY','native/ai/post_study.cpp')
    Build-Target native/ai/post_study_test.cpp -o .local/post_study_test.exe
    & .local\post_study_test.exe
    if ($LASTEXITCODE) { throw 'Post-study gate failed' }
}
$liveFlags = @()
if ($ValueStudy) {
    if (!$TaskTiming -or !$env:CUDA_PATH -or $QueueRuns -or $QueueRanges -or $LiveMarket -or
        $PostStudy -or $ProducerWindow -or $ScopeStudy -or $OrderedBatch -or $AiSchedule) {
        throw 'Build ValueStudy only with TaskTiming and the CUDA toolkit'
    }
    & .\scripts\build_market_ptx.cmd values
    if ($LASTEXITCODE) { throw 'Value study PTX build failed' }
    $ptx = Get-Content .local/live_basis.ptx -Raw
    if ($ptx -notmatch '\.entry producer_eval\(' -or $ptx -notmatch '\.entry value_patch\(' -or $ptx -notmatch '\.entry value_query\(' -or
        $ptx.Contains(')v3ptx"')) { throw 'Invalid value study PTX' }
    ('static constexpr char market_ptx[]=R"v3ptx('+$ptx+')v3ptx";') |
        Set-Content .local/live_ptx.inc -Encoding ascii
    Build-Target native/cuda/value_bank_test.cpp -o .local/value_bank_test.exe
    & .local/value_bank_test.exe
    if ($LASTEXITCODE) { throw 'Shared value bank test failed' }
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" native/cuda/value_service_test.cpp -o .local/value_service_test.exe
    Build-Target native/cuda/producer_columns_test.cpp -o .local/producer_columns_test.exe
    & .local/producer_columns_test.exe
    if ($LASTEXITCODE) { throw 'Producer columns tests failed' }
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -DV3_DRIVER_TEST native/cuda/producer_columns_test.cpp -o .local/producer_gpu_test.exe
    $liveFlags = @('-DV3_VALUE_STUDY','-I.local','-isystem',"$env:CUDA_PATH/include",'native/profiling/value_study.cpp')
}
if ($AiSchedule) {
    if ($TaskTiming -or $QueueRanges -or $QueueRuns -or $LiveMarket -or $PostStudy -or $ScopeStudy -or $ProducerWindow) {
        throw 'AiSchedule can only be combined with OrderedBatch'
    }
    Build-Target native/ai/action_batch_test.cpp -o .local/action_batch_test.exe
    & .local\action_batch_test.exe
    if ($LASTEXITCODE) { throw 'AI schedule checks failed' }
    $postFlags = @('-DV3_ACTION_BATCH','native/ai/action_runtime.cpp')
}
Build-Target native/cuda/ordered_test.cpp -o .local/ordered_test.exe
& .local\ordered_test.exe
if ($LASTEXITCODE) { throw 'Ordered projection checks failed' }
if ($OrderedBatch) {
    if ($TaskTiming -or $QueueRanges -or $QueueRuns -or $LiveMarket -or $PostStudy -or $ScopeStudy -or $ProducerWindow) {
        throw 'Build OrderedBatch separately'
    }
    if (-not $env:CUDA_PATH) { throw 'OrderedBatch requires CUDA Toolkit and MSVC' }
    & .\scripts\build_market_ptx.cmd ordered
    if ($LASTEXITCODE) { throw 'Ordered PTX build failed' }
    $ptx = Get-Content .local/live_basis.ptx -Raw
    if ($ptx -notmatch '\.entry score_orders\(' -or $ptx -notmatch '\.entry dual_columns\(' -or
        $ptx -notmatch '\.entry census_columns\(' -or $ptx -notmatch '\.entry census_sparse\(' -or
        $ptx -notmatch '\.entry census_resident\(' -or
        $ptx -notmatch '\.entry state_needs\(' -or
        $ptx -notmatch '\.entry persistent_needs\(' -or $ptx -notmatch '\.entry phase_service\(' -or
        $ptx -notmatch '\.entry resident_patch\(' -or $ptx -notmatch '\.entry resident_main\(' -or
        $ptx -notmatch '\.entry resident_score\(' -or $ptx.Contains(')v3ptx"')) { throw 'Unexpected PTX' }
    ('static constexpr char market_ptx[]=R"v3ptx('+$ptx+')v3ptx";') |
        Set-Content .local/live_ptx.inc -Encoding ascii
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -I "$mh\include" -c native/cuda/ordered_runtime.cpp -o .local/ordered_runtime.o
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -DV3_DRIVER_TEST native/cuda/ordered_test.cpp -o .local/ordered_driver_test.exe
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -I "$mh\include" native/cuda/ordered_cache_test.cpp .local/buffer.o .local/hook.o .local/trampoline.o .local/hde64.o -o .local/ordered_cache_test.exe
    & .local\ordered_cache_test.exe
    if ($LASTEXITCODE) { throw 'Ordered cache checks failed' }
    Build-Target native/cuda/upstream_test.cpp -o .local/upstream_test.exe
    Build-Target native/cuda/hot_batch_test.cpp -o .local/hot_batch_test.exe
    & .local\hot_batch_test.exe
    if ($LASTEXITCODE) { throw 'Hotspot arithmetic checks failed' }
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -DV3_DRIVER_TEST native/cuda/hot_batch_test.cpp -o .local/hot_driver_test.exe
    & .local\upstream_test.exe
    if ($LASTEXITCODE) { throw 'Upstream arithmetic checks failed' }
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -DV3_DRIVER_TEST native/cuda/upstream_test.cpp -o .local/upstream_driver_test.exe
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" native/cuda/upstream_cost.cpp -o .local/upstream_cost.exe
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -I "$mh\include" -c native/cuda/upstream_runtime.cpp -o .local/upstream_runtime.o
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -I "$mh\include" -c native/cuda/hot_study.cpp -o .local/hot_study.o
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -I "$mh\include" -c native/scheduling/dual_runtime.cpp -o .local/dual_runtime.o
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -DV3_DRIVER_TEST native/scheduling/dual_test.cpp -o .local/dual_driver_test.exe
    $liveFlags = @('-DV3_ORDERED_BATCH', '.local/ordered_runtime.o', '.local/upstream_runtime.o','.local/hot_study.o','native/cuda/upstream_bridge.S')
    $liveFlags += @('.local/dual_runtime.o','native/scheduling/dual_bridge.S')
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -DV3_DRIVER_TEST native/scheduling/census_test.cpp -o .local/census_driver_test.exe
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -I "$mh\include" -c native/scheduling/census_runtime.cpp -o .local/census_runtime.o
    $liveFlags += @('.local/census_runtime.o')
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -I "$mh\include" -c native/scheduling/resident_runtime.cpp -o .local/resident_runtime.o
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -DV3_DRIVER_TEST native/scheduling/resident_test.cpp -o .local/resident_driver_test.exe
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -I "$mh\include" -c native/scheduling/need_runtime.cpp -o .local/need_runtime.o
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -I "$mh\include" -c native/scheduling/phase_runtime.cpp -o .local/phase_runtime.o
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -DV3_DRIVER_TEST native/scheduling/phase_test.cpp -o .local/phase_driver_test.exe
    $liveFlags += @('.local/phase_runtime.o','-DV3_PHASE_ACTIONS')
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -DV3_DRIVER_TEST native/scheduling/need_test.cpp -o .local/need_driver_test.exe
    $liveFlags += @('.local/resident_runtime.o','.local/need_runtime.o','native/diag/bench_dxgi.S')
}
if ($LiveMarket) {
    if ($TaskTiming -or $QueueRanges -or $QueueRuns) { throw "Build LiveMarket in isolation" }
    if (-not $env:CUDA_PATH) { throw "LiveMarket requires CUDA Toolkit and MSVC to build" }
    & .\scripts\build_market_ptx.cmd
    if ($LASTEXITCODE -ne 0) { throw "CUDA PTX build failed" }
    $ptx = Get-Content .local/live_basis.ptx -Raw
    if ($ptx -notmatch '\.entry prepare_market\(' -or $ptx.Contains(')v3ptx"')) { throw 'Unexpected market PTX' }
    ('static constexpr char market_ptx[]=R"v3ptx('+$ptx+')v3ptx";') |
        Set-Content .local/live_ptx.inc -Encoding ascii
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -DV3_LIVE_MARKET -c native/cuda/live_market.cpp -o .local/live_market.o
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -DV3_DRIVER_TEST native/cuda/pop_jobs_test.cpp -o .local/pop_jobs_driver_test.exe
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -DV3_DRIVER_TEST native/cuda/live_basis_test.cpp -o .local/live_driver_test.exe
    Build-Target -I.local -isystem "$env:CUDA_PATH/include" -DV3_DRIVER_TEST native/cuda/market_pipeline_test.cpp -o .local/market_pipeline_driver_test.exe
    Build-Target -DV3_LIVE_WORKER_TEST -DV3_LIVE_MARKET native/economy/market_delta_fast_test.cpp .local/live_market.o -o .local/live_worker_test.exe
    $liveFlags = @('-DV3_LIVE_MARKET', '.local/live_market.o')
}
# Optional queue experiments keep the existing bit 61 guards and player mask.
$queueFlags = @()
if ($QueueRuns) { $queueFlags += '-DV3_QUEUE_RUNS' }
if ($QueueRanges) { $queueFlags += '-DV3_QUEUE_RANGES' }
if ($queueFlags.Count) { $queueFlags += '-DV3_QUEUE_METRICS' }
if ($TaskTiming) {
    $traceFlags = @('-DV3_PROFILE')
    Build-Target native/profiling/predictions_test.cpp -o .local/predictions_test.exe
    & .local\predictions_test.exe
    if ($LASTEXITCODE -ne 0) { throw "Prediction test failed" }
    Build-Target native/profiling/schedule_trace_test.cpp @traceFlags -o .local/schedule_trace_test.exe
    & .local\schedule_trace_test.exe
    if ($LASTEXITCODE -ne 0) { throw "Schedule trace test failed" }
    Build-Target native/scheduling/dependency_join_test.cpp @traceFlags -I "$mh\include" -o .local/dependency_join_test.exe
    & .local\dependency_join_test.exe
    if ($LASTEXITCODE -ne 0) { throw "Dependency join test failed" }
    Build-Target native/memory/join_deflate_test.cpp native/memory/join_deflate.cpp @traceFlags -I "$mh\include" -lcrypt32 -o .local/join_deflate_test.exe
    & .local\join_deflate_test.exe
    if ($LASTEXITCODE -ne 0) { throw "Join compression test failed" }
    Build-Target native/ai/mp_unlock_test.cpp @traceFlags -o .local/mp_unlock_test.exe
    & .local\mp_unlock_test.exe
    if ($LASTEXITCODE -ne 0) { throw "MP unlock test failed" }
    Build-Target native/ai/updateai_commit_probe_test.cpp @traceFlags -o .local/updateai_commit_probe_test.exe
    & .local\updateai_commit_probe_test.exe
    if ($LASTEXITCODE -ne 0) { throw "UpdateAI commit probe test failed" }
    Build-Target native/diag/formation_trace_test.cpp @traceFlags -I "$mh\include" -o .local/formation_trace_test.exe
    $originalTrace = $env:V3PERF_FORMATION_TRACE
    try {
        $env:V3PERF_FORMATION_TRACE = (New-Item -ItemType Directory -Path ".local\formation-$([guid]::NewGuid().ToString('N'))").FullName
        & .local\formation_trace_test.exe
        if ($LASTEXITCODE -ne 0) { throw "Formation trace test failed" }
    } finally {
        $env:V3PERF_FORMATION_TRACE = $originalTrace
    }
    $traceSource = @('native/profiling/tasks.cpp', 'native/profiling/handoffs.cpp',
                     'native/profiling/dispatch.cpp', 'native/profiling/search.cpp',
                     'native/profiling/calls.cpp', 'native/profiling/stages.cpp',
                     'native/profiling/ai.cpp', 'native/profiling/opt_probe.cpp',
                     'native/profiling/wall_profile.cpp', 'native/scheduling/dependency_join.cpp',
                     'native/ai/updateai_commit_probe.cpp', 'native/scheduling/join_transfer.cpp', '-lcrypt32')
} else {
    Build-Target native/memory/join_rebuild_test.cpp -I "$mh\include" -o .local/join_rebuild_test.exe
    & .local\join_rebuild_test.exe
    if ($LASTEXITCODE -ne 0) { throw "Join rebuild test failed" }
}
Build-Target native/memory/combat_join_test.cpp @traceFlags -o .local/combat_join_test.exe
& .local\combat_join_test.exe
if ($LASTEXITCODE -ne 0) { throw "Combat join test failed" }
Build-Target native/diag/region_order_test.cpp @traceFlags -I "$mh\include" -o .local/region_order_test.exe
& .local\region_order_test.exe
if ($LASTEXITCODE -ne 0) { throw "Region order test failed" }
Build-Target native/diag/auto_resync_test.cpp @traceFlags -o .local/auto_resync_test.exe
& .local\auto_resync_test.exe
if ($LASTEXITCODE -ne 0) { throw "Auto resync test failed" }
Build-Target native/scheduling/session_reset_test.cpp native/scheduling/session_reset.cpp @traceFlags -I "$mh\include" -o .local/session_reset_test.exe
& .local\session_reset_test.exe
if ($LASTEXITCODE -ne 0) { throw "Session reset test failed" }
Build-Target -shared native/scheduling/tasks.cpp native/scheduling/session_reset.cpp native/scheduling/pace.cpp native/diag/mp_gui_diag.cpp native/map/diorama_opt.cpp native/map/marker_diff.cpp native/gui/military_cache.cpp native/gui/gui_update_fast.cpp native/population/parallel.cpp native/population/migration.cpp native/population/migration_commit.cpp native/population/cnpm_fast.cpp native/population/pop_fast.cpp native/population/pop_set_fast.cpp native/economy/state_trades_fast.cpp native/economy/market_delta_fast.cpp native/economy/queue_eval_fast.cpp native/memory/save_capacity.cpp native/ai/fast_paths.cpp native/ai/astar_fast.cpp native/ai/supply_astar_fast.cpp native/ai/ship_queue_batch_fast.cpp native/memory/join_deflate.cpp @traceFlags @queueFlags @liveFlags @postFlags @traceSource -I "$mh\include" .local/memory.a .local/buffer.o .local/hook.o .local/trampoline.o .local/hde64.o -luser32 '-Wl,--out-implib,.local/tasks.a' -o "$out\V3TaskQueue.dll"
# Keep both notices in the launcher, including on an incremental rebuild.
& "$toolchain\windres.exe" -I . -i native/licenses.rc -O coff -o .local/licenses.o
if ($LASTEXITCODE -ne 0) { throw "License resource compilation failed" }
foreach ($folder in $out, 'dist-plugin\V3Performance') {
    $legacyNotice = Join-Path $folder 'MinHook-LICENSE.txt'
    if (Test-Path -LiteralPath $legacyNotice -PathType Leaf) {
        Remove-Item -LiteralPath $legacyNotice
    }
}
Build-Target -shared native/engine.cpp @traceFlags .local/scheduler.a .local/memory.a .local/tasks.a -lcrypt32 -o "$out\V3Performance.dll"
Build-Target -mwindows -municode native/play.cpp .local/licenses.o -lcrypt32 -o "$out\Play.exe"
Build-Target -shared native/bootstrap/version.cpp -Wno-cast-function-type -o dist/version.dll
# Keep the optional adapter out of dist, including for scripts/benchmark.py's file checks.
New-Item -ItemType Directory -Force -Path 'dist-plugin/plugins', 'dist-plugin/V3Performance' | Out-Null
Build-Target -shared native/bootstrap/version.cpp -DV3_PLUGIN_ENTRY -Wno-cast-function-type '-Wl,--exclude-all-symbols' -o dist-plugin/plugins/V3PerformanceLoader.dll
foreach ($name in 'Play.exe', 'V3Performance.dll', 'V3Scheduler.dll', 'V3Memory.dll', 'V3TaskQueue.dll') {
    Copy-Item -LiteralPath (Join-Path $out $name) -Destination 'dist-plugin/V3Performance' -Force
}

Build-Target native/build_id_test.cpp -lcrypt32 -o .local/build_id_test.exe
Build-Target native/diag/mp_gui_diag_test.cpp @traceFlags -o .local/mp_gui_diag_test.exe
# Local fixture host for tests/bootstrap.py. Never shipped.
Build-Target native/bootstrap/entry_test.cpp -o .local/bootstrap_test.exe
Build-Target native/play_test.cpp -o .local/play_test.exe
Build-Target native/scheduling/integration.cpp .local/scheduler.a -o .local/scheduler_test.exe
Build-Target native/scheduling/queue_test.cpp @traceFlags -o .local/queue_test.exe
Build-Target native/scheduling/pace_test.cpp @traceFlags -o .local/pace_test.exe
Build-Target native/map/diorama_opt_test.cpp -o .local/diorama_opt_test.exe
Build-Target native/map/marker_diff_test.cpp -o .local/marker_diff_test.exe
Build-Target native/gui/military_cache_test.cpp @traceFlags -I "$mh\include" -o .local/military_cache_test.exe
Build-Target native/gui/gui_update_fast_test.cpp -o .local/gui_update_fast_test.exe
Build-Target native/ai/fast_paths_test.cpp -o .local/ai_fast_test.exe
Build-Target native/ai/astar_fast_test.cpp -o .local/astar_fast_test.exe
Build-Target native/ai/supply_astar_fast_test.cpp @traceFlags -o .local/supply_astar_fast_test.exe
Build-Target native/ai/ship_queue_batch_fast_test.cpp -o .local/ship_queue_batch_fast_test.exe
Build-Target native/population/pop_fast_test.cpp -o .local/pop_fast_test.exe
Build-Target native/population/pop_set_fast_test.cpp -o .local/pop_set_fast_test.exe
Build-Target native/population/cnpm_fast_test.cpp -o .local/cnpm_fast_test.exe
Build-Target native/population/cnpm_pool_test.cpp -DV3_PROFILE -I "$mh\include" -o .local/cnpm_pool_test.exe
& .local\cnpm_pool_test.exe
if ($LASTEXITCODE -ne 0) { throw "CNPM pool test failed" }
Build-Target native/wait/test.cpp -o .local/wait_test.exe
Build-Target native/memory/task_pool_test.cpp -o .local/task_pool_test.exe
Build-Target native/memory/save_capacity_test.cpp -o .local/save_capacity_test.exe
Build-Target native/population/growth_test.cpp -o .local/growth_test.exe
Build-Target native/population/migration_test.cpp -o .local/migration_test.exe
Build-Target native/population/migration_commit_test.cpp @traceFlags -o .local/migration_commit_test.exe
Build-Target native/economy/state_trades_fast_test.cpp @traceFlags -o .local/state_trades_fast_test.exe
Build-Target native/economy/employment_candidates_test.cpp -o .local/employment_candidates_test.exe
Build-Target native/cuda/pop_jobs_test.cpp -o .local/pop_jobs_test.exe
Build-Target native/scheduling/resident_test.cpp -o .local/resident_test.exe
Build-Target native/scheduling/need_test.cpp -o .local/need_test.exe
Build-Target native/scheduling/phase_test.cpp -o .local/phase_test.exe
& .local\phase_test.exe
if ($LASTEXITCODE) { throw 'Phase aggregation tests failed' }
& .local\need_test.exe
if ($LASTEXITCODE) { throw 'State demand tests failed' }
& .local\resident_test.exe
if ($LASTEXITCODE) { throw 'Resident numeric column checks failed' }
& .local\pop_jobs_test.exe
if ($LASTEXITCODE) { throw 'Population math failed' }
Build-Target native/cuda/live_basis_test.cpp @traceFlags -o .local/live_basis_cpu_test.exe
& .local\live_basis_cpu_test.exe
if ($LASTEXITCODE -ne 0) { throw "Market basis test failed" }
Build-Target native/cuda/market_pipeline_test.cpp -o .local/market_pipeline_test.exe
& .local\market_pipeline_test.exe
if ($LASTEXITCODE) { throw "Market packet or scheduler test failed" }
Build-Target native/cuda/market_resident_test.cpp @traceFlags -o .local/market_resident_test.exe
& .local\market_resident_test.exe
if ($LASTEXITCODE -ne 0) { throw "Resident market test failed" }
Build-Target native/economy/market_delta_fast_test.cpp @traceFlags -o .local/market_delta_fast_test.exe
Build-Target native/economy/queue_eval_fast_test.cpp @traceFlags @queueFlags -o .local/queue_eval_fast_test.exe
$env:Path = "$(Resolve-Path $out);$env:Path"

# The population model is an offline correctness test, deliberately excluded from dist.
Build-Target -shared native/population/module.cpp '-Wl,--out-implib,.local/population.a' -o .local/population.dll
Build-Target native/population/test.cpp .local/population.a -o .local/population_test.exe
Build-Target native/pop_test.cpp -o .local/pop_test.exe
foreach ($test in @('.local\build_id_test.exe', '.local\mp_gui_diag_test.exe', '.local\play_test.exe', '.local\queue_test.exe', '.local\pace_test.exe', '.local\diorama_opt_test.exe', '.local\marker_diff_test.exe', '.local\military_cache_test.exe', '.local\gui_update_fast_test.exe', '.local\ai_fast_test.exe', '.local\astar_fast_test.exe', '.local\supply_astar_fast_test.exe', '.local\ship_queue_batch_fast_test.exe', '.local\pop_fast_test.exe', '.local\pop_set_fast_test.exe', '.local\cnpm_fast_test.exe', '.local\wait_test.exe', '.local\task_pool_test.exe',
                    '.local\save_capacity_test.exe', '.local\growth_test.exe', '.local\migration_test.exe', '.local\migration_commit_test.exe', '.local\state_trades_fast_test.exe', '.local\market_delta_fast_test.exe', '.local\queue_eval_fast_test.exe', '.local\scheduler_test.exe',
                    '.local\employment_candidates_test.exe', '.local\population_test.exe', '.local\pop_test.exe')) {
    & $test
    if ($LASTEXITCODE -ne 0) { throw "Test failed: $test" }
}
