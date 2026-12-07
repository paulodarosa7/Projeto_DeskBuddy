@echo off
setlocal
pushd "%~dp0"
if not exist ".venv\Scripts\python.exe" goto falta
".venv\Scripts\python.exe" agente_buddy.py
popd
pause
exit /b 0
:falta
echo Execute instalar_windows.cmd primeiro.
popd
pause
exit /b 1
