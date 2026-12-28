# Run after build-engine.cmd from a Windows PowerShell or PowerShell 7 session.
$ErrorActionPreference = 'Stop'
$bin = Join-Path $PSScriptRoot 'build\QuinZipEngine'
$cli = Join-Path $bin 'QuinZipCLI.exe'

function Invoke-QuinZipCli {
    & $cli @args | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "QuinZipCLI failed with code $LASTEXITCODE" }
}

function Assert-QuinZipContents([string] $folder) {
    foreach ($name in $files) {
        $actual = Join-Path $folder $name
        if ((Get-FileHash -LiteralPath $name).Hash -ne (Get-FileHash -LiteralPath $actual).Hash) {
            throw "Contents changed in $actual"
        }
    }
}

foreach ($name in 'QuinZipCLI.exe', 'QuinZipEngine.exe', '7z.dll', '7z.sfx', '7zCon.sfx') {
    $binary = Get-Item -LiteralPath (Join-Path $bin $name)
    if ($binary.VersionInfo.ProductName -ne 'QuinZip') { throw "Unexpected product name in $name" }
}

$buildRoot = (Resolve-Path -LiteralPath "$PSScriptRoot\build").ProviderPath
$testDir = New-Item -ItemType Directory -Path (Join-Path $buildRoot ('smoke-' + [guid]::NewGuid()))
Push-Location -LiteralPath $testDir.FullName
try {
    New-Item -ItemType Directory -Path 'sample\sub folder' | Out-Null
    $files = 'sample\hello.txt', 'sample\sub folder\bytes.bin', 'sample\empty.txt'
    Set-Content -LiteralPath $files[0] -Value 'QuinZip round trip' -Encoding UTF8
    [IO.File]::WriteAllBytes((Join-Path $testDir.FullName $files[1]), [byte[]](0..255))
    New-Item -ItemType File -Path $files[2] | Out-Null

    foreach ($format in '7z', 'zip') {
        Invoke-QuinZipCli a "sample.$format" sample
        Invoke-QuinZipCli t "sample.$format"
        Invoke-QuinZipCli x "sample.$format" "-oout-$format" -y
        Assert-QuinZipContents "out-$format"
    }

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::ExtractToDirectory("$testDir\sample.zip", "$testDir\dotnet")
    Assert-QuinZipContents 'dotnet'
    Invoke-QuinZipCli a -sfx sample.exe sample
    Invoke-QuinZipCli t sample.exe
    Write-Host 'QuinZip checks passed.'
}
finally {
    Pop-Location
    $resolved = (Resolve-Path -LiteralPath $testDir.FullName).ProviderPath
    if ((Split-Path -LiteralPath $resolved) -eq $buildRoot -and $resolved -eq $testDir.FullName) {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
