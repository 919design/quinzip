param([string]$AppDirectory = "$PSScriptRoot\build\QuinZip")
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
Add-Type -Name Mouse -Namespace QuinZipSelection -MemberDefinition @"
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr handle);
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr handle, IntPtr after, int x, int y, int w, int h, uint flags);
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern bool SetPhysicalCursorPos(int x, int y);
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern bool GetPhysicalCursorPos([Out] int[] position);
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern short GetAsyncKeyState(int key);
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern int GetSystemMetrics(int metric);
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern void mouse_event(uint flags, int x, int y, uint data, UIntPtr extra);
"@
$native = [QuinZipSelection.Mouse]
$dpiContext = $native::SetThreadDpiAwarenessContext([IntPtr](-4))
$automation = [Windows.Automation.AutomationElement]
$descendants = [Windows.Automation.TreeScope]::Descendants
$exe = (Resolve-Path -LiteralPath (Join-Path $AppDirectory 'QuinZip.exe')).ProviderPath
$cli = Join-Path $AppDirectory 'QuinZipCLI.exe'
$buildRoot = (Resolve-Path -LiteralPath "$PSScriptRoot\build").ProviderPath
$fixture = New-Item -ItemType Directory -Path (Join-Path $buildRoot ('file-selection-' + [guid]::NewGuid()))
$cursor = [int[]]::new(2)
$initialCursor = [int[]]::new(2)
$null = $native::GetPhysicalCursorPos($initialCursor)
$lastPosition = $null
$app = $null

function Wait-Element($Scope, $Property, [string]$Value) {
    $condition = [Windows.Automation.PropertyCondition]::new($Property, $Value)
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        $item = $Scope.FindFirst($descendants, $condition)
        if ($item -and !$item.Current.IsOffscreen) { return $item }
        Start-Sleep -Milliseconds 120
    } while ($timer.Elapsed.TotalSeconds -lt 8)
    throw "QuinZip did not show $Value."
}

function Move-TestPointer([int]$X, [int]$Y) {
    if ($native::GetForegroundWindow() -ne $app.MainWindowHandle) {
        throw 'The dedicated test window lost focus.'
    }
    $left = $native::GetSystemMetrics(76)
    $top = $native::GetSystemMetrics(77)
    $width = $native::GetSystemMetrics(78)
    $height = $native::GetSystemMetrics(79)
    $absoluteX = [int][Math]::Round(65535.0 * ($X-$left) / ($width-1))
    $absoluteY = [int][Math]::Round(65535.0 * ($Y-$top) / ($height-1))
    $native::mouse_event(0xc001,$absoluteX,$absoluteY,0,[UIntPtr]::Zero)
    $script:lastPosition = @($X, $Y)
}

function Test-Point([int]$X, [int]$Y) {
    if ($automation::FromPoint([Windows.Point]::new($X, $Y)).Current.ProcessId -ne $app.Id) {
        throw 'The test point is outside the dedicated QuinZip window.'
    }
}

function Start-TestWindow([string]$Path) {
    $script:app = Start-Process -FilePath $exe -ArgumentList ('"' + $Path + '"') -PassThru
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        Start-Sleep -Milliseconds 120
        $app.Refresh()
        if ($app.HasExited) { throw "QuinZip exited with code $($app.ExitCode)." }
        $handle = $app.MainWindowHandle
    } while ($handle -eq [IntPtr]::Zero -and $timer.Elapsed.TotalSeconds -lt 8)
    if ($handle -eq [IntPtr]::Zero) { throw 'The test window did not open.' }
    $script:window = $automation::FromHandle($handle)
    $null = (New-Object -ComObject WScript.Shell).AppActivate($app.Id)
    $null = $native::SetForegroundWindow($handle)
    Start-Sleep -Milliseconds 120
    if ($native::GetForegroundWindow() -ne $handle) {
        $null = $native::SetWindowPos($handle, [IntPtr](-1), 0, 0, 0, 0, 0x43)
        Start-Sleep -Milliseconds 120
        $bounds = $window.Current.BoundingRectangle
        $x = [int]($bounds.Left + 85)
        $y = [int]($bounds.Top + 25)
        Test-Point $x $y
        if (($native::GetAsyncKeyState(1) -band 0x8000) -ne 0) { throw 'The mouse is already in use.' }
        $null = $native::SetPhysicalCursorPos($x, $y)
        $script:lastPosition = @($x, $y)
        $native::mouse_event(2,0,0,0,[UIntPtr]::Zero)
        $native::mouse_event(4,0,0,0,[UIntPtr]::Zero)
        Start-Sleep -Milliseconds 120
    }
    if ($native::GetForegroundWindow() -ne $handle) { throw 'The dedicated test window could not be focused.' }
}

function Stop-TestWindow {
    if ($app -and !$app.HasExited -and (!$app.CloseMainWindow() -or !$app.WaitForExit(2500))) {
        $app.Kill()
        $app.WaitForExit()
    }
    $script:app = $null
}

