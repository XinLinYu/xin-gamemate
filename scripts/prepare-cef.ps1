#Requires -Version 7.0
$ErrorActionPreference = 'Stop'
$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$dependencyRoot = Join-Path $projectRoot '.deps'
$cefRoot = Join-Path $dependencyRoot 'cef'
$pin = Get-Content -LiteralPath (Join-Path $projectRoot 'cmake/cef-version.json') -Raw | ConvertFrom-Json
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
