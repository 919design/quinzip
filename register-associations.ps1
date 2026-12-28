param(
    [string]$AppDirectory = (Join-Path $env:LOCALAPPDATA 'Programs\QuinZip'),
    [switch]$Remove
)

$ErrorActionPreference = 'Stop'
$exe = if (!$Remove) { (Resolve-Path -LiteralPath (Join-Path $AppDirectory 'QuinZip.exe')).ProviderPath }
$registry = [Microsoft.Win32.Registry]::CurrentUser
$classes = 'Software\Classes'
$capabilities = 'Software\QuinZip\Capabilities'
$legacyName = 'QuinZip Modern'
$legacyProduct = 'QuinZipModern'
$application = 'Applications\QuinZip.exe'
$legacyApplication = "Applications\$legacyProduct.exe"
$command = '"{0}" "%1"' -f $exe
$icon = '"{0}",0' -f $exe
$extensions = [ordered]@{
    '.7z' = '7-Zip archive'
    '.zip' = 'ZIP archive'
    '.zipx' = 'ZIPX archive'
    '.rar' = 'RAR archive'
    '.tar' = 'TAR archive'
    '.gz' = 'Gzip archive'
    '.gzip' = 'Gzip archive'
    '.tgz' = 'Compressed TAR archive'
    '.bz2' = 'Bzip2 archive'
    '.bzip2' = 'Bzip2 archive'
    '.tbz' = 'Compressed TAR archive'
    '.tbz2' = 'Compressed TAR archive'
    '.xz' = 'XZ archive'
    '.txz' = 'Compressed TAR archive'
    '.zst' = 'Zstandard archive'
    '.tzst' = 'Compressed TAR archive'
    '.cab' = 'Cabinet archive'
    '.arj' = 'ARJ archive'
    '.cpio' = 'CPIO archive'
    '.lha' = 'LHA archive'
    '.lzh' = 'LZH archive'
    '.lzma' = 'LZMA archive'
    '.taz' = 'Compressed TAR archive'
}

if ($Remove) {
    foreach ($extension in $extensions.Keys) {
        foreach ($id in "QuinZip$extension", "$legacyProduct$extension") {
            $registry.DeleteSubKeyTree("$classes\$id", $false)
            $openWith = $registry.OpenSubKey("$classes\$extension\OpenWithProgids", $true)
            if ($openWith) {
                try { $openWith.DeleteValue($id, $false) }
                finally { $openWith.Dispose() }
            }
        }
    }
    foreach ($key in "$classes\$application", "$classes\$legacyApplication", $capabilities) {
        $registry.DeleteSubKeyTree($key, $false)
    }
    $registered = $registry.OpenSubKey('Software\RegisteredApplications', $true)
    if ($registered) {
        try { $registered.DeleteValue('QuinZip', $false) }
        finally { $registered.Dispose() }
    }
    Write-Output 'Removed the QuinZip file type registration.'
    return
}

function Set-QuinZipValue($Path, $Name, $Value, $Kind = 'String') {
    $key = $registry.CreateSubKey($Path)
    try { $key.SetValue($Name, $Value, [Microsoft.Win32.RegistryValueKind]$Kind) }
    finally { $key.Dispose() }
}

Set-QuinZipValue $capabilities 'ApplicationName' 'QuinZip'
Set-QuinZipValue $capabilities 'ApplicationDescription' 'Browse, create, and extract archives.'
Set-QuinZipValue $capabilities 'ApplicationIcon' $icon
Set-QuinZipValue "$classes\$application" 'FriendlyAppName' 'QuinZip'
Set-QuinZipValue "$classes\$application\DefaultIcon" '' $icon
Set-QuinZipValue "$classes\$application\shell\open\command" '' $command

# The previous application class and ProgIDs can be the user's protected Windows defaults.
$oldApplication = $registry.OpenSubKey("$classes\$legacyApplication")
if ($oldApplication) {
    $oldApplication.Dispose()
    Set-QuinZipValue "$classes\$legacyApplication" 'FriendlyAppName' 'QuinZip'
    Set-QuinZipValue "$classes\$legacyApplication\DefaultIcon" '' $icon
    Set-QuinZipValue "$classes\$legacyApplication\shell\open\command" '' $command
    $registry.DeleteSubKeyTree("$classes\$legacyApplication\SupportedTypes", $false)
}

foreach ($extension in $extensions.Keys) {
    $previousId = "$legacyProduct$extension"
    $previousClass = $registry.OpenSubKey("$classes\$previousId")
    $id = "QuinZip$extension"
    if ($previousClass) {
        $previousClass.Dispose()
        $id = $previousId
    }
    Set-QuinZipValue "$classes\$id" '' $extensions[$extension]
    Set-QuinZipValue "$classes\$id\DefaultIcon" '' $icon
    Set-QuinZipValue "$classes\$id\shell\open\command" '' $command
    Set-QuinZipValue "$classes\$extension\OpenWithProgids" $id ([byte[]]::new(0)) None
    Set-QuinZipValue "$classes\$application\SupportedTypes" $extension ''
    Set-QuinZipValue "$capabilities\FileAssociations" $extension $id
}

Set-QuinZipValue 'Software\RegisteredApplications' 'QuinZip' $capabilities
$registered = $registry.OpenSubKey('Software\RegisteredApplications', $true)
try { $registered.DeleteValue($legacyName, $false) }
finally { $registered.Dispose() }

$previousSettings = $registry.OpenSubKey('Software\QuinZip\Modern')
if ($previousSettings) {
    try {
        $settings = $registry.CreateSubKey('Software\QuinZip\Preferences')
        try {
            $current = @($settings.GetValueNames())
            foreach ($name in $previousSettings.GetValueNames()) {
                if ($name -in $current) { continue }
                $value = $previousSettings.GetValue($name, $null,
                    [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
                $settings.SetValue($name, $value, $previousSettings.GetValueKind($name))
            }
        } finally { $settings.Dispose() }
    } finally { $previousSettings.Dispose() }
    $registry.DeleteSubKeyTree('Software\QuinZip\Modern', $false)
}

$programs = [Environment]::GetFolderPath('Programs')
$shell = New-Object -ComObject WScript.Shell
$link = $shell.CreateShortcut((Join-Path $programs 'QuinZip.lnk'))
$link.TargetPath = $exe
$link.WorkingDirectory = Split-Path -LiteralPath $exe
$link.Save()
$oldLink = Join-Path $programs "$legacyName.lnk"
if (Test-Path -LiteralPath $oldLink) {
    $oldTarget = Join-Path $link.WorkingDirectory "$legacyProduct.exe"
    $oldShortcut = $shell.CreateShortcut($oldLink)
    if ($oldShortcut.TargetPath -ieq $oldTarget -or $oldShortcut.TargetPath -ieq $exe) {
        Remove-Item -LiteralPath $oldLink
    }
}

Add-Type -Name AssociationNotify -Namespace QuinZip -MemberDefinition '
[System.Runtime.InteropServices.DllImport("shell32.dll")]
public static extern void SHChangeNotify(int eventId, uint flags, IntPtr one, IntPtr two);
'
[QuinZip.AssociationNotify]::SHChangeNotify(0x08000000, 0, [IntPtr]::Zero, [IntPtr]::Zero)
Write-Output 'Registered QuinZip and retained existing Windows default choices.'
