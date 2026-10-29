#Requires -Version 7.0
param(
    [string]$BuildRoot = 'G:\cef-media',
    [uri]$ProxyUrl,
    [switch]$Resume
)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath($BuildRoot)
if ($root -match '\s') { throw 'CEF source paths must not contain spaces.' }
$depot = Join-Path $root 'depot_tools'
$pythonPointer = Join-Path $depot 'python3_bin_reldir.txt'
$automate = Join-Path $root 'tools/automate-git.py'
$client = Join-Path $depot '.cipd_client.exe'
$clientVersion = Join-Path $depot 'cipd_client_version'
$bootstrapManifest = Join-Path $depot 'bootstrap/manifest.txt'
$toolsManifest = Join-Path $depot 'cipd_manifest.txt'
foreach ($file in @($pythonPointer, $automate, $client, $clientVersion, $bootstrapManifest, $toolsManifest)) {
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "Complete local bootstrap first: $file" }
}
$pythonRelative = (Get-Content -LiteralPath $pythonPointer -Raw).Trim()
$python = [IO.Path]::GetFullPath((Join-Path $depot ($pythonRelative + '/python3.exe')))
if (-not $python.StartsWith($depot + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase) -or
    -not (Test-Path -LiteralPath $python -PathType Leaf)) {
    throw 'The depot_tools Python entry does not point to its local runtime.'
}
if ($ProxyUrl -and (-not $ProxyUrl.IsAbsoluteUri -or $ProxyUrl.Scheme -notin @('http', 'https'))) {
    throw 'ProxyUrl must be an absolute HTTP or HTTPS proxy URL.'
}
$bootstrapRoot = Join-Path $depot (($pythonRelative -split '[\\/]')[0])
$chromium = Join-Path $root 'work/chromium'
$source = Join-Path $chromium 'src'
$cef = Join-Path $root 'work/cef'
$cefCommit = '8a0b5b99fd4aac7e353f847685be05577298970c'
if ($Resume) {
    foreach ($file in @((Join-Path $chromium '.gclient'), (Join-Path $source 'chrome/VERSION'), (Join-Path $cef 'tools/patcher.py'))) {
        if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "The initial checkout is incomplete; inspect it before resuming: $file" }
    }
    $version = ConvertFrom-StringData (Get-Content -LiteralPath (Join-Path $source 'chrome/VERSION') -Raw)
    $currentVersion = (@('MAJOR', 'MINOR', 'BUILD', 'PATCH') | ForEach-Object { $version[$_] }) -join '.'
    if ($currentVersion -ne '152.0.7977.167') {
        throw 'The existing Chromium checkout is not the pinned version; it was not reset or removed.'
    }
    $checkout = & git.exe -C $cef rev-parse HEAD
    $gitExit = $LASTEXITCODE
    if ($gitExit -ne 0 -or $checkout -ne $cefCommit) { throw 'The existing CEF checkout is not the pinned commit; it was not changed.' }
}
$logs = Join-Path $root 'logs'
New-Item -ItemType Directory -Path $logs -Force | Out-Null
$log = Join-Path $logs ('source-download-' + (Get-Date -Format 'yyyyMMdd-HHmmss') + '.log')
function Invoke-Preparation([string]$Stage, [string[]]$Arguments, [string]$Executable = $client) {
    Write-Output $Stage | Tee-Object -FilePath $log -Append
    & $Executable @Arguments 2>&1 | Tee-Object -FilePath $log -Append
    $cipdExit = $LASTEXITCODE
    if ($cipdExit -ne 0) { throw "$Stage failed ($cipdExit). Log: $log" }
}
$previousHttpProxy = $env:HTTP_PROXY
$previousHttpsProxy = $env:HTTPS_PROXY
$previousTerminalUi = $env:CIPD_SIMPLE_TERMINAL_UI
$previousPath = $env:PATH
$previousUpdate = $env:DEPOT_TOOLS_UPDATE
$previousToolchain = $env:DEPOT_TOOLS_WIN_TOOLCHAIN
try {
    if ($ProxyUrl) {
        $env:HTTP_PROXY = $ProxyUrl.AbsoluteUri
        $env:HTTPS_PROXY = $ProxyUrl.AbsoluteUri
        Write-Output 'Using the explicitly supplied proxy for this download process only.'
    }
    $env:CIPD_SIMPLE_TERMINAL_UI = '1'
    $env:PATH = $depot + [IO.Path]::PathSeparator + $env:PATH
    $env:DEPOT_TOOLS_UPDATE = '0'
    $env:DEPOT_TOOLS_WIN_TOOLCHAIN = '0'
    Write-Output "Log: $log"
    Invoke-Preparation '1/4: Initialize the pinned CIPD client' @(
        'selfupdate', '-version-file', $clientVersion, '-log-level', 'info')
    Invoke-Preparation '2/4: Prepare the official Python tool package' @(
        'ensure', '-ensure-file', $bootstrapManifest, '-root', $bootstrapRoot, '-log-level', 'info')
    Invoke-Preparation '3/4: Prepare gclient and vpython tools' @(
        'ensure', '-ensure-file', $toolsManifest, '-root', (Join-Path $depot '.cipd_bin'), '-log-level', 'info')
    Write-Output '4/4: Download CEF 152, Chromium and dependencies. No CEF compilation or packaging.' | Tee-Object -FilePath $log -Append
    if ($Resume) {
        $gclient = Join-Path $depot 'gclient.bat'
        Push-Location $chromium
        try {
            # The no-history automate path skips sync/runhooks when src already
            # exists. Finish those stages explicitly through the official tools.
            Invoke-Preparation 'Resume: synchronize the remaining repositories and packages' @(
                'sync', '--nohooks', '--no-history') $gclient
            foreach ($name in @('DEPS', 'runhooks')) {
                $patch = Join-Path $cef "patch/patches/$name"
                if (Test-Path -LiteralPath ($patch + '.patch')) {
                    Invoke-Preparation "Resume: apply the official $name preparation patch" @(
                        (Join-Path $cef 'tools/patcher.py'), '--patch-file', $patch, '--patch-dir', $source) $python
                }
            }
            Invoke-Preparation 'Resume: finish dependency hooks' @('runhooks') $gclient
        } finally { Pop-Location }
    }
    & $python -u $automate `
        "--download-dir=$(Join-Path $root 'work')" `
        "--depot-tools-dir=$depot" `
        --branch=7977 `
        "--checkout=$cefCommit" `
        --no-depot-tools-update `
        --no-chromium-history `
        --x64-build `
        --no-build `
        --no-distrib 2>&1 | Tee-Object -FilePath $log -Append
    $downloadExit = $LASTEXITCODE
    if ($downloadExit -ne 0) { throw "Source and dependency download failed ($downloadExit). Log: $log" }
    Write-Output "Source and dependency preparation completed. Log: $log"
} finally {
    $env:HTTP_PROXY = $previousHttpProxy
    $env:HTTPS_PROXY = $previousHttpsProxy
    $env:CIPD_SIMPLE_TERMINAL_UI = $previousTerminalUi
    $env:PATH = $previousPath
    $env:DEPOT_TOOLS_UPDATE = $previousUpdate
    $env:DEPOT_TOOLS_WIN_TOOLCHAIN = $previousToolchain
}
