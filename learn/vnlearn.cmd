@echo off
rem Starts vnlearn and opens it in the browser. First run: see docs/vnlearn/guide.md (setup).
cd /d "%~dp0"
set PYTHONUTF8=1
".venv\Scripts\python.exe" -m vnlearn --open %*
