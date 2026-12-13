@echo off
setlocal
title Barony PS3 Developer Console
pushd "%~dp0" || exit /b 1
python -B dashboard.py --open
if errorlevel 1 (
    echo.
    echo If the tool is already running, open http://127.0.0.1:57170/ in your browser.
    echo This tool requires Python 3.10 or later.
    pause
)
popd
