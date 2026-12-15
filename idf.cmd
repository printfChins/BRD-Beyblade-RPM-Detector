@echo off
setlocal
rem Local ESP-IDF 5.5.1 installation. Update these paths when moving machines.
set "IDF_PATH=C:\UserCode\ESP32\ESP-IDF\v5.5.1\esp-idf"
set "IDF_TOOLS_PATH=C:\UserCode\ESP32\ESP-IDF_Tools"
rem Use ESP-IDF Python 3.11 instead of the system Anaconda Python.
set "PATH=%IDF_TOOLS_PATH%\python_env\idf5.5_py3.11_env\Scripts;%PATH%"
call "%IDF_PATH%\export.bat"
if errorlevel 1 exit /b %errorlevel%
pushd "%~dp0"
if errorlevel 1 exit /b %errorlevel%
python "%IDF_PATH%\tools\idf.py" %*
set "IDF_RESULT=%ERRORLEVEL%"
popd
exit /b %IDF_RESULT%
