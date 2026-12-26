@echo off
cd /d "%~dp0"
py -m pip install -q -r requirements.txt
if errorlevel 1 (echo Install Python from python.org & pause & exit /b 1)
py TalNX2.py
if errorlevel 1 pause
