@echo off
rem LittleFS Tool launcher
py -3 "%~dp0tools\lfs_tool.py" %*
if errorlevel 1 (
    python "%~dp0tools\lfs_tool.py" %*
)
