#Requires -Version 7.0
param(
    [string]$BuildDirectory = 'out/build/windows-x64',
    [string]$OutputDirectory = ('out/verification/module02-' + (Get-Date -Format 'yyyyMMdd-HHmmss')),
    [ValidateSet('all', 'host', 'browser', 'vulkan-config')][string]$Suite = 'all',
    [string]$H264AacFixture,
    [switch]$NativeIme,
    [switch]$NativeImeReset,
    [switch]$NativeImeGetMessage,
    [switch]$Compatibility,
    [ValidateSet('DX11', 'Vulkan')][string]$GraphicsApi = 'DX11'
)
$ErrorActionPreference = 'Stop'
if ($H264AacFixture) { $H264AacFixture = (Resolve-Path -LiteralPath $H264AacFixture -ErrorAction Stop).Path }
$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$buildRoot = [IO.Path]::GetFullPath((Join-Path $projectRoot $BuildDirectory))
$outputRoot = [IO.Path]::GetFullPath((Join-Path $projectRoot $OutputDirectory))
if (-not $buildRoot.StartsWith($projectRoot + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase) -or
    -not $outputRoot.StartsWith($projectRoot + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Build and verification paths must stay inside this project.'
}
$application = Join-Path $buildRoot 'app/Release/XinGameMate.exe'
$graphicsTest = Join-Path $buildRoot 'Release/overlay_tests.exe'
$graphicsProgram = if ($GraphicsApi -eq 'Vulkan') { Join-Path $buildRoot 'Release/vulkan_overlay_tests.exe' } else { $graphicsTest }
foreach ($path in @($application, $graphicsTest, $graphicsProgram)) { if (-not (Test-Path -LiteralPath $path)) { throw "Build first: $path" } }
New-Item -ItemType Directory -Path $outputRoot -Force | Out-Null
$mediaRoot = Join-Path $projectRoot '.deps/test-media'
$mediaFile = Join-Path $mediaRoot 'bear-320x240-video-only.webm'
$mediaHash = '744978D48D76AB0A251CFA42E67EBBFADBD34AFDB0C61579022C5A5484AD8504'
if (-not (Test-Path -LiteralPath $mediaFile)) {
    New-Item -ItemType Directory -Path $mediaRoot -Force | Out-Null
    $response = Invoke-WebRequest -Uri 'https://chromium.googlesource.com/chromium/src/+/main/media/test/data/bear-320x240-video-only.webm?format=TEXT'
    [IO.File]::WriteAllBytes($mediaFile, [Convert]::FromBase64String($response.Content))
}
if ((Get-FileHash -LiteralPath $mediaFile -Algorithm SHA256).Hash -ne $mediaHash) { throw 'Chromium test media checksum mismatch.' }
function Invoke-HostChecks([string]$Name, [int]$Port, [bool]$BrowserChecks) {
    $testRoot = Join-Path $outputRoot $Name
    $profile = Join-Path $testRoot 'profile'
    $results = Join-Path $testRoot 'results'
    New-Item -ItemType Directory -Path $results -Force | Out-Null
    $fixtureProgram = if ($BrowserChecks) { $graphicsProgram } elseif ($Name -eq 'vulkan-config') { $graphicsTest } else { Join-Path $env:WINDIR 'System32/rundll32.exe' }
    & node (Join-Path $projectRoot 'tests/prepare-ui-fixture.mjs') $profile $fixtureProgram
    $prepareExit = $LASTEXITCODE
    if ($prepareExit -ne 0) { throw "Fixture preparation failed ($prepareExit)." }
    $fixture = Get-Content -LiteralPath (Join-Path $profile 'fixture.json') -Raw | ConvertFrom-Json
    if ($Name -eq 'vulkan-config') {
        & node (Join-Path $projectRoot 'tests/smoke-vulkan-config.mjs') prepare $Port $fixture.probeId $profile $results $fixtureProgram
        $seedExit = $LASTEXITCODE
        if ($seedExit -ne 0) { throw "Vulkan configuration preparation failed ($seedExit)." }
    }
    $arguments = @('--gamemate-test', ('--gamemate-data-dir="' + $profile + '"'), ('--gamemate-debug-port=' + $Port))
    $hostProcess = Start-Process -FilePath $application -ArgumentList $arguments -WindowStyle Hidden -PassThru
    try {
        if ($BrowserChecks) {
            $browserArguments = @((Join-Path $projectRoot 'tests/smoke-browser.mjs'), $Port, $fixture.probeId, $hostProcess.Id, $graphicsProgram, $results, $mediaFile)
            if ($GraphicsApi -eq 'Vulkan') { $browserArguments += @('--vulkan', ('--graphics-helper=' + $graphicsTest)) }
            if ($H264AacFixture) { $browserArguments += $H264AacFixture }
            if ($NativeIme -or $NativeImeReset -or $NativeImeGetMessage) { $browserArguments += '--native-ime' }
            if ($NativeImeReset) { $browserArguments += '--ime-reset' }
            if ($NativeImeGetMessage) { $browserArguments += '--get-message' }
            if ($Compatibility) { $browserArguments += '--compatibility' }
            $previousLayerPath = $env:VK_LAYER_PATH
            try {
                if ($GraphicsApi -eq 'Vulkan') { $env:VK_LAYER_PATH = Split-Path $application }
                & node @browserArguments *> (Join-Path $results 'test.log')
                $browserExit = $LASTEXITCODE
            } finally { $env:VK_LAYER_PATH = $previousLayerPath }
            $nodeExit = $browserExit
        } elseif ($Name -eq 'vulkan-config') {
            & node (Join-Path $projectRoot 'tests/smoke-vulkan-config.mjs') verify $Port $fixture.probeId $profile $results $fixtureProgram *> (Join-Path $results 'test.log')
            $nodeExit = $LASTEXITCODE
        } else {
            & node (Join-Path $projectRoot 'tests/smoke-host.mjs') $Port $results $fixture.probeId *> (Join-Path $results 'test.log')
            $nodeExit = $LASTEXITCODE
        }
        if ($nodeExit -ne 0) { Get-Content -LiteralPath (Join-Path $results 'test.log') -Tail 25; throw "${Name} checks failed ($nodeExit)." }
        if (-not $hostProcess.WaitForExit(20000)) { throw "${Name}: host did not exit normally." }
        $hostProcess.Refresh()
        if ($hostProcess.ExitCode -ne 0) { throw "${Name}: host exited with code $($hostProcess.ExitCode)." }
        $log = Get-Content -LiteralPath (Join-Path $profile 'logs/host.log') -Raw
        if ($log -notmatch 'app.shutdown_complete') { throw "${Name}: CEF shutdown did not complete." }
        $remaining = @(Get-CimInstance Win32_Process -Filter "ParentProcessId=$($hostProcess.Id)")
        if ($remaining.Count -ne 0) { throw "${Name}: child processes remain." }
        @{ VerifiedAt = [DateTime]::UtcNow.ToString('o'); ExitCode = $hostProcess.ExitCode; RemainingChildren = $remaining.Count; ShutdownComplete = $true } |
            ConvertTo-Json | Set-Content -LiteralPath (Join-Path $results 'shutdown.json')
        Write-Output "${Name}: checks and normal shutdown passed."
    } finally {
        $hostProcess.Refresh()
        if (-not $hostProcess.HasExited) {
            # This exact process was created above with an isolated test profile.
            $children = @(Get-CimInstance Win32_Process -Filter "ParentProcessId=$($hostProcess.Id)")
            foreach ($child in $children) { Stop-Process -Id $child.ProcessId -Force -ErrorAction SilentlyContinue }
            Stop-Process -Id $hostProcess.Id -Force -ErrorAction SilentlyContinue
        }
        $hostProcess.Dispose()
    }
}
if ($Suite -in @('all', 'host')) { Invoke-HostChecks 'host' 19321 $false }
if ($Suite -in @('all', 'browser')) { Invoke-HostChecks 'browser' 19322 $true }
if ($Suite -eq 'vulkan-config') { Invoke-HostChecks 'vulkan-config' 19328 $false }
Write-Output "Verification evidence: $outputRoot"
