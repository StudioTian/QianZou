param([switch]$FreshConfigure, [ValidateSet('x64','arm64')][string]$Arch = 'x64')

$ErrorActionPreference = 'Stop'
$installer = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer"
$component = if ($Arch -eq 'arm64') { 'Microsoft.VisualStudio.Component.VC.Tools.ARM64' } else { 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64' }
$vs = & (Join-Path $installer 'vswhere.exe') -latest -products '*' -requires $component -property installationPath
if (!$vs) { throw 'Visual Studio C++ tools not found.' }
$vcvars = Join-Path $vs 'Common7\Tools\VsDevCmd.bat'
if (-not (Test-Path -LiteralPath $vcvars)) { throw "Missing MSVC environment script: $vcvars" }
Push-Location -LiteralPath $PSScriptRoot
$originalPath = $env:Path
$originalVsLang = $env:VSLANG
try {
    $buildDir = if ($Arch -eq 'arm64') { 'build/windows-arm64' } else { 'build' }
    $hostArch = if ([Runtime.InteropServices.RuntimeInformation]::OSArchitecture -eq 'Arm64') { 'arm64' } else { 'x64' }
    $cacheFile = Join-Path $PSScriptRoot "$buildDir/CMakeCache.txt"
    if ($FreshConfigure -and (Test-Path -LiteralPath $cacheFile -PathType Leaf)) {
        Remove-Item -LiteralPath $cacheFile
    }
    $env:VSLANG = '1033'
    $env:Path = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer;$env:Path"
    & cmd.exe /d /c "call `"$vcvars`" -arch=$Arch -host_arch=$hostArch && cmake --preset windows-$Arch && cmake --build $buildDir --target QianZou qianzou_tests qianzou_snapshot qianzou_stress qianzou_bench --parallel 4"
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
} finally {
    $env:Path = $originalPath
    $env:VSLANG = $originalVsLang
    Pop-Location
}
