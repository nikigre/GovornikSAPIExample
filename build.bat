@echo off
REM Builds the sample SAPI engine (GovornikTTS.dll) and its registrar
REM (GovornikRegister.exe), x64, using the newest Visual Studio with C++.
setlocal
set ROOT=%~dp0
REM vswhere ships with every Visual Studio 2017+ and finds the install.
set VSWHERE="%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set VCVARS=
if exist %VSWHERE% for /f "usebackq delims=" %%i in (`%VSWHERE% -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VCVARS="%%i\VC\Auxiliary\Build\vcvarsall.bat"
if not defined VCVARS set VCVARS="C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvarsall.bat"
if not exist %VCVARS% (
    echo ERROR: vcvarsall.bat not found - edit this path to match your VS install.
    exit /b 1
)
call %VCVARS% x64 >nul
if not exist "%ROOT%build" mkdir "%ROOT%build"

echo === Building GovornikTTS.dll (the engine) ===
cl /nologo /LD /EHsc /O2 /MT /DUNICODE /D_UNICODE ^
   "%ROOT%src\GovornikEngine.cpp" "%ROOT%src\Http.cpp" ^
   /Fe:"%ROOT%build\GovornikTTS.dll" /Fo:"%ROOT%build\\" ^
   /link /DEF:"%ROOT%src\GovornikEngine.def" sapi.lib winhttp.lib ole32.lib
if errorlevel 1 (echo DLL BUILD FAILED & exit /b 1)

echo === Building GovornikRegister.exe (the registrar) ===
cl /nologo /EHsc /O2 /MT /DUNICODE /D_UNICODE ^
   "%ROOT%src\GovornikRegister.cpp" "%ROOT%src\Http.cpp" ^
   /Fe:"%ROOT%build\GovornikRegister.exe" /Fo:"%ROOT%build\\" ^
   /link winhttp.lib advapi32.lib ^
   /MANIFESTUAC:"level='requireAdministrator' uiAccess='false'"
if errorlevel 1 (echo EXE BUILD FAILED & exit /b 1)

echo.
echo === DONE ===
echo   build\GovornikTTS.dll
echo   build\GovornikRegister.exe
echo Run GovornikRegister.exe (as admin) to install the voices.
endlocal
