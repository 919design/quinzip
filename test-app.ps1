param([string]$AppDirectory = "$PSScriptRoot\build\QuinZip")

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
$exe = (Resolve-Path -LiteralPath (Join-Path $AppDirectory 'QuinZip.exe')).ProviderPath
$buildRoot = (Resolve-Path -LiteralPath "$PSScriptRoot\build").ProviderPath

function Wait-QuinZipControl([string]$Value, [switch]$ByName) {
    $property = [Windows.Automation.AutomationElement]::AutomationIdProperty
    if ($ByName) { $property = [Windows.Automation.AutomationElement]::NameProperty }
    $condition = [Windows.Automation.PropertyCondition]::new($property, $Value)
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        Start-Sleep -Milliseconds 150
        $app.Refresh()
        if ($app.HasExited) { throw "QuinZip exited with code $($app.ExitCode)" }
        if ($app.MainWindowHandle -eq [IntPtr]::Zero) { continue }
        $window = [Windows.Automation.AutomationElement]::FromHandle($app.MainWindowHandle)
        $control = $window.FindFirst([Windows.Automation.TreeScope]::Descendants, $condition)
        if ($control -and $control.Current.IsEnabled) { return $control }
    } while ($timer.Elapsed.TotalSeconds -lt 20)
    throw "Timed out waiting for $Value"
}

function Invoke-QuinZipButton([string]$Id) {
    $button = Wait-QuinZipControl $Id
    $button.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
}

function Select-QuinZipFile([string]$Name) {
    $item = Wait-QuinZipControl $Name -ByName
    $item.GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Select()
}

function Wait-QuinZipExplorerFolder([string]$Path) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        foreach ($explorerWindow in $shell.Windows()) {
            try {
                if ($explorerWindow.Document.Folder.Self.Path -ieq $Path) { return $explorerWindow }
            } catch [System.Runtime.InteropServices.COMException] {
                # The shell can still be loading the folder.
            }
        }
        Start-Sleep -Milliseconds 150
    } while ($timer.Elapsed.TotalSeconds -lt 15)
    throw "File Explorer did not open $Path"
}

$testDir = New-Item -ItemType Directory -Path (Join-Path $buildRoot ('modern-smoke-' + [guid]::NewGuid()))
$app = $null
$explorerWindow = $null
try {
    $shell = New-Object -ComObject Shell.Application
    $existingExplorerHandles = @($shell.Windows() | ForEach-Object { $_.HWND })
    $inputPath = Join-Path $testDir.FullName 'QuinZip sample.txt'
    $outputFolder = Join-Path $testDir.FullName 'QuinZip sample'
    $outputPath = Join-Path $outputFolder 'QuinZip sample.txt'
    Set-Content -LiteralPath $inputPath -Value 'QuinZip round trip' -Encoding UTF8
    $app = Start-Process $exe -ArgumentList ('"' + $testDir.FullName + '"') -PassThru -WindowStyle Hidden
    Select-QuinZipFile 'QuinZip sample.txt'
    Invoke-QuinZipButton 'Add'
    Invoke-QuinZipButton 'PrimaryButton'
    Select-QuinZipFile 'QuinZip sample.7z'
    Invoke-QuinZipButton 'Extract'
    Invoke-QuinZipButton 'PrimaryButton'
    # The folder appears in the list when the helper finishes and Modern refreshes.
    $null = Wait-QuinZipControl 'QuinZip sample' -ByName
    if ((Get-FileHash -LiteralPath $outputPath).Hash -ne (Get-FileHash -LiteralPath $inputPath).Hash) {
        throw 'The extracted file differs from the source.'
    }
    $explorerWindow = Wait-QuinZipExplorerFolder $outputFolder
    Invoke-QuinZipButton 'Split'
    $null = Wait-QuinZipControl 'DestClose'
    Invoke-QuinZipButton 'DestClose'
    Invoke-QuinZipButton 'NewTab'
    if ((Wait-QuinZipControl 'Title').Current.Name -ne 'Home') { throw 'New tab did not open Home.' }
    Write-Host 'QuinZip checks passed.'
}
finally {
    if ($app -and !$app.HasExited -and (!$app.CloseMainWindow() -or !$app.WaitForExit(2500))) {
        $app.Kill()
        $app.WaitForExit()
    }
    if ($explorerWindow -and $explorerWindow.HWND -notin $existingExplorerHandles -and
        $explorerWindow.Document.Folder.Self.Path -ieq $outputFolder) {
        $explorerWindow.Quit()
    }
    $resolved = (Resolve-Path -LiteralPath $testDir.FullName).ProviderPath
    if ((Split-Path -LiteralPath $resolved) -eq $buildRoot -and $resolved -eq $testDir.FullName) {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
