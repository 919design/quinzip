@echo off
setlocal
pushd "%~dp0" || exit /b 1
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "vsPath="
if not exist "%vswhere%" goto :noVS
for /f "usebackq tokens=*" %%I in (`"%vswhere%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "vsPath=%%I"
if not defined vsPath goto :noVS
call "%vsPath%\VC\Auxiliary\Build\vcvars64.bat" || goto :failed

call :compile Bundles\Format7zF || goto :failed
call :compile UI\Console || goto :failed
call :compile UI\GUI || goto :failed
call :compile Bundles\SFXWin || goto :failed
call :compile Bundles\SFXCon || goto :failed

set "out=build\QuinZipEngine"
if not exist "%out%" mkdir "%out%" || goto :failed
for %%F in (
    CPP\7zip\Bundles\Format7zF\x64\7z.dll
    CPP\7zip\UI\Console\x64\QuinZipCLI.exe
    CPP\7zip\UI\GUI\x64\QuinZipEngine.exe
    CPP\7zip\Bundles\SFXWin\x64\7z.sfx
    CPP\7zip\Bundles\SFXCon\x64\7zCon.sfx
    DOC\License.txt DOC\copying.txt DOC\unRarLicense.txt
) do (
    copy /y "%%F" "%out%\" >nul || goto :failed
)
for %%F in (QuinZip.exe QuinZipG.exe) do (
    if exist "%out%\%%F" del /q "%out%\%%F" || goto :failed
)
echo Built archive tools in "%CD%\%out%"
popd
exit /b 0

:compile
echo Building %1
pushd "CPP\7zip\%1" || exit /b 1
rem Rebuild all objects because the makefiles omit some header and resource dependencies.
nmake /nologo /A /S PLATFORM=x64
set "result=%errorlevel%"
popd
exit /b %result%

:noVS
echo Install Visual Studio Build Tools with Desktop development with C++ and a Windows SDK. 1>&2
:failed
popd
exit /b 1