function Drag-Box([int]$X1, [int]$Y1, [int]$X2, [int]$Y2, [int]$Hold = 0) {
    Test-Point $X1 $Y1
    Test-Point $X2 $Y2
    if (($native::GetAsyncKeyState(1) -band 0x8000) -ne 0) { throw 'The mouse is already in use.' }
    Move-TestPointer $X1 $Y1
    Start-Sleep -Milliseconds 80
    $native::mouse_event(2,0,0,0,[UIntPtr]::Zero)
    try {
        for ($step=1; $step -le 10; $step++) {
            if (!$native::GetPhysicalCursorPos($cursor) -or [Math]::Abs($cursor[0]-$lastPosition[0]) -gt 2 -or
                [Math]::Abs($cursor[1]-$lastPosition[1]) -gt 2) { throw "The mouse moved outside the test gesture at step $step. Expected $lastPosition, observed $cursor." }
            Move-TestPointer ([int]($X1+($X2-$X1)*$step/10)) ([int]($Y1+($Y2-$Y1)*$step/10))
            Start-Sleep -Milliseconds 35
        }
        if ($Hold) { Start-Sleep -Milliseconds $Hold }
    } finally {
        $native::mouse_event(4,0,0,0,[UIntPtr]::Zero)
    }
    Start-Sleep -Milliseconds 250
}

function Get-Selection($List) {
    $pattern = $List.GetCurrentPattern([Windows.Automation.SelectionPattern]::Pattern)
    @($pattern.Current.GetSelection() | ForEach-Object { $_.Current.Name })
}

function Assert-MixedSelection($List, [string]$Pane) {
    $folder = Wait-Element $List $automation::NameProperty 'Batch'
    $file = Wait-Element $List $automation::NameProperty 'selected.txt'
    $windowBounds = $List.Current.BoundingRectangle
    $top = [Math]::Min($folder.Current.BoundingRectangle.Top, $file.Current.BoundingRectangle.Top)
    $blankY = [Math]::Min($windowBounds.Bottom - 24, [Math]::Max($folder.Current.BoundingRectangle.Bottom, $file.Current.BoundingRectangle.Bottom) + 70)
    Drag-Box ($windowBounds.Left+16) $blankY ($windowBounds.Left+115) ($top+3)
    $selection = @(Get-Selection $List)
    if ('Batch' -notin $selection -or 'selected.txt' -notin $selection) {
        throw "$Pane selected '$($selection -join ', ')' instead of the file and folder."
    }
    "$Pane selected a file and folder in one drag."
}

try {
    $batch = New-Item -ItemType Directory -Path (Join-Path $fixture.FullName 'Batch')
    $file = Join-Path $fixture.FullName 'selected.txt'
    $archive = Join-Path $fixture.FullName 'preview.7z'
    Set-Content -LiteralPath (Join-Path $batch.FullName 'nested.txt') -Value 'Nested fixture'
    Set-Content -LiteralPath $file -Value 'Selection fixture'
    & $cli a -- $archive $batch.FullName $file | Out-Null
    if ($LASTEXITCODE) { throw 'Could not build the archive fixture.' }
    Start-TestWindow $archive
    $list = Wait-Element $window $automation::AutomationIdProperty 'Files'
    Assert-MixedSelection $list 'Archive pane'
    (Wait-Element $window $automation::AutomationIdProperty 'Split').GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
    $destination = Wait-Element $window $automation::AutomationIdProperty 'DestList'
    Assert-MixedSelection $destination 'Destination pane'
    Stop-TestWindow

    $scroll = New-Item -ItemType Directory -Path (Join-Path $fixture.FullName 'scroll')
    foreach ($index in 1..64) { Set-Content -LiteralPath (Join-Path $scroll.FullName ('file-{0:00}.txt' -f $index)) -Value 'A' }
    Start-TestWindow $scroll.FullName
    $list = Wait-Element $window $automation::AutomationIdProperty 'Files'
    $first = Wait-Element $list $automation::NameProperty 'file-01.txt'
    $bounds = $list.Current.BoundingRectangle
    Drag-Box ($bounds.Right-23) ($first.Current.BoundingRectangle.Top+4) ($bounds.Left+60) ($bounds.Bottom-6) 1450
    $selection = @(Get-Selection $list)
    if ('file-25.txt' -notin $selection) {
        throw "The selection did not scroll to later rows. Selected $($selection -join ', ')."
    }
    Write-Output "The file list scrolled while selecting $($selection.Count) items from the right gutter."
} finally {
    Stop-TestWindow
    if ($lastPosition -and $native::GetPhysicalCursorPos($cursor) -and $cursor[0] -eq $lastPosition[0] -and $cursor[1] -eq $lastPosition[1]) {
        $null = $native::SetPhysicalCursorPos($initialCursor[0], $initialCursor[1])
    }
    $resolved = (Resolve-Path -LiteralPath $fixture.FullName).ProviderPath
    if ($resolved -eq $fixture.FullName -and (Split-Path -LiteralPath $resolved) -eq $buildRoot) {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
    if ($dpiContext -ne [IntPtr]::Zero) { $null=$native::SetThreadDpiAwarenessContext($dpiContext) }
}

