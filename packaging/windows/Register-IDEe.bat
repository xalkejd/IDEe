@echo off
setlocal

set "SCRIPT=%~dp0Register-IDEe.ps1"
set "POWERSHELL=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"

if not exist "%SCRIPT%" (
    echo ERRORE: non trovo Register-IDEe.ps1 nella stessa cartella del BAT.
    echo Estrai nuovamente tutti i file del pacchetto IDEe.
    goto failed
)

if not exist "%POWERSHELL%" set "POWERSHELL=powershell.exe"

"%POWERSHELL%" -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%SCRIPT%"
if errorlevel 1 goto failed

echo.
echo Registrazione completata.
echo Premi un tasto per chiudere.
pause >nul
exit /b 0

:failed
echo.
echo Registrazione NON completata. Leggi il messaggio di errore qui sopra.
echo Controlla che IDEe.exe esista in bin\IDEe.exe oppure in build\bin\IDEe.exe.
echo Premi un tasto per chiudere.
pause >nul
exit /b 1
