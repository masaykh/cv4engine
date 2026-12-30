@echo off
rem Starts cv4engine with the game that is installed on this computer.
rem   play.cmd                              Ashes of Erebus if installed, else Beyond the Sword
rem   play.cmd "Rhye's and Fall of Civilization"     a mod in Beyond the Sword\Mods
rem   play.cmd bts                          Beyond the Sword without a mod
rem Add --console at the end for a window with the program's messages.
rem   play.cmd --choose-game                choose the game's folder again, in a window
rem The game is looked for in CIV4_DIR, then in the folder chosen before, the Steam
rem libraries and what an installer wrote down (also GOG); if it is nowhere, you are asked.
setlocal
set "NAME=Sid Meier's Civilization IV Beyond the Sword"
if /i "%~1"=="--choose-game" goto choose
if not defined CIV4_DIR call :find
:have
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

rem Where the game is: the folder named before, the Steam libraries, what an installer
rem wrote down (disc and download editions, GOG); if none has it, a window asks for it.
:find
for /f "usebackq delims=" %%p in (`%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0find_game.ps1"`) do call :found "%%p"
exit /b
:found
if "%~1"=="ASKED" (set "CV4_GAME_FOLDER_ASKED=1") else (set "CIV4_DIR=%~1")
exit /b

:choose
set "CIV4_DIR="
for /f "usebackq delims=" %%p in (`%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0find_game.ps1" -Ask`) do call :found "%%p"
if not defined CIV4_DIR goto missing
rem Again without the word, with the folder known.
call "%~f0" %2 %3 %4 %5
exit /b

:missing
echo Civilization IV: Beyond the Sword was not found, and no folder with it was chosen.
echo Start play.cmd again to choose its folder, or name it yourself: the folder that
echo contains "Beyond the Sword", for example
echo     set "CIV4_DIR=D:\Games\%NAME%"
echo     play.cmd
pause
exit /b 1
:nomod
echo There is no mod folder "%BTS%\Mods\%~1".
pause
exit /b 1
