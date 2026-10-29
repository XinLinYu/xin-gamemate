#Requires -Version 7.0
param(
    [string]$BuildRoot = 'G:\cef-media',
    [int]$Jobs = 4,
    [switch]$ConfigureOnly,
    [switch]$KeepGoing,
    [ValidateSet('Check', 'Configure', 'Build', 'Package')]
    [string]$Stage = 'Build'
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
if ($Jobs -lt 1) { throw 'Jobs must be positive.' }
# Keep the original configure-then-build invocation and -ConfigureOnly working.
$configureFirst = -not $PSBoundParameters.ContainsKey('Stage')
if ($ConfigureOnly) {
    if ($PSBoundParameters.ContainsKey('Stage') -and $Stage -ne 'Configure') { throw 'Use either -ConfigureOnly or -Stage, not both.' }
    $Stage = 'Configure'
}

function Test-MediaConfiguration([string]$Directory, [System.Collections.IDictionary]$Arguments) {
    $argsFile = Join-Path $Directory 'args.gn'
    if (-not (Test-Path -LiteralPath (Join-Path $Directory 'build.ninja') -PathType Leaf) -or
        -not (Test-Path -LiteralPath $argsFile -PathType Leaf)) { return $false }
    $contents = Get-Content -LiteralPath $argsFile -Raw
    foreach ($key in $Arguments.Keys) {
        if ($contents -notmatch ('(?m)^\s*' + [regex]::Escape($key) + '\s*=\s*' + [regex]::Escape($Arguments[$key]) + '\s*$')) { return $false }
    }
    return $true
}

function Get-MediaOutputs([string]$Directory) {
    $outputs = [ordered]@{}
    foreach ($name in @('libcef.dll', 'libcef.dll.lib', 'bootstrap.exe', 'bootstrapc.exe')) {
        $path = Join-Path $Directory $name
        $outputs[$name] = (Test-Path -LiteralPath $path -PathType Leaf) -and (Get-Item -LiteralPath $path).Length -gt 0
    }
    return $outputs
}

function Assert-MediaSdk([string]$Directory, [string]$Version) {
    foreach ($file in @('include/cef_version.h', 'cmake/FindCEF.cmake', 'libcef_dll/CMakeLists.txt',
        'Release/libcef.dll', 'Release/libcef.lib', 'Release/bootstrap.exe', 'Release/bootstrapc.exe',
        'Resources/resources.pak', 'Resources/icudtl.dat', 'Resources/locales/en-US.pak', 'LICENSE.txt', 'README.txt', 'CREDITS.html')) {
        $path = Join-Path $Directory $file
        if (-not (Test-Path -LiteralPath $path -PathType Leaf) -or (Get-Item -LiteralPath $path).Length -eq 0) { throw "Incomplete CEF SDK: $path" }
    }
    $header = Get-Content -LiteralPath (Join-Path $Directory 'include/cef_version.h') -Raw
    if ($header -notmatch ('(?m)^#define CEF_VERSION "' + [regex]::Escape($Version) + '"\s*$')) { throw 'The packaged CEF version does not match the project pin.' }
}

function Assert-MediaBuildSucceeded([string]$LogDirectory) {
    $latest = Get-ChildItem -LiteralPath $LogDirectory -Filter 'media-build-*.log.ninja.json' -File |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if (-not $latest) { throw 'Complete a successful -Stage Build before packaging.' }
    $receipt = Get-Content -LiteralPath $latest.FullName -Raw | ConvertFrom-Json
    if ($receipt.Status -ne 'Succeeded' -or $receipt.ExitCode -ne 0) { throw "The latest build did not succeed; packaging is blocked. Receipt: $($latest.FullName)" }
}

function Invoke-MediaCommand([string]$Executable, [string[]]$Arguments, [string]$Directory) {
    Write-Output ("Command: $Executable " + ($Arguments -join ' ')) | Tee-Object -FilePath $log -Append
    Push-Location $Directory
    try {
        & $Executable @Arguments 2>&1 | Tee-Object -FilePath $log -Append
        $state.ExitCode = $LASTEXITCODE
        if ($state.ExitCode -ne 0) { throw "CEF $Stage command failed ($($state.ExitCode)). Log: $log" }
    } finally { Pop-Location }
}

function Restore-MediaEnvironment([System.Collections.IDictionary]$Values) {
    foreach ($key in $Values.Keys) {
        if ($null -eq $Values[$key]) { Remove-Item -LiteralPath "Env:$key" -ErrorAction SilentlyContinue }
        else { Set-Item -LiteralPath "Env:$key" -Value $Values[$key] }
    }
}

$root = [IO.Path]::GetFullPath($BuildRoot)
$depot = Join-Path $root 'depot_tools'
$source = Join-Path $root 'work/chromium/src'
$cef = Join-Path $source 'cef'
$build = Join-Path $source 'out/Release_GN_x64'
$pin = Get-Content -LiteralPath (Join-Path $PSScriptRoot '../cmake/cef-version.json') -Raw | ConvertFrom-Json
$sdk = Join-Path $root "sdk/cef_binary_$($pin.version)_windows64_media_minimal"
$pythonPointer = Join-Path $depot 'python3_bin_reldir.txt'
if (-not (Test-Path -LiteralPath $pythonPointer -PathType Leaf)) { throw 'Complete source and tool preparation first.' }
$python = [IO.Path]::GetFullPath((Join-Path $depot ((Get-Content -LiteralPath $pythonPointer -Raw).Trim() + '/python3.exe')))
if (-not $python.StartsWith($depot + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Python must come from the prepared depot_tools runtime.'
}
$ninja = Join-Path $source 'third_party/ninja/ninja.exe'
$hook = Join-Path $cef 'tools/gclient_hook.py'
foreach ($file in @($python, $ninja, $hook, (Join-Path $source 'buildtools/win/gn.exe'))) {
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing prepared build input: $file" }
}
$version = ConvertFrom-StringData (Get-Content -LiteralPath (Join-Path $source 'chrome/VERSION') -Raw)
$currentVersion = (@('MAJOR', 'MINOR', 'BUILD', 'PATCH') | ForEach-Object { $version[$_] }) -join '.'
if ($currentVersion -ne '152.0.7977.167') { throw 'The source checkout does not match the pinned Chromium version.' }
$cefCommit = & git.exe -C $cef rev-parse HEAD
$sourceExit = $LASTEXITCODE
if ($sourceExit -ne 0 -or $cefCommit -ne '8a0b5b99fd4aac7e353f847685be05577298970c') { throw 'The CEF source does not match the pinned commit.' }
$chromiumCommit = & git.exe -C $source rev-parse HEAD
$sourceExit = $LASTEXITCODE
if ($sourceExit -ne 0 -or $chromiumCommit -ne 'dd78960ccd8a03a2fe1f629543d27783885b78e9') { throw 'The Chromium source does not match the pinned commit.' }
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'Visual Studio Installer discovery tool is missing.' }
$visualStudio = & $vswhere -latest -version '[17.0,18.0)' -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$discoveryExit = $LASTEXITCODE
if ($discoveryExit -ne 0 -or -not $visualStudio) { throw 'Visual Studio 2022 C++ tools were not found.' }
$windowsSdk = (Get-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots' -Name KitsRoot10).KitsRoot10
if (-not (Test-Path -LiteralPath $windowsSdk -PathType Container)) { throw 'The registered Windows SDK directory is missing.' }
$debugger = Join-Path $windowsSdk 'Debuggers/x64/dbghelp.dll'
if (-not (Test-Path -LiteralPath $debugger -PathType Leaf)) {
    throw "Add the Debugging Tools for Windows feature to the existing Windows SDK, then retry. Missing: $debugger"
}
$gn = [ordered]@{
    is_official_build = 'true'; is_component_build = 'false'; is_debug = 'false'; target_cpu = '"x64"'
    proprietary_codecs = 'true'; ffmpeg_branding = '"Chrome"'
    chrome_pgo_phase = '0'; use_thin_lto = 'false'; symbol_level = '1'; concurrent_links = '1'
    use_remoteexec = 'false'; use_siso = 'false'
}
if ($Stage -eq 'Check') {
    [ordered]@{ BuildRoot = $root; CefVersion = $pin.version; CefCommit = $cefCommit; ChromiumCommit = $chromiumCommit
        ConfigurationReady = (Test-MediaConfiguration $build $gn); BuildOutputs = (Get-MediaOutputs $build); SdkRoot = $sdk } | ConvertTo-Json
    return
}
$logs = Join-Path $root 'logs'
New-Item -ItemType Directory -Path $logs -Force | Out-Null
$log = Join-Path $logs ("media-$($Stage.ToLowerInvariant())-" + (Get-Date -Format 'yyyyMMdd-HHmmss-fff') + '.log')
$stateFile = if ($Stage -eq 'Build') { $log + '.ninja.json' } else { $log + '.json' }
$state = [ordered]@{ Stage = $Stage; Status = 'Running'; StartedAt = [DateTime]::UtcNow.ToString('o')
    FinishedAt = $null; ExitCode = $null; KeepGoing = [bool]$KeepGoing; RequiredOutputs = $null; SdkRoot = $null; Error = $null }
$state | ConvertTo-Json | Set-Content -LiteralPath $stateFile
$environment = @{
    PATH = (Join-Path $source 'buildtools/win') + [IO.Path]::PathSeparator + $depot + [IO.Path]::PathSeparator + $env:PATH
    DEPOT_TOOLS_UPDATE = '0'
    DEPOT_TOOLS_WIN_TOOLCHAIN = '0'
    GYP_MSVS_VERSION = '2022'
    vs2022_install = $visualStudio
    WINDOWSSDKDIR = $windowsSdk
    CIPD_DISABLE_NETWORK = '1'
    GN_OUT_CONFIGS = 'Release_GN_x64'
    GN_DEFINES = ($gn.Keys | ForEach-Object { $_ + '=' + $gn[$_] }) -join ' '
}
$previous = @{}
try {
    foreach ($key in $environment.Keys) {
        $previous[$key] = [Environment]::GetEnvironmentVariable($key, 'Process')
        [Environment]::SetEnvironmentVariable($key, $environment[$key], 'Process')
    }
    Write-Output "Stage: $Stage; log: $log; receipt: $stateFile"
    if ($Stage -eq 'Configure' -or ($Stage -eq 'Build' -and $configureFirst)) {
        Invoke-MediaCommand $python @('-u', $hook) $cef
    }
    if (-not (Test-MediaConfiguration $build $gn)) { throw 'Media configuration is missing or differs. Run -Stage Configure first; existing outputs were not cleaned.' }
    if ($Stage -eq 'Build') {
        $ninjaArguments = @('-C', 'out/Release_GN_x64', '-j', $Jobs)
        if ($KeepGoing) { $ninjaArguments += @('-k', '0') }
        $ninjaArguments += @('libcef', 'bootstrap', 'bootstrapc')
        Invoke-MediaCommand $ninja $ninjaArguments $source
    }
    if ($Stage -ne 'Configure') {
        $state.RequiredOutputs = Get-MediaOutputs $build
        foreach ($name in $state.RequiredOutputs.Keys) {
            if (-not $state.RequiredOutputs[$name]) { throw "Required build output is missing or empty: $name. Complete -Stage Build before packaging." }
        }
    }
    if ($Stage -eq 'Package') {
        Assert-MediaBuildSucceeded $logs
        # The official packager removes an existing output directory. Never let it overwrite an SDK.
        if (Test-Path -LiteralPath $sdk) { throw "SDK already exists and was preserved: $sdk" }
        Invoke-MediaCommand $python @('-u', (Join-Path $cef 'tools/make_distrib.py'),
            "--output-dir=$(Join-Path $root 'sdk')", '--distrib-subdir-suffix=media',
            '--ninja-build', '--x64-build', '--minimal', '--no-symbols', '--no-docs', '--no-archive') $cef
        Assert-MediaSdk $sdk $pin.version
        Set-Content -LiteralPath (Join-Path $sdk '.gamemate-version') -Value $pin.version -NoNewline
        [ordered]@{ CefVersion = $pin.version; CefCommit = $cefCommit; ChromiumCommit = $chromiumCommit
            GnArguments = $gn; PackagedAt = [DateTime]::UtcNow.ToString('o'); PlaybackValidation = 'Pending' } |
            ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $sdk '.gamemate-media-build.json')
        $state.SdkRoot = $sdk
        Write-Output "SDK ready for CEF_ROOT: $sdk"
    }
    $state.Status = 'Succeeded'
    Write-Output "CEF media $Stage completed. Playback verification is a separate step."
} catch {
    $state.Status = 'Failed'
    $state.Error = $_.Exception.Message
    throw
} finally {
    Restore-MediaEnvironment $previous
    if ($state.Status -eq 'Running') { $state.Status = 'Interrupted' }
    $state.FinishedAt = [DateTime]::UtcNow.ToString('o')
    if ($Stage -eq 'Build') { $state.RequiredOutputs = Get-MediaOutputs $build }
    $state | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $stateFile
}
