#Requires -Version 7.0
param(
    [string]$BuildDirectory = 'out/build/windows-x64',
    [string]$OutputDirectory = ('out/verification/module04-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
)
$ErrorActionPreference = 'Stop'
$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$buildRoot = [IO.Path]::GetFullPath((Join-Path $projectRoot $BuildDirectory))
$outputRoot = [IO.Path]::GetFullPath((Join-Path $projectRoot $OutputDirectory))
foreach ($path in @($buildRoot, $outputRoot)) {
    if (-not $path.StartsWith($projectRoot + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) { throw 'Verification paths must stay inside this project.' }
}
$application = Join-Path $buildRoot 'app/Release/XinGameMate.exe'
if (-not (Test-Path -LiteralPath $application)) { throw 'Build the application first.' }
$profile = Join-Path $outputRoot 'profile'
if (Test-Path -LiteralPath (Join-Path $profile 'library.sqlite3')) { throw 'Use a fresh output directory; existing profiles are never overwritten.' }
New-Item -ItemType Directory -Path $outputRoot -Force | Out-Null
& node (Join-Path $projectRoot 'tests/prepare-ui-fixture.mjs') $profile (Join-Path $env:WINDIR 'System32/rundll32.exe')
$prepareExit = $LASTEXITCODE
if ($prepareExit -ne 0) { throw "Fixture preparation failed ($prepareExit)." }
$fixture = Get-Content -LiteralPath (Join-Path $profile 'fixture.json') -Raw | ConvertFrom-Json
$port = 19324
$completedRuns = 0
foreach ($phase in @('host', 'restore')) {
    $listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, $port)
    try { $listener.Start() } finally { $listener.Stop() }
    $arguments = @('--gamemate-test', ('--gamemate-data-dir="' + $profile + '"'), ('--gamemate-debug-port=' + $port))
    $hostProcess = Start-Process -FilePath $application -ArgumentList $arguments -WindowStyle Hidden -PassThru
    try {
        if ($phase -eq 'host') {
            & node (Join-Path $projectRoot 'tests/smoke-host.mjs') $port (Join-Path $outputRoot 'host') $fixture.probeId *> (Join-Path $outputRoot 'host.log')
        } else {
            & node (Join-Path $projectRoot 'tests/smoke-library-restore.mjs') $port $outputRoot $fixture.probeId $fixture.missingId *> (Join-Path $outputRoot 'restore.log')
        }
        $testExit = $LASTEXITCODE
        if ($testExit -ne 0) { Get-Content -LiteralPath (Join-Path $outputRoot ($phase + '.log')) -Tail 20; throw "Library checks failed ($phase, $testExit)." }
        if (-not $hostProcess.WaitForExit(20000)) { throw "Host did not exit normally ($phase)." }
        $hostProcess.Refresh()
        if ($hostProcess.ExitCode -ne 0) { throw "Host failed ($phase, $($hostProcess.ExitCode))." }
        $completedRuns++
        $log = Get-Content -LiteralPath (Join-Path $profile 'logs/host.log') -Raw
        if ([regex]::Matches($log, 'app.shutdown_complete').Count -ne $completedRuns) { throw "CEF shutdown did not complete ($phase)." }
        $remaining = @(Get-CimInstance Win32_Process -Filter "ParentProcessId=$($hostProcess.Id)")
        if ($remaining.Count -ne 0) { throw "Child processes remain ($phase)." }
        @{ Phase = $phase; ExitCode = $hostProcess.ExitCode; RemainingChildren = $remaining.Count; ShutdownComplete = $true } |
            ConvertTo-Json | Set-Content -LiteralPath (Join-Path $outputRoot ($phase + '-shutdown.json'))
        Get-Content -LiteralPath (Join-Path $outputRoot ($phase + '.log')) -Tail 1
    } finally {
        $hostProcess.Refresh()
        if (-not $hostProcess.HasExited) {
            $children = @(Get-CimInstance Win32_Process -Filter "ParentProcessId=$($hostProcess.Id)")
            foreach ($child in $children) { Stop-Process -Id $child.ProcessId -Force -ErrorAction SilentlyContinue }
            Stop-Process -Id $hostProcess.Id -Force -ErrorAction SilentlyContinue
        }
        $hostProcess.Dispose()
    }
}
Write-Output "Library verification evidence: $outputRoot"
