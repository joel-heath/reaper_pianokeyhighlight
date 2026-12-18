param(
    [ValidateSet("Release", "Debug")]
    [string]$Configuration = "Release",
    [ValidateSet("x64", "Win32")]
    [string]$Platform = "x64"
)

$ErrorActionPreference = "Stop"

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vsPath = & $vswhere -latest -products * -property installationPath
$msbuild = Join-Path $vsPath "MSBuild\Current\Bin\MSBuild.exe"
$proj = Join-Path $PSScriptRoot "reaper_pianokeyhighlight\reaper_pianokeyhighlight.vcxproj"

& $msbuild $proj /p:Configuration=$Configuration /p:Platform=$Platform /m /nologo /v:minimal
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$cacheBase = if (Test-Path "D:\Cache") { "D:\Cache" } elseif (Test-Path "C:\Cache") { "C:\Cache" } else { Join-Path $env:LOCALAPPDATA "Cache" }
$dllPath = Join-Path $cacheBase "Builds\C++\reaper_pianokeyhighlight\reaper_pianokeyhighlight\out\$Platform\$Configuration\reaper_pianokeyhighlight.dll"
$destDir = Join-Path $env:APPDATA "REAPER\UserPlugins"
$destPath = Join-Path $destDir "reaper_pianokeyhighlight.dll"

if (!(Test-Path $dllPath)) { throw "Built DLL not found at $dllPath" }
Copy-Item -Path $dllPath -Destination $destPath -Force
Write-Host "Deployed $dllPath -> $destPath"
