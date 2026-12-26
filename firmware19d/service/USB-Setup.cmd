@echo off
setlocal
cd /d "%~dp0"
if exist "..\..\.venv\Scripts\pythonw.exe" (
  "..\..\.venv\Scripts\python.exe" -B -c "import tkinter, serial" >nul 2>nul
  if not errorlevel 1 (
    if /I "%~1"=="--check" exit /b 0
    start "" "..\..\.venv\Scripts\pythonw.exe" -B "%~dp0setup.py"
    exit /b 0
  )
)
py -3 -B -c "import tkinter, serial" >nul 2>nul
if not errorlevel 1 (
  if /I "%~1"=="--check" exit /b 0
  py -3 -B "%~dp0setup.py"
  exit /b
)
if /I "%~1"=="--check" exit /b 1
echo Requires Python 3.10+ with tkinter and pyserial 3.5. See guide.html.
pause
exit /b 1
