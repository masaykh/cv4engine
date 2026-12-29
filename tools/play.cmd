@echo off
rem Starts cv4engine with the game that is installed on this computer.
rem   play.cmd                              Ashes of Erebus if installed, else Beyond the Sword
rem   play.cmd "Rhye's and Fall of Civilization"     a mod in Beyond the Sword\Mods
rem   play.cmd bts                          Beyond the Sword without a mod
rem Add --console at the end for a window with the program's messages.
rem The game is looked for in CIV4_DIR, then in the Steam libraries.
setlocal
set "NAME=Sid Meier's Civilization IV Beyond the Sword"
if not defined CIV4_DIR call :find
if not exist "%CIV4_DIR%\Beyond the Sword\msvcr71.dll" goto missing
set "BTS=%CIV4_DIR%\Beyond the Sword"
rem The rules, Python 2.4 and the C runtime are the game's own files.
set "PATH=%BTS%;%PATH%"
cd /d "%~dp0"
if "%~1"=="" goto plain
if "%~1"=="--console" goto plain
if /i "%~1"=="bts" goto bts
if not exist "%BTS%\Mods\%~1" goto nomod
start "" "%~dp0cv4_modhost.exe" --root "%BTS%\Mods\%~1" %2 %3 %4
exit /b 0
:bts
start "" "%~dp0cv4_modhost.exe" --root "%BTS%" %2 %3 %4
exit /b 0
:plain
start "" "%~dp0cv4_modhost.exe" %*
exit /b 0

:find
for /f "tokens=2,*" %%a in ('%SystemRoot%\System32\reg.exe query "HKCU\Software\Valve\Steam" /v SteamPath 2^>nul ^| %SystemRoot%\System32\find.exe "SteamPath"') do set "STEAM=%%b"
if not defined STEAM exit /b
call :try "%STEAM%"
if not exist "%STEAM%\steamapps\libraryfolders.vdf" exit /b
for /f usebackq^ tokens^=4^ delims^=^" %%p in (`%SystemRoot%\System32\findstr.exe /c:"\"path\"" "%STEAM%\steamapps\libraryfolders.vdf"`) do call :try "%%~p"
exit /b
:try
if defined CIV4_DIR exit /b
if exist "%~1\steamapps\common\%NAME%\Beyond the Sword\msvcr71.dll" set "CIV4_DIR=%~1\steamapps\common\%NAME%"
exit /b

:missing
echo Civilization IV: Beyond the Sword was not found.
echo Set CIV4_DIR to its folder, the one that contains "Beyond the Sword", for example:
echo     set "CIV4_DIR=D:\Games\%NAME%"
echo     play.cmd
pause
exit /b 1
:nomod
echo There is no mod folder "%BTS%\Mods\%~1".
pause
exit /b 1
