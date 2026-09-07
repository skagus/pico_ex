@echo off
rem LittleFS Tool launcher
py -3 "%~dp0lfs_tool.py" %*
if errorlevel 1 (
    python "%~dp0lfs_tool.py" %*
)
