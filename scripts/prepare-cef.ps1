#Requires -Version 7.0
param([switch]$Standard)
$ErrorActionPreference = 'Stop'
$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$dependencyRoot = Join-Path $projectRoot '.deps'
$pin = Get-Content -LiteralPath (Join-Path $projectRoot 'cmake/cef-version.json') -Raw | ConvertFrom-Json
function Assert-MediaManifest($Manifest, [string]$Version) {
    if ($Manifest.CefVersion -ne $Version -or $Manifest.GnArguments.proprietary_codecs -ne 'true' -or
        ([string]$Manifest.GnArguments.ffmpeg_branding).Trim('"') -ne 'Chrome') {
        throw 'CEF media SDK version or H.264/AAC configuration does not match this project.'
    }
}
function Assert-PreparedMediaSdk([string]$Directory, [string]$Version) {
    foreach ($file in @('.gamemate-version', '.gamemate-media-build.json', 'include/cef_version.h',
        'cmake/FindCEF.cmake', 'libcef_dll/CMakeLists.txt', 'Release/libcef.dll', 'Release/libcef.lib',
        'Release/bootstrap.exe', 'Release/bootstrapc.exe', 'Resources/icudtl.dat', 'Resources/resources.pak', 'CREDITS.html', 'LICENSE.txt')) {
        $path = Join-Path $Directory $file
        if (-not (Test-Path -LiteralPath $path -PathType Leaf) -or (Get-Item -LiteralPath $path).Length -eq 0) { throw "Incomplete media SDK; existing files were preserved: $path" }
    }
    if ((Get-Content -LiteralPath (Join-Path $Directory '.gamemate-version') -Raw).Trim() -ne $Version) { throw 'Prepared media SDK version does not match the project pin.' }
    Assert-MediaManifest (Get-Content -LiteralPath (Join-Path $Directory '.gamemate-media-build.json') -Raw | ConvertFrom-Json) $Version
}
if (-not $Standard) {
    $cefRoot = Join-Path $dependencyRoot 'cef-media'
    if (Test-Path -LiteralPath $cefRoot) {
        Assert-PreparedMediaSdk $cefRoot $pin.version
        Write-Output "Media CEF $($pin.version) already prepared at $cefRoot"
        return
    }
    $archivePath = Join-Path $dependencyRoot $pin.mediaArchive
    if (-not (Test-Path -LiteralPath $archivePath -PathType Leaf)) {
        throw "Copy the complete media SDK archive to $archivePath, then rerun. The standard SDK will not be substituted. See docs/CEF-MEDIA-BUILD.md."
    }
    $zip = [IO.Compression.ZipFile]::OpenRead($archivePath)
    try {
        $entry = $zip.GetEntry('.gamemate-media-build.json')
        if (-not $entry) { throw 'The archive does not contain a media SDK manifest at its root.' }
        $reader = [IO.StreamReader]::new($entry.Open())
        try { Assert-MediaManifest ($reader.ReadToEnd() | ConvertFrom-Json) $pin.version } finally { $reader.Dispose() }
    } finally { $zip.Dispose() }
    [IO.Compression.ZipFile]::ExtractToDirectory($archivePath, $cefRoot)
    Assert-PreparedMediaSdk $cefRoot $pin.version
    Write-Output "Media CEF prepared at $cefRoot. The standard .deps/cef SDK was preserved."
    return
}
$cefRoot = Join-Path $dependencyRoot 'cef'
$marker = Join-Path $cefRoot '.gamemate-version'
if ((Test-Path -LiteralPath $marker) -and
    ((Get-Content -LiteralPath $marker -Raw).Trim() -eq $pin.version) -and
    (Test-Path -LiteralPath (Join-Path $cefRoot 'Release/libcef.dll'))) {
    Write-Output "CEF $($pin.version) already prepared."
    return
}
if (Test-Path -LiteralPath $cefRoot) {
    throw "Incomplete or different CEF found at $cefRoot. Move it aside before preparing the pinned distribution."
}
New-Item -ItemType Directory -Path $dependencyRoot -Force | Out-Null
$archivePath = Join-Path $dependencyRoot $pin.archive
if (-not (Test-Path -LiteralPath $archivePath)) {
    $partialPath = "$archivePath.$PID.partial"
    Write-Output "Downloading pinned CEF $($pin.version)..."
    & curl.exe --fail --location --silent --show-error --retry 3 --retry-all-errors --connect-timeout 30 --max-time 600 --http1.1 --tlsv1.2 --tls-max 1.2 --output $partialPath ($pin.source + $pin.archive)
    $downloadExit = $LASTEXITCODE
    if ($downloadExit -ne 0) { throw "CEF download failed ($downloadExit)." }
    Move-Item -LiteralPath $partialPath -Destination $archivePath
}
$actualHash = (Get-FileHash -LiteralPath $archivePath -Algorithm SHA1).Hash.ToLowerInvariant()
if ($actualHash -ne $pin.sha1) { throw "CEF archive checksum mismatch: $archivePath" }
New-Item -ItemType Directory -Path $cefRoot | Out-Null
Write-Output 'Extracting CEF...'
& tar -xjf $archivePath -C $cefRoot --strip-components 1
$extractExit = $LASTEXITCODE
if ($extractExit -ne 0) { throw "CEF extraction failed ($extractExit)." }
Set-Content -LiteralPath $marker -Value $pin.version -NoNewline
Write-Output "CEF prepared at $cefRoot"
