param([switch]$SkipBuild, [ValidateSet('x64','arm64')][string]$Arch = 'x64', [switch]$RequireInstaller)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if (-not $SkipBuild) {
    & (Join-Path $PSScriptRoot 'build.ps1') -FreshConfigure -Arch $Arch
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

$bin = if ($Arch -eq 'arm64') { Join-Path $PSScriptRoot 'build/windows-arm64' } else { Join-Path $PSScriptRoot 'build' }
$version = (Get-Content -Raw -LiteralPath (Join-Path $bin 'qianzou-version.txt')).Trim()
$prefix = "QianZou-$version-windows-$Arch"
$name = "$prefix-portable"
$dist = Join-Path $PSScriptRoot 'dist'
$releaseFolder = Join-Path $dist $name
$archive = Join-Path $dist "$name.zip"
$executables = @('QianZou.exe', 'qianzou_pluginhost.exe', 'qianzou_pluginscan.exe')
$members = $executables + @('README.md', 'NOTICES.txt', 'LICENSE')

# Use dumpbin from the exact toolset selected by vcvars64 for this build.
$cache = Join-Path $bin 'CMakeCache.txt'
$linker = Select-String -LiteralPath $cache -Pattern '^CMAKE_LINKER:FILEPATH=(.+)$'
if (!$linker) { throw "Cannot locate the configured MSVC linker in $cache." }
$dumpbin = Join-Path (Split-Path -Parent $linker.Matches[0].Groups[1].Value) 'dumpbin.exe'
if (-not (Test-Path -LiteralPath $dumpbin -PathType Leaf)) { throw "Missing dependency checker: $dumpbin" }


if (Test-Path -LiteralPath $releaseFolder) {
    foreach ($existing in Get-ChildItem -Force -LiteralPath $releaseFolder) {
        if ($existing.PSIsContainer -or $members -notcontains $existing.Name) {
            throw "Unexpected file in the package output folder: $($existing.FullName)"
        }
    }
}
$staging = Join-Path $PSScriptRoot ('build\package-' + [guid]::NewGuid().ToString('N'))
$bundle = Join-Path $staging $name
$pendingZip = Join-Path $staging "$name.zip"
[IO.Directory]::CreateDirectory($bundle) | Out-Null
try {
    foreach ($exe in $executables) {
        Copy-Item -LiteralPath (Join-Path $bin $exe) -Destination $bundle
    }
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'README.md') -Destination $bundle
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'LICENSE') -Destination $bundle
    Copy-Item -LiteralPath (Join-Path $bin 'NOTICES.txt') -Destination $bundle
    if ((Get-Item -LiteralPath (Join-Path $bundle 'QianZou.exe')).VersionInfo.ProductVersion -ne $version) {
        throw "Executable ProductVersion does not match $version."
    }
    Compress-Archive -LiteralPath $bundle -DestinationPath $pendingZip -CompressionLevel Optimal
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead($pendingZip)
    try {
        $remaining = [Collections.Generic.HashSet[string]]::new([string[]]$members, [StringComparer]::Ordinal)
        foreach ($entry in $zip.Entries) {
            $entryPath = $entry.FullName.Replace('\', '/')
            if ($entryPath -cne "$name/$($entry.Name)" -or !$remaining.Remove($entry.Name)) {
                throw "Unexpected or duplicate ZIP entry: $entryPath"
            }
            $file = Get-Item -LiteralPath (Join-Path $bundle $entry.Name)
            if ($file.Length -le 0 -or $file.Length -ne $entry.Length) { throw "Size mismatch: $entryPath" }
            $stream = $entry.Open()
            try { $packedHash = (Get-FileHash -InputStream $stream -Algorithm SHA256).Hash }
            finally { $stream.Dispose() }
            if ($packedHash -ne (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash) {
                throw "ZIP content mismatch: $entryPath"
            }
        }
        if ($remaining.Count) { throw "Missing ZIP entries: $($remaining -join ', ')" }
    } finally {
        $zip.Dispose()
    }

    foreach ($exe in $executables) {
        $machine = if ($Arch -eq 'arm64') { 'AA64' } else { '8664' }
        $headers = & $dumpbin /nologo /headers (Join-Path $bundle $exe)
        if ($LASTEXITCODE -ne 0 -or !($headers -match "^\s*$machine machine")) { throw "$exe is not $Arch." }
        $report = & $dumpbin /nologo /dependents (Join-Path $bundle $exe)
        if ($LASTEXITCODE -ne 0) { throw "dumpbin failed for $exe (exit $LASTEXITCODE)." }
        $imports = @($report | ForEach-Object { if ($_ -match '^\s+(\S+\.dll)\s*$') { $Matches[1] } })
        if (!$imports.Count) { throw "No DLL imports found in the dumpbin report for $exe." }
        Write-Host "$exe imports $($imports -join ', ')"
        $forbidden = @($imports -match '^(MSVCP140.*|VCRUNTIME140.*|api-ms-win-crt-.*)\.dll$')
        if ($forbidden.Count) { throw "$exe imports a dynamic MSVC runtime: $($forbidden -join ', ')" }
    }

    [IO.Directory]::CreateDirectory($releaseFolder) | Out-Null
    foreach ($member in $members) {
        Copy-Item -LiteralPath (Join-Path $bundle $member) -Destination $releaseFolder -Force
    }
    Move-Item -LiteralPath $pendingZip -Destination $archive -Force
} finally {
    foreach ($member in $members) { [IO.File]::Delete((Join-Path $bundle $member)) }
    [IO.File]::Delete($pendingZip)
    [IO.Directory]::Delete($bundle)
    [IO.Directory]::Delete($staging)
}

$size = (Get-ChildItem -File -LiteralPath $releaseFolder | Measure-Object -Property Length -Sum).Sum
Write-Host "Package folder: $releaseFolder ($size bytes)"
Write-Host "Package ZIP: $archive ($((Get-Item -LiteralPath $archive).Length) bytes)"

$iscc = (Get-Command ISCC.exe -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -First 1)
if (!$iscc) {
    $iscc = @("${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe",
              "$env:ProgramFiles\Inno Setup 6\ISCC.exe") | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
}
if ($iscc) {
    & $iscc /Qp "/DVersion=$version" "/DArch=$Arch" "/DSource=$releaseFolder" "/DOutput=$dist" (Join-Path $PSScriptRoot 'packaging/windows/QianZou.iss')
    if ($LASTEXITCODE -ne 0) { throw "Inno Setup failed (exit $LASTEXITCODE)." }
    $setup = Get-Item -LiteralPath (Join-Path $dist "$prefix-setup.exe")
    Write-Host "Installer: $($setup.FullName) ($($setup.Length) bytes)"
} elseif ($RequireInstaller) {
    throw 'Inno Setup 6 is required to produce the installer.'
} else {
    Write-Host 'Inno Setup 6 was not found. Only the portable ZIP was built.'
}
