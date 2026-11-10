#Requires -Version 7.0
param(
    [string]$BuildDirectory = 'out/build/windows-x64',
    [string]$OutputDirectory,
    [switch]$Guides
)
$ErrorActionPreference = 'Stop'
if (-not $OutputDirectory) {
    $module = if ($Guides) { 'module08' } else { 'module05' }
    $OutputDirectory = 'out/verification/' + $module + '-' + (Get-Date -Format 'yyyyMMdd-HHmmss')
}
$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$buildRoot = [IO.Path]::GetFullPath((Join-Path $projectRoot $BuildDirectory))
$outputRoot = [IO.Path]::GetFullPath((Join-Path $projectRoot $OutputDirectory))
foreach ($path in @($buildRoot, $outputRoot)) {
    if (-not $path.StartsWith($projectRoot + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) { throw 'Verification paths must stay inside this project.' }
}
$application = Join-Path $buildRoot 'app/Release/XinGameMate.exe'
$firstProgram = Join-Path $buildRoot 'Release/GameMateSessionGame.exe'
$secondProgram = Join-Path $buildRoot 'Release/GameMateSessionGameOther.exe'
foreach ($path in @($application, $firstProgram, $secondProgram)) { if (-not (Test-Path -LiteralPath $path)) { throw 'Build the application and game_sessions_tests first.' } }
$profile = Join-Path $outputRoot 'profile'
if (Test-Path -LiteralPath (Join-Path $profile 'library.sqlite3')) { throw 'Use a fresh output directory.' }
New-Item -ItemType Directory -Path $outputRoot -Force | Out-Null
$port = 19325
$testScript = Join-Path $projectRoot 'tests/smoke-sessions.mjs'
$fallbackProgram = Join-Path $env:WINDIR 'System32/rundll32.exe'
& node $testScript 'prepare' $profile $outputRoot $port 0 0 0 $firstProgram $secondProgram $fallbackProgram
$prepareExit = $LASTEXITCODE
if ($prepareExit -ne 0) { throw "Session fixture preparation failed ($prepareExit)." }
$first = $null; $second = $null
try {
    $first = Start-Process -FilePath $firstProgram -WindowStyle Hidden -PassThru
    $second = Start-Process -FilePath $secondProgram -WindowStyle Hidden -PassThru
    $runs = 0
    foreach ($phase in @('save', 'restore')) {
        $listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, $port)
        try { $listener.Start() } finally { $listener.Stop() }
        $arguments = @('--gamemate-test', ('--gamemate-data-dir="' + $profile + '"'), ('--gamemate-debug-port=' + $port))
        $hostProcess = Start-Process -FilePath $application -ArgumentList $arguments -WindowStyle Hidden -PassThru
        try {
            $checks = @($phase, $profile, $outputRoot, $port, $hostProcess.Id, $first.Id, $second.Id, $firstProgram, $secondProgram, $fallbackProgram)
            if ($Guides) { $checks += '--guides' }
            & node $testScript @checks *> (Join-Path $outputRoot ($phase + '.log'))
            $testExit = $LASTEXITCODE
            if ($testExit -ne 0) { Get-Content -LiteralPath (Join-Path $outputRoot ($phase + '.log')) -Tail 20; throw "Session host checks failed ($phase, $testExit)." }
            if (-not $hostProcess.WaitForExit(20000)) { throw "Host did not exit normally ($phase)." }
            $hostProcess.Refresh()
            if ($hostProcess.ExitCode -ne 0) { throw "Host failed ($phase, $($hostProcess.ExitCode))." }
            $runs++
            $log = Get-Content -LiteralPath (Join-Path $profile 'logs/host.log') -Raw
            if ([regex]::Matches($log, 'app.shutdown_complete').Count -ne $runs) { throw "CEF did not finish shutdown ($phase)." }
            $remaining = @(Get-CimInstance Win32_Process -Filter "ParentProcessId=$($hostProcess.Id)")
            if ($remaining.Count) { throw "Host children remain ($phase)." }
            @{ Phase = $phase; ExitCode = $hostProcess.ExitCode; RemainingChildren = 0; ShutdownComplete = $true } |
                ConvertTo-Json | Set-Content -LiteralPath (Join-Path $outputRoot ($phase + '-shutdown.json'))
            if ($phase -eq 'save') {
                $first.Refresh(); $second.Refresh()
                if ($first.HasExited -or $second.HasExited) { throw 'Exiting the companion software must not terminate the game fixtures.' }
            }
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
Write-Output "Session verification evidence: $outputRoot"
