@echo off
rem Start the ShelfKit server on Windows.
rem On first run (and whenever requirements.txt changes) this creates .venv and installs
rem the server's packages into it. Any arguments go to shelfkit-server.py, for example:
rem   start.cmd hub=COM4
rem   start.cmd --list
setlocal
set "ROOT=%~dp0"
set "VENV=%ROOT%.venv"
set "REQ=%ROOT%ShelfKit-Server\requirements.txt"
set "STAMP=%VENV%\.requirements.txt"

if exist "%VENV%\Scripts\python.exe" goto deps
set "PY="
where py >nul 2>&1 && set "PY=py -3"
if not defined PY where python >nul 2>&1 && set "PY=python"
if not defined PY (
    echo Python 3 not found. Install it from https://www.python.org/downloads/ and tick "Add to PATH".
    pause
    exit /b 1
)
echo Creating virtual environment in .venv ...
%PY% -m venv "%VENV%" || (pause & exit /b 1)

:deps
fc /b "%REQ%" "%STAMP%" >nul 2>&1 && goto run
echo Installing server requirements ...
"%VENV%\Scripts\python.exe" -m pip install --upgrade pip >nul
"%VENV%\Scripts\python.exe" -m pip install -r "%REQ%" || (pause & exit /b 1)
copy /y "%REQ%" "%STAMP%" >nul

:run
"%VENV%\Scripts\python.exe" "%ROOT%ShelfKit-Server\shelfkit-server.py" %*
if errorlevel 1 pause
endlocal
