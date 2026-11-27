#Requires -Version 7.0
param(
    [string]$BuildDirectory = 'out/build/windows-x64',
    [string]$OutputDirectory = ('out/verification/module11-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
)
$ErrorActionPreference = 'Stop'
$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$buildRoot = [IO.Path]::GetFullPath((Join-Path $projectRoot $BuildDirectory))
$outputRoot = [IO.Path]::GetFullPath((Join-Path $projectRoot $OutputDirectory))
foreach ($path in @($buildRoot, $outputRoot)) {
    if (-not $path.StartsWith($projectRoot + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
        throw 'Verification paths must stay inside this project.'
    }
}
$application = Join-Path $buildRoot 'app/Release/XinGameMate.exe'
$firstProgram = Join-Path $buildRoot 'Release/GameMateSessionGame.exe'
$secondProgram = Join-Path $buildRoot 'Release/GameMateSessionGameOther.exe'
foreach ($path in @($application, $firstProgram, $secondProgram)) {
    if (-not (Test-Path -LiteralPath $path)) { throw "Build first: $path" }
}
$profile = Join-Path $outputRoot 'profile'
if (Test-Path -LiteralPath (Join-Path $profile 'library.sqlite3')) {
    throw 'Use a fresh output directory; existing profiles are never overwritten.'
}
New-Item -ItemType Directory -Path $outputRoot -Force | Out-Null
$port = 19341
$testScript = Join-Path $projectRoot 'tests/smoke-ai.mjs'
& node $testScript 'prepare' $profile $outputRoot $port 0 0 0 $firstProgram $secondProgram
$exitCode = $LASTEXITCODE
if ($exitCode -ne 0) { throw "AI fixture preparation failed ($exitCode)." }

$first = $null; $second = $null
try {
    $first = Start-Process -FilePath $firstProgram -WindowStyle Hidden -PassThru
    $second = Start-Process -FilePath $secondProgram -WindowStyle Hidden -PassThru
    $runs = 0
    foreach ($phase in @('chat', 'restore-and-cleanup')) {
        $listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, $port)
        try { $listener.Start() } finally { $listener.Stop() }
        $arguments = @('--gamemate-test', ('--gamemate-data-dir="' + $profile + '"'), ('--gamemate-debug-port=' + $port))
        $hostProcess = Start-Process -FilePath $application -ArgumentList $arguments -WindowStyle Hidden -PassThru
        try {
            & node $testScript $phase $profile $outputRoot $port $hostProcess.Id $first.Id $second.Id $firstProgram $secondProgram *> (Join-Path $outputRoot ($phase + '.log'))
            $exitCode = $LASTEXITCODE
            if ($exitCode -ne 0) {
                Get-Content -LiteralPath (Join-Path $outputRoot ($phase + '.log')) -Tail 30
                throw "AI checks failed ($phase, $exitCode)."
            }
            if (-not $hostProcess.WaitForExit(20000)) { throw "Host did not exit normally ($phase)." }
            $hostProcess.Refresh()
            if ($hostProcess.ExitCode -ne 0) { throw "Host failed ($phase, $($hostProcess.ExitCode))." }
            $runs++
            $log = Get-Content -LiteralPath (Join-Path $profile 'logs/host.log') -Raw
            if ([regex]::Matches($log, 'app.shutdown_complete').Count -ne $runs) { throw "CEF shutdown incomplete ($phase)." }
            $remaining = @(Get-CimInstance Win32_Process -Filter "ParentProcessId=$($hostProcess.Id)")
            if ($remaining.Count) { throw "Host children remain ($phase)." }
            @{ Phase = $phase; ExitCode = $hostProcess.ExitCode; RemainingChildren = 0; ShutdownComplete = $true } |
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
} finally {
    foreach ($fixture in @($first, $second)) {
        if ($null -eq $fixture) { continue }
        $fixture.Refresh()
        if (-not $fixture.HasExited) { Stop-Process -Id $fixture.Id -Force -ErrorAction SilentlyContinue }
        $fixture.Dispose()
    }
}
Write-Output "Module 11 verification evidence: $outputRoot"
