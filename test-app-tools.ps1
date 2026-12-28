param([string]$AppDirectory = "$PSScriptRoot\build\QuinZip")

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
$automation = [Windows.Automation.AutomationElement]
$descendants = [Windows.Automation.TreeScope]::Descendants
$buildRoot = (Resolve-Path -LiteralPath "$PSScriptRoot\build").ProviderPath
$exe = (Resolve-Path -LiteralPath (Join-Path $AppDirectory 'QuinZip.exe')).ProviderPath
$cli = Join-Path $AppDirectory 'QuinZipCLI.exe'
$fixture = New-Item -ItemType Directory -Path (Join-Path $buildRoot ('modern-tools-' + [guid]::NewGuid()))

function Wait-QuinZipItem([string]$Value, [switch]$ByName, [switch]$Popup) {
    $property = if ($ByName) { $automation::NameProperty } else { $automation::AutomationIdProperty }
    $condition = [Windows.Automation.PropertyCondition]::new($property, $Value)
    if ($Popup) {
        $owner = [Windows.Automation.PropertyCondition]::new($automation::ProcessIdProperty, [int]$app.Id)
        $condition = [Windows.Automation.AndCondition]::new([Windows.Automation.Condition[]]@($condition, $owner))
    }
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        $app.Refresh()
        if ($app.HasExited) { throw "QuinZip exited with code $($app.ExitCode)." }
        $handle = $app.MainWindowHandle
        if ($handle -ne [IntPtr]::Zero) {
            $window = if ($Popup) { $automation::RootElement } else { $automation::FromHandle($handle) }
            $item = $window.FindFirst($descendants, $condition)
            if ($item -and !$item.Current.IsOffscreen -and $item.Current.IsEnabled) { return $item }
        }
        Start-Sleep -Milliseconds 125
    } while ($timer.Elapsed.TotalSeconds -lt 12)
    throw "Timed out waiting for $Value."
}

function Invoke-QuinZipItem($Item) {
    $pattern = $null
    if ($Item.TryGetCurrentPattern([Windows.Automation.InvokePattern]::Pattern, [ref]$pattern)) { $pattern.Invoke() }
    elseif ($Item.TryGetCurrentPattern([Windows.Automation.TogglePattern]::Pattern, [ref]$pattern)) { $pattern.Toggle() }
    else { $Item.GetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern).Expand() }
}

function Invoke-QuinZipMenu([string]$Title, [string[]]$Groups = @()) {
    Invoke-QuinZipItem (Wait-QuinZipItem 'More')
    foreach ($group in $Groups) { Invoke-QuinZipItem (Wait-QuinZipItem $group -ByName -Popup) }
    Invoke-QuinZipItem (Wait-QuinZipItem $Title -ByName -Popup)
}

function Select-QuinZipItem([string]$Name) {
    (Wait-QuinZipItem $Name -ByName).GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Select()
}

function Complete-QuinZipText([string]$Value) {
    (Wait-QuinZipItem 'FileCommandText').GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).SetValue($Value)
    Invoke-QuinZipItem (Wait-QuinZipItem 'PrimaryButton')
}

$archive = Join-Path $fixture.FullName 'fixture.container'
$app = $null
try {
    $inputFile = Join-Path $fixture.FullName 'original.txt'
    $nested = (New-Item -ItemType Directory -Path (Join-Path $fixture.FullName 'nested')).FullName
    Set-Content -LiteralPath (Join-Path $nested 'child.txt') -Value 'Flat listing fixture'
    Set-Content -LiteralPath $inputFile -Value 'QuinZip archive tools test'
    $expected = (Get-FileHash -LiteralPath $inputFile).Hash
    & $cli a -tzip -sae -- $archive $inputFile $nested | Out-Null
    if ($LASTEXITCODE) { throw 'Could not create the fixture.' }
    $app = Start-Process -FilePath $exe -ArgumentList ('"' + $archive + '"') -PassThru
    Select-QuinZipItem 'original.txt'
    Write-Output 'Testing Rename (F2)'
    Invoke-QuinZipMenu 'Rename (F2)'
    Complete-QuinZipText 'renamed.txt'
    Select-QuinZipItem 'renamed.txt'

    Write-Output 'Testing Edit ZIP entry comment'
    Invoke-QuinZipMenu 'Edit ZIP entry comment' @('File tools')
    Complete-QuinZipText 'QuinZip comment fixture'
    $null = Wait-QuinZipItem 'ZIP entry comment completed' -ByName
    Invoke-QuinZipItem (Wait-QuinZipItem 'CloseButton')
    Start-Sleep -Milliseconds 350
    $listing = (& $cli l -slt -- $archive) -join [Environment]::NewLine
    if ($listing -notmatch 'Comment = QuinZip comment fixture') { throw 'The ZIP comment was not written.' }
    & $cli x "-o$($fixture.FullName)\extracted" -y -- $archive | Out-Null
    if ($LASTEXITCODE -or (Get-FileHash -LiteralPath "$($fixture.FullName)\extracted\renamed.txt").Hash -ne $expected) {
        throw 'Rename and comment editing changed the file contents.'
    }

    Write-Output 'Testing Create folder (F7)'
    Invoke-QuinZipMenu 'Create folder (F7)' @('File tools')
    Complete-QuinZipText 'empty folder'
    $null = Wait-QuinZipItem 'empty folder' -ByName
    Write-Output 'Testing Create file'
    Invoke-QuinZipMenu 'Create file' @('File tools')
    Complete-QuinZipText 'empty.txt'
    $null = Wait-QuinZipItem 'empty.txt' -ByName

    Select-QuinZipItem 'renamed.txt'
    Write-Output 'Testing SHA256'
    Invoke-QuinZipMenu 'SHA256' @('File tools', 'Checksums')
    $null = Wait-QuinZipItem 'Checksum completed' -ByName
    Invoke-QuinZipItem (Wait-QuinZipItem 'CloseButton')
    Start-Sleep -Milliseconds 350
    Select-QuinZipItem 'renamed.txt'
    Write-Output 'Testing Delete…'
    Invoke-QuinZipMenu 'Delete…'
    Invoke-QuinZipItem (Wait-QuinZipItem 'PrimaryButton')
    $null = Wait-QuinZipItem 'Delete entries completed' -ByName
    $listing = (& $cli l -slt -- $archive) -join [Environment]::NewLine
    if ($listing -match 'Path = renamed.txt' -or $listing -notmatch 'Path = empty folder' -or $listing -notmatch 'Path = empty.txt') {
        throw 'Archive create and delete yielded unexpected contents.'
    }
    Write-Output 'QuinZip opened a renamed ZIP, renamed an entry, changed its comment, created a file and folder, calculated a checksum, and deleted the entry.'
    Invoke-QuinZipMenu 'Flat view' @('View')
    $null = Wait-QuinZipItem 'child.txt' -ByName
    foreach ($layout in 'Large icons','Small icons','List','Details') {
        Invoke-QuinZipMenu $layout @('View')
        $null = Wait-QuinZipItem 'child.txt' -ByName
    }
    Write-Output 'Flat browsing displayed nested entries in all four list layouts.'
} finally {
    if ($app -and !$app.HasExited -and (!$app.CloseMainWindow() -or !$app.WaitForExit(2500))) {
        $app.Kill()
        $app.WaitForExit()
    }
    $resolved = (Resolve-Path -LiteralPath $fixture.FullName).ProviderPath
    if ($resolved -eq $fixture.FullName -and (Split-Path -LiteralPath $resolved) -eq $buildRoot) {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}


