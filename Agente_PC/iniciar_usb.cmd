@echo off
cd /d "%~dp0"
".venv\Scripts\python.exe" agente_usb.py %*
pause
