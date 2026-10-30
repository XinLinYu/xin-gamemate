#Requires -Version 7.0
param(
    [Parameter(Mandatory)][int]$GameProcessId,
    [Parameter(Mandatory)][string]$GameExecutable,
    [string]$OutputDirectory = ('out/verification/game-ime-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$output = [IO.Path]::GetFullPath((Join-Path $root $OutputDirectory))
if (-not $output.StartsWith($root + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) { throw 'Evidence must stay inside this project.' }
$gamePath = (Resolve-Path -LiteralPath $GameExecutable).Path
$profile = Join-Path $output 'profile'
$results = Join-Path $output 'results'
$app = Join-Path $root 'out/build/windows-x64/app/Release/XinGameMate.exe'
$helper = Join-Path $root 'out/build/windows-x64/Release/overlay_tests.exe'
foreach ($path in @($app, $helper)) { if (-not (Test-Path -LiteralPath $path)) { throw "Build first: $path" } }
New-Item -ItemType Directory -Path $results -Force | Out-Null
& node (Join-Path $root 'tests/prepare-ui-fixture.mjs') $profile $gamePath
$exitCode = $LASTEXITCODE
if ($exitCode -ne 0) { throw "Fixture preparation failed ($exitCode)." }
$fixture = Get-Content -LiteralPath (Join-Path $profile 'fixture.json') -Raw | ConvertFrom-Json
$arguments = @('--gamemate-test', ('--gamemate-data-dir="' + $profile + '"'), '--gamemate-debug-port=19324')
$hostProcess = Start-Process -FilePath $app -ArgumentList $arguments -WindowStyle Hidden -PassThru
try {
    & node (Join-Path $root 'tests/smoke-game-ime.mjs') 19324 $fixture.probeId $GameProcessId $gamePath $helper $results *> (Join-Path $results 'test.log')
    $exitCode = $LASTEXITCODE
    Get-Content -LiteralPath (Join-Path $results 'test.log') -Tail 18
    if ($exitCode -ne 0) { throw "Real-game IME checks failed ($exitCode)." }
    if (-not $hostProcess.WaitForExit(20000)) { throw 'The isolated test host did not close normally.' }
    $hostProcess.Refresh()
    if ($hostProcess.ExitCode -ne 0) { throw "Test host exited with code $($hostProcess.ExitCode)." }
    Write-Output "Real-game IME evidence: $output"
} finally {
    $hostProcess.Refresh()
    if (-not $hostProcess.HasExited) {
        # Only this isolated test host and its own CEF children are cleaned up.
        $children = @(Get-CimInstance Win32_Process -Filter "ParentProcessId=$($hostProcess.Id)")
        foreach ($child in $children) { Stop-Process -Id $child.ProcessId -Force -ErrorAction SilentlyContinue }
        Stop-Process -Id $hostProcess.Id -Force -ErrorAction SilentlyContinue
    }
    $hostProcess.Dispose()
}
