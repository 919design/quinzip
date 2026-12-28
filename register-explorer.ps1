param(
    [string]$AppDirectory,
    [switch]$Remove,
    [switch]$PreserveActions,
    [string]$Actions = 'extract-here,extract-folder,test,zip,7z'
)

$ErrorActionPreference = 'Stop'
$classes = 'Software\Classes'
$menu = 'AllFilesystemObjects\shell\QuinZip'
$previousMenu = 'AllFilesystemObjects\shell\QuinZipModern'
$commands = @(
    @{ Key = '01ExtractHere';   Title = 'Extract here';            Id = '01'; Action = 'extract-here'; Archive = $true }
    @{ Key = '02ExtractFolder'; Title = 'Extract to named folder'; Id = '02'; Action = 'extract-folder'; Archive = $true }
    @{ Key = '03Test';          Title = 'Test archive';            Id = '03'; Action = 'test'; Archive = $true }
    @{ Key = '04Zip';           Title = 'Create ZIP archive...';   Id = '04'; Action = 'zip' }
    @{ Key = '05SevenZip';      Title = 'Create 7z archive...';    Id = '05'; Action = '7z' }
)
$enabled = if ($PreserveActions) {
    $existing = if (Test-Path -LiteralPath "HKCU:\$classes\$menu") { $menu } else { $previousMenu }
    @($commands | Where-Object { Test-Path -LiteralPath "HKCU:\$classes\$existing\shell\$($_.Key)\command" } |
        ForEach-Object { $_.Action })
} else { @($Actions -split ',' | Where-Object { $_ }) }
$enabled = @($enabled | Where-Object { $_ })
$commands | ForEach-Object { if ($enabled -contains $_.Action) { $_.Enabled = $true } }
$unexpected = $enabled | Where-Object { $_ -notin $commands.Action }
if ($unexpected) { throw "Unknown QuinZip Explorer action $unexpected." }

function Set-QuinZipClassValue([string]$SubKey, [string]$Name, [string]$Value) {
    $key = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey("$classes\$SubKey")
    try { $key.SetValue($Name, $Value, [Microsoft.Win32.RegistryValueKind]::String) }
    finally { $key.Dispose() }
}

if ($Remove -or !$enabled.Count) {
    $registry = [Microsoft.Win32.Registry]::CurrentUser
    $registry.DeleteSubKeyTree("$classes\$menu", $false)
    foreach ($command in $commands) {
        $registry.DeleteSubKeyTree("$classes\CLSID\{c11aa270-d853-4820-bd22-4137cea516$($command.Id)}", $false)
    }
} else {
    if (!$AppDirectory) {
        $AppDirectory = if (Test-Path -LiteralPath "$PSScriptRoot\QuinZip.exe") {
            $PSScriptRoot
        } else {
            Join-Path $env:LOCALAPPDATA 'Programs\QuinZip'
        }
    }
    $exe = (Resolve-Path -LiteralPath (Join-Path $AppDirectory 'QuinZip.exe')).ProviderPath
    $quotedExe = '"{0}"' -f $exe
    $extensions = '.7z','.zip','.zipx','.rar','.tar','.gz','.gzip','.tgz','.bz2',
        '.bzip2','.tbz','.tbz2','.xz','.txz','.zst','.tzst','.cab','.arj','.cpio',
        '.lha','.lzh','.lzma','.taz','.iso','.wim','.001'
    $archiveFilter = ($extensions | ForEach-Object { 'System.FileExtension:="{0}"' -f $_ }) -join ' OR '
    foreach ($command in $commands) {
        $clsid = "{c11aa270-d853-4820-bd22-4137cea516$($command.Id)}"
        $verb = "$menu\shell\$($command.Key)"
        if (!$command.Enabled) {
            [Microsoft.Win32.Registry]::CurrentUser.DeleteSubKeyTree("$classes\$verb", $false)
            [Microsoft.Win32.Registry]::CurrentUser.DeleteSubKeyTree("$classes\CLSID\$clsid", $false)
            continue
        }
        Set-QuinZipClassValue "CLSID\$clsid\LocalServer32" '' $quotedExe
        Set-QuinZipClassValue "CLSID\$clsid\LocalServer32" 'ServerExecutable' $exe
        Set-QuinZipClassValue $verb 'MUIVerb' $command.Title
        Set-QuinZipClassValue $verb 'MultiSelectModel' 'Player'
        if ($command.Archive) { Set-QuinZipClassValue $verb 'AppliesTo' $archiveFilter }
        Set-QuinZipClassValue "$verb\command" '' ('{0} --explorer {1} "%1"' -f $quotedExe, $command.Action)
        Set-QuinZipClassValue "$verb\command" 'DelegateExecute' $clsid
    }
    Set-QuinZipClassValue $menu 'MUIVerb' 'QuinZip'
    Set-QuinZipClassValue $menu 'Icon' "$quotedExe,0"
    Set-QuinZipClassValue $menu 'MultiSelectModel' 'Player'
    Set-QuinZipClassValue $menu 'SubCommands' ''
}
[Microsoft.Win32.Registry]::CurrentUser.DeleteSubKeyTree("$classes\$previousMenu", $false)

Add-Type -Name QuinZipShellNotify -Namespace QuinZip -MemberDefinition @'
[System.Runtime.InteropServices.DllImport("shell32.dll")]
public static extern void SHChangeNotify(int eventId, uint flags, IntPtr one, IntPtr two);
'@
[QuinZip.QuinZipShellNotify]::SHChangeNotify(0x08000000, 0, [IntPtr]::Zero, [IntPtr]::Zero)
