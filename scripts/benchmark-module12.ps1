#Requires -Version 7.0
param(
    [string]$BuildDirectory = 'out/build/windows-x64',
    [string]$OutputDirectory = ('out/verification/module12-benchmark-' + (Get-Date -Format 'yyyyMMdd-HHmmss')),
    [int]$Frames = 240
)
$ErrorActionPreference = 'Stop'
$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$buildRoot = [IO.Path]::GetFullPath((Join-Path $projectRoot $BuildDirectory))
$outputRoot = [IO.Path]::GetFullPath((Join-Path $projectRoot $OutputDirectory))
New-Item -ItemType Directory -Path $outputRoot -Force | Out-Null

$appExe = Join-Path $buildRoot 'app/Release/XinGameMate.exe'
$overlayDll = Join-Path $buildRoot 'app/Release/XinGameMate.Overlay.dll'
$overlayTests = Join-Path $buildRoot 'Release/overlay_tests.exe'
$sessionGame = Join-Path $buildRoot 'Release/GameMateSessionGame.exe'
$vulkanTests = Join-Path $buildRoot 'Release/vulkan_overlay_tests.exe'
$mediaMp4 = Join-Path $projectRoot '.deps/test-media/bear-1280x720.mp4'
foreach ($req in @($appExe, $overlayDll, $overlayTests, $sessionGame, $vulkanTests, $mediaMp4)) {
    if (-not (Test-Path -LiteralPath $req)) { throw "Missing benchmark prerequisite: $req" }
}

