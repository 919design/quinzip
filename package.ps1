# Builds the portable ZIP and the installer into build\release. Run build.cmd first.
param([string]$Version = '1.0.0')

$ErrorActionPreference = 'Stop'
$source = Join-Path $PSScriptRoot 'build\QuinZip'
$release = Join-Path $PSScriptRoot 'build\release'
if (!(Test-Path -LiteralPath (Join-Path $source 'QuinZip.exe'))) { throw 'Run build.cmd first.' }

$compiler = "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe", "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe" |
    Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if (!$compiler) { throw 'Install Inno Setup 6 (winget install JRSoftware.InnoSetup).' }

New-Item -ItemType Directory -Path $release -Force | Out-Null
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = Join-Path $release "QuinZip-$Version-x64-portable.zip"
if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip }
# Keep a top-level QuinZip folder so extracting never scatters files.
[IO.Compression.ZipFile]::CreateFromDirectory($source, $zip, 'Optimal', $true)

& $compiler /Qp "/DAppVersion=$Version" "/DSourceDir=$source" (Join-Path $PSScriptRoot 'installer\QuinZip.iss')
if ($LASTEXITCODE) { throw "Inno Setup failed with exit code $LASTEXITCODE." }
Get-ChildItem -LiteralPath $release -File | Select-Object Name, Length
