#Requires -Version 7.0
param([string]$OutputDirectory = ('out/verification/library-' + (Get-Date -Format 'yyyyMMdd-HHmmss')))
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$output = [IO.Path]::GetFullPath((Join-Path $root $OutputDirectory))
if (-not $output.StartsWith($root + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) { throw 'Verification must stay inside the project.' }
$test = Join-Path $root 'tests/probe-library-metadata.mjs'
& node $test prepare $output
$code = $LASTEXITCODE; if ($code -ne 0) { throw "Fixture preparation failed ($code)." }
$application = Join-Path $root 'out/build/windows-x64/app/Release/XinGameMate.exe'
$profile = Join-Path $output 'profile'
$fixtures = Get-Content -LiteralPath (Join-Path $output 'fixture.json') -Raw | ConvertFrom-Json
$target = [IO.Path]::GetFullPath($fixtures[0].directory)
$matched = $false
$before = New-Object -ComObject Shell.Application
try { $existingExplorer = @($before.Windows() | ForEach-Object { $_.HWND }) }
finally { [void][Runtime.InteropServices.Marshal]::ReleaseComObject($before) }
$port = 19329
try {
foreach ($phase in @('verify', 'restore')) {
    $listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, $port)
    try { $listener.Start() } finally { $listener.Stop() }
    $process = Start-Process -FilePath $application -ArgumentList @('--gamemate-test', "--gamemate-data-dir=`"$profile`"", "--gamemate-debug-port=$port") -WindowStyle Hidden -PassThru
    try {
        & node $test $phase $output $port $process.Id *> (Join-Path $output ($phase + '.log'))
        $code = $LASTEXITCODE
        if ($code -ne 0) { Get-Content -LiteralPath (Join-Path $output ($phase + '.log')) -Tail 25; throw "Metadata checks failed ($phase, $code)." }
        if (-not $process.WaitForExit(20000)) { throw 'Host did not exit normally.' }
        if ($process.ExitCode -ne 0) { throw "Host failed ($($process.ExitCode))." }
        Get-Content -LiteralPath (Join-Path $output ($phase + '.log')) -Tail 1
    } finally {
        $process.Refresh()
        if (-not $process.HasExited) {
            foreach ($child in @(Get-CimInstance Win32_Process -Filter "ParentProcessId=$($process.Id)")) { Stop-Process -Id $child.ProcessId -Force -ErrorAction SilentlyContinue }
            Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
        }
        $process.Dispose()
    }
}
} finally {
$shell = New-Object -ComObject Shell.Application
try {
    foreach ($window in @($shell.Windows())) {
        if (-not $window.LocationURL) { continue }
        $uri = [uri]$window.LocationURL
        if ($uri.IsFile) {
            $location = [IO.Path]::GetFullPath($uri.LocalPath).TrimEnd('\')
            if ($location -eq $target.TrimEnd('\')) { $matched = $true; if ($window.HWND -notin $existingExplorer) { [void]$window.Quit() } }
            elseif ($location -eq $profile.TrimEnd('\') -and $window.HWND -notin $existingExplorer) { [void]$window.Quit() }
        }
    }
} finally { [void][Runtime.InteropServices.Marshal]::ReleaseComObject($shell) }
}
if (-not $matched) { throw 'Explorer did not expose the exact fixture installation directory.' }
@{ ExplorerTarget = $target; Verified = $true } | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $output 'directory.json')
Write-Output "Game library verification evidence: $output"
