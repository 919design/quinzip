param([Parameter(Mandatory)][string]$BuildDirectory)

$ErrorActionPreference = 'Stop'
$cache = Join-Path $BuildDirectory 'preview-deps'
$preview = Join-Path $BuildDirectory 'QuinZip\Preview'
New-Item -ItemType Directory -Path $cache,$preview -Force | Out-Null
Add-Type -AssemblyName System.IO.Compression.FileSystem

function Get-PreviewSha256([string]$Path) {
    $file = [IO.File]::OpenRead($Path)
    $sha = [Security.Cryptography.SHA256]::Create()
    try { return [BitConverter]::ToString($sha.ComputeHash($file)).Replace('-', '') }
    finally { $sha.Dispose(); $file.Dispose() }
}

function Get-PreviewRelease($Name, $Hash, $RequiredFile) {
    $archive = Join-Path $cache "$Name.zip"
    if (!(Test-Path -LiteralPath $archive)) {
        $download = Join-Path $cache "$Name.download"
        try {
            $client = New-Object Net.WebClient
            try { $client.DownloadFile("https://www.scintilla.org/$Name.zip", $download) }
            finally { $client.Dispose() }
            if ((Get-PreviewSha256 $download) -ine $Hash) { throw "Release checksum mismatch for $Name." }
            Move-Item -LiteralPath $download -Destination $archive
        } finally {
            if (Test-Path -LiteralPath $download) { Remove-Item -LiteralPath $download }
        }
    }
    if ((Get-PreviewSha256 $archive) -ine $Hash) { throw "Cached release checksum mismatch for $Name." }
    $target = Join-Path $cache $Name
    if (!(Test-Path -LiteralPath (Join-Path $target $RequiredFile))) {
        $extracting = Join-Path $cache ($Name + '.' + [guid]::NewGuid())
        [IO.Compression.ZipFile]::ExtractToDirectory($archive, $extracting)
        if (!(Test-Path -LiteralPath (Join-Path $extracting $RequiredFile))) { throw "Incomplete release for $Name." }
        if (Test-Path -LiteralPath $target) {
            $previous = Join-Path $cache ($Name + '.incomplete.' + [guid]::NewGuid())
            [IO.Directory]::Move($target, $previous)
        }
        [IO.Directory]::Move($extracting, $target)
    }
    return $target
}

$null = Get-PreviewRelease 'scintilla570' '3C295E5D84694B35E5CB7094B78FAD617FCC0287390935E381EC2B66D09BB32E' 'scintilla\include\Scintilla.h'
$runtime = Get-PreviewRelease 'wscite570' '2A3913B267D1B243715751FA25231BF0DC0CEE023823D12311358E08349133F9' 'wscite\Scintilla.dll'
$scite = Join-Path $runtime 'wscite'
foreach ($file in 'Scintilla.dll','Lexilla.dll','License.txt') {
    Copy-Item -LiteralPath (Join-Path $scite $file) -Destination $preview -Force
}
$properties = Join-Path $preview 'Languages'
New-Item -ItemType Directory -Path $properties -Force | Out-Null
Get-ChildItem -LiteralPath $scite -Filter '*.properties' -File |
    Copy-Item -Destination $properties -Force
