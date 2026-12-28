@echo off
setlocal
pushd "%~dp0" || exit /b 1
set "components=7z.dll 7z.sfx 7zCon.sfx QuinZipCLI.exe QuinZipEngine.exe License.txt copying.txt unRarLicense.txt"
set "needEngine="
for %%F in (%components%) do if not exist "build\QuinZipEngine\%%F" set "needEngine=1"
if defined needEngine call "%~dp0build-engine.cmd" || goto :failed
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "vsPath="
for /f "usebackq tokens=*" %%I in (`"%vswhere%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "vsPath=%%I"
if not defined vsPath goto :failed
set "PATH=%vsPath%\MSBuild\Current\Bin;%PATH%"
set "NUGET_HTTP_CACHE_PATH=%CD%\build\nuget-http"
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%CD%\App\prepare-preview.ps1" -BuildDirectory "%CD%\build" || goto :failed
msbuild App\QuinZip.vcxproj /restore /p:RestoreConfigFile="%CD%\App\NuGet.Config" /p:Configuration=Release /p:Platform=x64 /m /nologo /v:minimal || goto :failed
for %%F in (%components%) do (
    copy /y "build\QuinZipEngine\%%F" "build\QuinZip\" >nul || goto :failed
)
copy /y "register-explorer.ps1" "build\QuinZip\" >nul || goto :failed
copy /y "register-associations.ps1" "build\QuinZip\" >nul || goto :failed
set /p crt=<"%vsPath%\VC\Auxiliary\Build\Microsoft.VCRedistVersion.default.txt"
copy /y "%vsPath%\VC\Redist\MSVC\%crt%\x64\Microsoft.VC143.CRT\*.dll" "build\QuinZip\" >nul || goto :failed
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%CD%\trim.ps1" -AppDirectory "%CD%\build\QuinZip" || goto :failed
echo Built "%CD%\build\QuinZip\QuinZip.exe"
popd
exit /b 0
:failed
popd
exit /b 1
