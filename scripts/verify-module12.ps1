#Requires -Version 7.0
param(
    [string]$BuildDirectory = 'out/build/windows-x64',
    [string]$OutputDirectory = ('out/verification/module12-e2e-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
)
$ErrorActionPreference = 'Stop'
$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$buildRoot = [IO.Path]::GetFullPath((Join-Path $projectRoot $BuildDirectory))
$outputRoot = [IO.Path]::GetFullPath((Join-Path $projectRoot $OutputDirectory))
New-Item -ItemType Directory -Path $outputRoot -Force | Out-Null

$mediaMp4 = Join-Path $projectRoot '.deps/test-media/bear-1280x720.mp4'
if (-not (Test-Path -LiteralPath $mediaMp4)) { throw "Missing H.264/AAC test fixture: $mediaMp4" }

$results = @()
function Run-Step([string]$Name, [scriptblock]$Action) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Write-Output "=== [$Name] START ==="
    & $Action
    $sw.Stop()
    Write-Output ("=== [$Name] PASS ({0:N1}s) ===" -f $sw.Elapsed.TotalSeconds)
    $script:results += [ordered]@{ name = $Name; status = 'passed'; seconds = [math]::Round($sw.Elapsed.TotalSeconds, 1) }
}

Run-Step 'module02-dx11-host-and-h264' {
    & (Join-Path $PSScriptRoot 'verify-module02.ps1') -BuildDirectory $BuildDirectory -OutputDirectory "$OutputDirectory/module02-dx11" -Suite all -Compatibility -H264AacFixture $mediaMp4
    if ($LASTEXITCODE -ne 0) { throw "verify-module02 DX11 failed ($LASTEXITCODE)" }
}
Run-Step 'module02-vulkan-browser' {
    & (Join-Path $PSScriptRoot 'verify-module02.ps1') -BuildDirectory $BuildDirectory -OutputDirectory "$OutputDirectory/module02-vulkan" -Suite browser -GraphicsApi Vulkan
    if ($LASTEXITCODE -ne 0) { throw "verify-module02 Vulkan failed ($LASTEXITCODE)" }
}
Run-Step 'module02-vulkan-config' {
    & (Join-Path $PSScriptRoot 'verify-module02.ps1') -BuildDirectory $BuildDirectory -OutputDirectory "$OutputDirectory/module02-vkcfg" -Suite vulkan-config
    if ($LASTEXITCODE -ne 0) { throw "verify-module02 vulkan-config failed ($LASTEXITCODE)" }
}
Run-Step 'module03-local-data-dpapi' {
    & (Join-Path $PSScriptRoot 'verify-module03.ps1') -BuildDirectory $BuildDirectory -OutputDirectory "$OutputDirectory/module03"
    if ($LASTEXITCODE -ne 0) { throw "verify-module03 failed ($LASTEXITCODE)" }
}
Run-Step 'module05-sessions' {
    & (Join-Path $PSScriptRoot 'verify-module05.ps1') -BuildDirectory $BuildDirectory -OutputDirectory "$OutputDirectory/module05"
    if ($LASTEXITCODE -ne 0) { throw "verify-module05 failed ($LASTEXITCODE)" }
}
Run-Step 'module08-guides-multi-tab' {
    & (Join-Path $PSScriptRoot 'verify-module05.ps1') -BuildDirectory $BuildDirectory -OutputDirectory "$OutputDirectory/module08" -Guides
    if ($LASTEXITCODE -ne 0) { throw "verify-module08 guides failed ($LASTEXITCODE)" }
}
Run-Step 'module06-companion-windows' {
    & (Join-Path $PSScriptRoot 'verify-module06.ps1') -BuildDirectory $BuildDirectory -OutputDirectory "$OutputDirectory/module06"
    if ($LASTEXITCODE -ne 0) { throw "verify-module06 failed ($LASTEXITCODE)" }
}
Run-Step 'module07-records-sync' {
    & (Join-Path $PSScriptRoot 'verify-module07.ps1') -BuildDirectory $BuildDirectory -OutputDirectory "$OutputDirectory/module07"
    if ($LASTEXITCODE -ne 0) { throw "verify-module07 failed ($LASTEXITCODE)" }
}
Run-Step 'module10-ai-models' {
    & (Join-Path $PSScriptRoot 'verify-module10.ps1') -BuildDirectory $BuildDirectory -OutputDirectory "$OutputDirectory/module10"
    if ($LASTEXITCODE -ne 0) { throw "verify-module10 failed ($LASTEXITCODE)" }
}
Run-Step 'module11-ai-chat-xiaoheihe-screenshots' {
    & (Join-Path $PSScriptRoot 'verify-module11.ps1') -BuildDirectory $BuildDirectory -OutputDirectory "$OutputDirectory/module11"
    if ($LASTEXITCODE -ne 0) { throw "verify-module11 failed ($LASTEXITCODE)" }
}
Run-Step 'full-deep-audit' {
    $auditOut = Join-Path $outputRoot 'full-audit'
    $auditProfile = Join-Path $auditOut 'profile'
    $app = Join-Path $buildRoot 'app/Release/XinGameMate.exe'
    $g1 = Join-Path $buildRoot 'Release/GameMateSessionGame.exe'
    $g2 = Join-Path $buildRoot 'Release/GameMateSessionGameOther.exe'
    $auditPort = 19355
    & node (Join-Path $projectRoot 'tests/smoke-full-audit.mjs') prepare $auditProfile $auditOut $auditPort 0 0 0 $g1 $g2
    if ($LASTEXITCODE -ne 0) { throw 'full-audit prepare failed' }
    $p1 = Start-Process -FilePath $g1 -WindowStyle Hidden -PassThru
    $p2 = Start-Process -FilePath $g2 -WindowStyle Hidden -PassThru
    $hostProc = $null
    try {
        $hostProc = Start-Process -FilePath $app -ArgumentList @('--gamemate-test', ('--gamemate-data-dir="' + $auditProfile + '"'), "--gamemate-debug-port=$auditPort") -WindowStyle Hidden -PassThru
        & node (Join-Path $projectRoot 'tests/smoke-full-audit.mjs') run $auditProfile $auditOut $auditPort $hostProc.Id $p1.Id $p2.Id $g1 $g2 *> (Join-Path $auditOut 'audit.log')
        if ($LASTEXITCODE -ne 0) {
            Get-Content (Join-Path $auditOut 'audit.log') -Tail 30
            throw "smoke-full-audit failed ($LASTEXITCODE)"
        }
        if (-not $hostProc.WaitForExit(20000)) { throw 'full-audit host did not exit cleanly' }
        $hostProc.Refresh()
        if ($hostProc.ExitCode -ne 0) { throw "full-audit host exit=$($hostProc.ExitCode)" }
        $log = Get-Content (Join-Path $auditProfile 'logs/host.log') -Raw
        if ($log -notmatch 'app\.shutdown_complete') { throw 'full-audit missing app.shutdown_complete' }
        $rem = @(Get-CimInstance Win32_Process -Filter "ParentProcessId=$($hostProc.Id)")
        if ($rem.Count -ne 0) { throw 'full-audit left child processes' }
        Get-Content (Join-Path $auditOut 'audit.log') -Tail 1
    } finally {
        if ($hostProc) {
            $hostProc.Refresh()
            if (-not $hostProc.HasExited) {
                @(Get-CimInstance Win32_Process -Filter "ParentProcessId=$($hostProc.Id)") | ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
                Stop-Process -Id $hostProc.Id -Force -ErrorAction SilentlyContinue
            }
            $hostProc.Dispose()
        }
        foreach ($proc in @($p1, $p2)) {
            if ($proc -and -not $proc.HasExited) { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue }
            if ($proc) { $proc.Dispose() }
        }
    }
}

$summaryPath = Join-Path $outputRoot 'module12-summary.json'
[ordered]@{
    verifiedAtUtc = [DateTime]::UtcNow.ToString('o')
    buildDir      = $BuildDirectory
    suitesPassed  = $results.Count
    suites        = $results
} | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $summaryPath -Encoding UTF8
Write-Output "Module 12 full end-to-end verification PASSED ($($results.Count) suites): $summaryPath"
