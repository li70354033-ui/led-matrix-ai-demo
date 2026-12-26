@echo off
setlocal
cd /d "%~dp0"
if exist "..\..\.venv\Scripts\python.exe" (
  "..\..\.venv\Scripts\python.exe" -B -X utf8 snake_demo.py %*
) else (
  py -3 -B -X utf8 snake_demo.py %*
)
if errorlevel 1 echo Python 3.10+, Tk and a C11 compiler required.
if errorlevel 1 pause
