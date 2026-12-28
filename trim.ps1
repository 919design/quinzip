# Removes files the Windows App SDK and Visual C++ redistributable ship that QuinZip never loads.
param([Parameter(Mandatory)][string]$AppDirectory)

$ErrorActionPreference = 'Stop'
$app = (Resolve-Path -LiteralPath $AppDirectory).ProviderPath
$unused = @(
    '*.winmd'                        # build-time metadata
    'WebView2Loader.dll', 'Microsoft.Web.WebView2.Core.dll'
    'Microsoft.UI.Designer.dll'
    'Microsoft.WindowsAppRuntime.Bootstrap.dll'   # only for framework-dependent apps
    'PushNotificationsLongRunningTask.ProxyStub.dll', 'RestartAgent.exe'
    'Microsoft.Windows.ApplicationModel.Background.UniversalBGTask.dll'
    'concrt140.dll', 'vccorlib140.dll', 'vcruntime140_threads.dll'
    'msvcp140_1.dll', 'msvcp140_2.dll', 'msvcp140_atomic_wait.dll', 'msvcp140_codecvt_ids.dll'
)
foreach ($pattern in $unused) {
    Get-ChildItem -Path (Join-Path $app $pattern) -File -ErrorAction SilentlyContinue | Remove-Item
}
# The interface is English only, so other Windows App SDK translations are dead weight.
Get-ChildItem -LiteralPath $app -Directory |
    Where-Object { $_.Name -match '^[a-z]{2,3}(-[A-Za-z]+)+$' -and $_.Name -ne 'en-us' } |
    Remove-Item -Recurse -Force
if (Test-Path -LiteralPath "$app\runtimes") { Remove-Item -LiteralPath "$app\runtimes" -Recurse -Force }
