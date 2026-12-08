@echo off
rem Runs play-windows.ps1 whatever the PowerShell execution policy; options
rem are listed at its top, e.g. play-windows.cmd -Game anemoi -NoLearn
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0play-windows.ps1" %*
