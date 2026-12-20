@echo off
setlocal
cd /d "%~dp0"
py -3 -c "import sys; sys.exit(sys.version_info < (3,10))" >nul 2>&1
if not errorlevel 1 (
  py -3 -u server.py --demo
  goto finish
)
python -c "import sys; sys.exit(sys.version_info < (3,10))" >nul 2>&1
if not errorlevel 1 (
  python -u server.py --demo
  goto finish
)
echo Install Python 3.10 or newer from https://www.python.org/downloads/windows/
echo Enable Add Python to PATH, then reopen this file.
:finish
pause
