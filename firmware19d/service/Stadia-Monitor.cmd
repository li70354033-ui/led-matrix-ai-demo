@echo off
setlocal
cd /d "%~dp0"
if exist "..\..\.venv\Scripts\python.exe" (
  "..\..\.venv\Scripts\python.exe" -B -X utf8 stadia_monitor.py
) else (
  py -3 -B -X utf8 stadia_monitor.py
)
if errorlevel 1 pause
