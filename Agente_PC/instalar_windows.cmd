@echo off
setlocal
pushd "%~dp0"
py -3 -m venv .venv
if errorlevel 1 goto erro
".venv\Scripts\python.exe" -m pip install -r requirements.txt
if errorlevel 1 goto erro
echo Instalacao concluida. Para voz, extraia o modelo PT (veja LEIA_PRIMEIRO.md) e abra iniciar_usb.cmd.
popd
pause
exit /b 0
:erro
echo Falha. Confira se Python esta instalado com o comando py --version.
echo Nao e necessario executar como administrador.
popd
pause
exit /b 1
