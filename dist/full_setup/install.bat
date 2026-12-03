@echo off
chcp 65001 >nul
setlocal
rem Puts the mod's files into the game's binaries\x64: iphlpapi.dll (the mod, with the REA replay fix inside it since
rem 2026.12.03) and goh_snapshots.ini (instant replay jumps on). The 64 KB xvidcore.dll of older packs goes back to
rem the game's own; another mod's replay fix (Replays Unlocked, 75 KB) is left as it is.
rem The replay_unlock mod of earlier packs goes: the Replays tab comes from iphlpapi.dll now (old_mod.ps1).
tasklist /fi "imagename eq call_to_arms.exe" | find /i "call_to_arms.exe" >nul && (echo Сначала закрой игру. / Close the game first. & pause & exit /b 1)
for /f "usebackq delims=" %%P in (`powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0find_game.ps1"`) do set "BIN=%%P"
if not defined BIN (
    echo Не нашёл папку игры. Положи все файлы архива в ...\Call to Arms - Gates of Hell\binaries\x64 и запусти install.bat оттуда.
    echo Game folder not found. Put all files of the archive into ...\Call to Arms - Gates of Hell\binaries\x64 and run install.bat from there.
    pause & exit /b 1
)
echo Папка игры / Game folder: %BIN%

rem the game's own xvidcore.dll is about 1 MB; the REA copy of our older packs is 64512 bytes
set "OLDREA="
if exist "%BIN%\xvidcore_orig.dll" if exist "%BIN%\xvidcore.dll" for %%F in ("%BIN%\xvidcore.dll") do if %%~zF EQU 64512 set "OLDREA=1"
if defined OLDREA (
    move /y "%BIN%\xvidcore.dll" "%BIN%\xvidcore_rea_old.dll" >nul || goto :fail
    move "%BIN%\xvidcore_orig.dll" "%BIN%\xvidcore.dll" >nul || goto :fail
)
copy /y "%~dp0files\iphlpapi.dll" "%BIN%\iphlpapi.dll" >nul || goto :fail
copy /y "%~dp0files\goh_snapshots.ini" "%BIN%\goh_snapshots.ini" >nul || goto :fail
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0old_mod.ps1" "%BIN%"
echo.
echo Готово. Запусти игру: при первом запуске мод спросит про онлайн и предложит войти через Steam.
echo Клавиши: Shift+F6 — онлайн, Shift+F7 — компетитив, Shift+F8 — панель реплея, Shift+F9 — графики. Удалить всё: uninstall.bat
echo.
echo Done. Start the game: at the first start the mod asks about the online list and offers to sign in through Steam.
echo Keys: Shift+F6 — online, Shift+F7 — competitive, Shift+F8 — replay panel, Shift+F9 — charts. To remove everything: uninstall.bat
pause
exit /b 0

:fail
rem never leave the game without an xvidcore.dll
if not exist "%BIN%\xvidcore.dll" if exist "%BIN%\xvidcore_orig.dll" move "%BIN%\xvidcore_orig.dll" "%BIN%\xvidcore.dll" >nul
echo Не получилось скопировать файлы. Закрой игру и запусти install.bat ещё раз (можно от имени администратора).
echo Could not copy the files. Close the game and run install.bat again (as administrator if needed).
pause
exit /b 1