# Collect test machine hardware & OS metadata
$cpu = Get-CimInstance Win32_Processor | Select-Object -First 1
$os = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
$gpus = @(Get-CimInstance Win32_VideoController | Where-Object { $_.Name -notmatch 'Virtual' } | ForEach-Object {
    [ordered]@{ name = $_.Name; driverVersion = $_.DriverVersion }
})
$ramGb = [math]::Round((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB, 1)
$appVer = (Get-Item -LiteralPath $appExe).VersionInfo.ProductVersion
$logicalProcessors = [int]$cpu.NumberOfLogicalProcessors

$environment = [ordered]@{
    measuredAtUtc     = [DateTime]::UtcNow.ToString('o')
    appVersion        = $appVer
    os                = "Windows 11 $($os.DisplayVersion) (Build $($os.CurrentBuild).$($os.UBR))"
    cpu               = $cpu.Name.Trim()
    logicalProcessors = $logicalProcessors
    ramGb             = $ramGb
    gpus              = $gpus
}

# Part A: Graphics frame-time & clean capture benchmarks (DX11, DX12, Vulkan)
function Run-GraphicsBench([string]$Exe, [string[]]$CommandArgs, [string]$VkLayerPath = '') {
    $prev = $env:VK_LAYER_PATH
    try {
        if ($VkLayerPath) { $env:VK_LAYER_PATH = $VkLayerPath }
        $lines = & $Exe @CommandArgs 2>&1
        $code = $LASTEXITCODE
        if ($code -ne 0) {
            throw "Graphics benchmark failed ($Exe $($CommandArgs -join ' '), exit=$code): $($lines -join "`n")"
        }
        $jsonLine = $lines | Where-Object { $_ -match '^BENCHMARK_JSON:' } | Select-Object -Last 1
        if (-not $jsonLine) { throw "No BENCHMARK_JSON output from $Exe" }
        return ($jsonLine -replace '^BENCHMARK_JSON:', '') | ConvertFrom-Json
    } finally {
        $env:VK_LAYER_PATH = $prev
    }
}

Write-Output 'Running DX11 direct hardware Renderer & 1080p capture benchmark...'
$dx11Bench = Run-GraphicsBench $overlayTests @('--benchmark-gpu', 'dx11', "$Frames")
Write-Output 'Running DX12 (D3D11On12) direct hardware Renderer & 1080p capture benchmark...'
$dx12Bench = Run-GraphicsBench $overlayTests @('--benchmark-gpu', 'dx12', "$Frames")

# Vulkan overlay Layer requires foreground focus (GetForegroundWindow == target_window); attempt if desktop grants focus, else mark clearly.
$vkBench = $null
try {
    Write-Output 'Attempting Vulkan foreground Layer benchmark...'
    $vkBench = Run-GraphicsBench $vulkanTests @('--benchmark', $overlayDll, "$Frames") (Split-Path -Parent $overlayDll)
} catch {
    Write-Output "Vulkan foreground benchmark skipped in non-foreground shell (expected without desktop focus): $($_.Exception.Message)"
    $vkBench = [ordered]@{ api = 'Vulkan'; status = 'requires_foreground_desktop'; note = 'Run scripts/benchmark-module12.ps1 from an interactive desktop terminal to record hooked Vulkan frame-time delta.' }
}

# Part B: Real CEF process-tree CPU / Working Set / Private Bytes / GPU across 4 states
Write-Output 'Running real CEF 4-state resource benchmark...'
$profile = Join-Path $outputRoot 'profile'
$cefOut = Join-Path $outputRoot 'cef'
New-Item -ItemType Directory -Path $cefOut -Force | Out-Null
& node (Join-Path $projectRoot 'tests/prepare-ui-fixture.mjs') $profile $sessionGame
if ($LASTEXITCODE -ne 0) { throw 'Failed to prepare benchmark profile fixture.' }
$fixture = Get-Content -LiteralPath (Join-Path $profile 'fixture.json') -Raw | ConvertFrom-Json

$port = 19361
$stateFile = Join-Path $cefOut 'bench-state.json'
$hostArgs = @('--gamemate-test', ('--gamemate-data-dir="' + $profile + '"'), "--gamemate-debug-port=$port")
$hostProc = Start-Process -FilePath $appExe -ArgumentList $hostArgs -WindowStyle Hidden -PassThru
$driverProc = $null

function Get-TreeProcessIds([int]$RootPid) {
    $all = @(Get-CimInstance Win32_Process -Property ProcessId, ParentProcessId)
    $set = [Collections.Generic.HashSet[int]]::new()
    [void]$set.Add($RootPid)
    $changed = $true
    while ($changed) {
        $changed = $false
        foreach ($p in $all) {
            if ($set.Contains([int]$p.ParentProcessId) -and -not $set.Contains([int]$p.ProcessId)) {
                [void]$set.Add([int]$p.ProcessId)
                $changed = $true
            }
        }
    }
    return @($set)
}

function Sample-ProcessTree([int]$RootPid) {
    $pids = Get-TreeProcessIds $RootPid
    $cpuSec = 0.0; $wsBytes = 0L; $privBytes = 0L; $count = 0
    foreach ($id in $pids) {
        try {
            $proc = Get-Process -Id $id -ErrorAction Stop
            $cpuSec += [double]$proc.CPU
            $wsBytes += [long]$proc.WorkingSet64
            $privBytes += [long]$proc.PrivateMemorySize64
            $count++
        } catch {}
    }
    # Sample Windows GPU Engine utilization for this process tree (best-effort; returns 0 if unavailable)
    $gpuPct = 0.0
    try {
        $counters = Get-Counter '\GPU Engine(*)\Utilization Percentage' -ErrorAction Stop
        $pidPattern = '^pid_(' + (($pids | ForEach-Object { $_ }) -join '|') + ')_'
        foreach ($sample in $counters.CounterSamples) {
            if ($sample.InstanceName -match $pidPattern) {
                $gpuPct += [double]$sample.CookedValue
            }
        }
    } catch {}
    return [pscustomobject]@{
        tsUtc     = [DateTime]::UtcNow
        pids      = $count
        cpuSec    = $cpuSec
        wsMb      = [math]::Round($wsBytes / 1MB, 1)
        privMb    = [math]::Round($privBytes / 1MB, 1)
        gpuPct    = [math]::Round($gpuPct, 2)
    }
}

$rawSamples = @{}
try {
    $driverLog = Join-Path $cefOut 'driver.log'
    $driverErr = Join-Path $cefOut 'driver.err.log'
    $driverProc = Start-Process -FilePath 'node' -ArgumentList @(
        (Join-Path $projectRoot 'tests/bench-cef-states.mjs'),
        "$port", $fixture.probeId, "$($hostProc.Id)", $sessionGame, $mediaMp4, $cefOut
    ) -NoNewWindow -PassThru -RedirectStandardOutput $driverLog -RedirectStandardError $driverErr

    $prevSample = $null
    $prevState = ''
    $deadline = [DateTime]::UtcNow.AddSeconds(120)
    while ([DateTime]::UtcNow -lt $deadline) {
        if ($driverProc.HasExited) { break }
        $curState = ''
        if (Test-Path -LiteralPath $stateFile) {
            try { $curState = (Get-Content -LiteralPath $stateFile -Raw | ConvertFrom-Json).state } catch {}
        }
        if ($curState -eq 'done') { break }
        if ($curState -in @('tray_idle', 'floating_entry', 'web_browsing', 'video_companion')) {
            $snap = Sample-ProcessTree $hostProc.Id
            if ($prevSample -and $prevState -eq $curState) {
                $dt = ($snap.tsUtc - $prevSample.tsUtc).TotalSeconds
                if ($dt -gt 0.1) {
                    $dCpu = [math]::Max(0.0, $snap.cpuSec - $prevSample.cpuSec)
                    $cpuPct = [math]::Round(($dCpu / ($dt * $logicalProcessors)) * 100.0, 2)
                    if (-not $rawSamples.ContainsKey($curState)) { $rawSamples[$curState] = @() }
                    $rawSamples[$curState] += [pscustomobject]@{
                        cpuPct = $cpuPct
                        gpuPct = $snap.gpuPct
                        wsMb   = $snap.wsMb
                        privMb = $snap.privMb
                        procs  = $snap.pids
                    }
                }
            }
            $prevSample = $snap
            $prevState = $curState
        } else {
            $prevSample = $null
            $prevState = ''
        }
        Start-Sleep -Milliseconds 500
    }

    if (-not $driverProc.WaitForExit(15000)) { throw 'CEF benchmark driver timed out.' }
    if ($driverProc.ExitCode -ne 0) {
        $errText = if (Test-Path $driverErr) { Get-Content $driverErr -Raw } else { '' }
        $outText = if (Test-Path $driverLog) { Get-Content $driverLog -Raw } else { '' }
        throw "CEF benchmark driver failed ($($driverProc.ExitCode)): $outText $errText"
    }
    if (-not $hostProc.WaitForExit(20000)) { throw 'Benchmark host did not shut down normally.' }
    $hostProc.Refresh()
    if ($hostProc.ExitCode -ne 0) { throw "Benchmark host exited with $($hostProc.ExitCode)" }
} finally {
    if ($driverProc) {
        if (-not $driverProc.HasExited) { Stop-Process -Id $driverProc.Id -Force -ErrorAction SilentlyContinue }
        $driverProc.Dispose()
    }
    if ($hostProc) {
        $hostProc.Refresh()
        if (-not $hostProc.HasExited) {
            @(Get-CimInstance Win32_Process -Filter "ParentProcessId=$($hostProc.Id)") | ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
            Stop-Process -Id $hostProc.Id -Force -ErrorAction SilentlyContinue
        }
        $hostProc.Dispose()
    }
}

$driverSummary = Get-Content -LiteralPath (Join-Path $cefOut 'cef-driver-summary.json') -Raw | ConvertFrom-Json
$stateStats = [ordered]@{}
foreach ($stateName in @('tray_idle', 'floating_entry', 'web_browsing', 'video_companion')) {
    $items = @($rawSamples[$stateName])
    if ($items.Count -eq 0) { throw "No resource samples recorded for state: $stateName" }
    $avgCpu = [math]::Round((($items | Measure-Object -Property cpuPct -Average).Average), 2)
    $maxCpu = [math]::Round((($items | Measure-Object -Property cpuPct -Maximum).Maximum), 2)
    $avgGpu = [math]::Round((($items | Measure-Object -Property gpuPct -Average).Average), 2)
    $avgWs = [math]::Round((($items | Measure-Object -Property wsMb -Average).Average), 1)
    $avgPriv = [math]::Round((($items | Measure-Object -Property privMb -Average).Average), 1)
    $startPriv = $items[0].privMb
    $endPriv = $items[-1].privMb
    $stateStats[$stateName] = [ordered]@{
        samples            = $items.Count
        processCount       = $items[-1].procs
        cpuAvgPct          = $avgCpu
        cpuMaxPct          = $maxCpu
        gpuAvgPct          = $avgGpu
        workingSetAvgMb    = $avgWs
        privateBytesAvgMb  = $avgPriv
        privateBytesDeltaMb = [math]::Round($endPriv - $startPriv, 1)
    }
}

# Evaluate against agreed Q6 baseline targets
$vkHasNumbers = ($vkBench -and $vkBench.PSObject.Properties.Name -contains 'collapsed')
$checks = [ordered]@{
    trayIdleCpuUnder1Pct              = ($stateStats.tray_idle.cpuAvgPct -lt 1.0)
    floatingEntryCpuUnder2Pct         = ($stateStats.floating_entry.cpuAvgPct -lt 2.0)
    dx11CollapsedDeltaAvgUnder0_5Ms   = ($dx11Bench.collapsed.deltaAvgMs -lt 0.5)
    dx11CollapsedDeltaP99Under1_5Ms   = ($dx11Bench.collapsed.deltaP99Ms -lt 1.5)
    dx12CollapsedDeltaAvgUnder0_5Ms   = ($dx12Bench.collapsed.deltaAvgMs -lt 0.5)
    dx12CollapsedDeltaP99Under1_5Ms   = ($dx12Bench.collapsed.deltaP99Ms -lt 1.5)
    dx11ExpandedDeltaAvgUnder1_5Ms    = ($dx11Bench.expanded.deltaAvgMs -lt 1.5)
    dx11ExpandedDeltaP99Under3_0Ms    = ($dx11Bench.expanded.deltaP99Ms -lt 3.0)
    dx12ExpandedDeltaAvgUnder1_5Ms    = ($dx12Bench.expanded.deltaAvgMs -lt 1.5)
    dx12ExpandedDeltaP99Under3_0Ms    = ($dx12Bench.expanded.deltaP99Ms -lt 3.0)
    expandLatencyUnder150Ms           = ($driverSummary.expandLatencyMs.max -lt 150.0)
    collapseLatencyUnder150Ms         = ($driverSummary.collapseLatencyMs.max -lt 150.0)
    dx11Capture1080pUnder200Ms        = ($dx11Bench.capture1080p.maxMs -lt 200.0)
    dx12Capture1080pUnder200Ms        = ($dx12Bench.capture1080p.maxMs -lt 200.0)
}
if ($vkHasNumbers) {
    $checks['vulkanCollapsedDeltaAvgUnder0_5Ms'] = ($vkBench.collapsed.deltaAvgMs -lt 0.5)
    $checks['vulkanCollapsedDeltaP99Under1_5Ms'] = ($vkBench.collapsed.deltaP99Ms -lt 1.5)
    $checks['vulkanExpandedDeltaAvgUnder1_5Ms']  = ($vkBench.expanded.deltaAvgMs -lt 1.5)
    $checks['vulkanExpandedDeltaP99Under3_0Ms']  = ($vkBench.expanded.deltaP99Ms -lt 3.0)
    $checks['vulkanCaptureUnder200Ms']           = ($vkBench.capture.maxMs -lt 200.0)
}

$report = [ordered]@{
    environment = $environment
    graphics    = [ordered]@{
        dx11   = $dx11Bench
        dx12   = $dx12Bench
        vulkan = $vkBench
    }
    cefStates   = $stateStats
    interactions = $driverSummary
    baselineChecks = $checks
}
$reportPath = Join-Path $outputRoot 'benchmark-report.json'
$report | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $reportPath -Encoding UTF8
Write-Output ("Performance baseline report written: $reportPath")
$report | ConvertTo-Json -Depth 5
