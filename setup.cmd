@echo off
rem Set up ShelfKit on Windows and check everything it needs.
rem Creates .venv with the server's packages (and repairs it when its Python is gone, for
rem example after copying the folder from another computer), then lists which tools for
rem building and flashing firmware are installed.
rem   setup.cmd              check, and say how to get what is missing
rem   setup.cmd --install    also install what can be installed automatically
setlocal
set "ROOT=%~dp0"
set "VENV=%ROOT%.venv"
set "REQ=%ROOT%ShelfKit-Server\requirements.txt"
set "STAMP=%VENV%\.requirements.txt"
set "NEED=import sys, venv; sys.exit(sys.version_info[:2] not in [(3, n) for n in range(10, 100)])"

if not exist "%VENV%\Scripts\python.exe" goto create
"%VENV%\Scripts\python.exe" -c "%NEED%" >nul 2>&1 && goto deps
echo The Python in .venv does not work on this computer. Making .venv again ...

:create
set "PY="
py -3 -c "%NEED%" >nul 2>&1 && set "PY=py -3"
if not defined PY python -c "%NEED%" >nul 2>&1 && set "PY=python"
if not defined PY (
    echo Python 3.10 or newer not found. Install it from https://www.python.org/downloads/ and tick "Add to PATH".
    pause
    exit /b 1
)
echo Creating virtual environment in .venv ...
%PY% -m venv --clear "%VENV%" || (pause & exit /b 1)

:deps
fc /b "%REQ%" "%STAMP%" >nul 2>&1 && goto check
echo Installing server requirements ...
"%VENV%\Scripts\python.exe" -m pip install --upgrade pip >nul
"%VENV%\Scripts\python.exe" -m pip install -r "%REQ%" || (pause & exit /b 1)
copy /y "%REQ%" "%STAMP%" >nul

:check
rem Claude Code looks for skills in .claude\skills; the real ones are in .agents\skills
if not exist "%ROOT%.claude\skills" (
    if not exist "%ROOT%.claude" mkdir "%ROOT%.claude"
    mklink /J "%ROOT%.claude\skills" "%ROOT%.agents\skills" >nul
)
"%VENV%\Scripts\python.exe" "%ROOT%ShelfKit-Firmware\tooling\check-setup.py" %*
set "RESULT=%errorlevel%"
pause
exit /b %RESULT%
