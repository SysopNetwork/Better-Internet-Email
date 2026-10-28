@echo off
rem ======================================================================
rem  BUILDTOOLS.CMD - build the SNBSMTPR command-line test tools
rem
rem  Output: BUILD\TOOLS\SBSEND.EXE
rem  Needs Visual Studio 2022 (or Build Tools) with the C++ workload.
rem ======================================================================
setlocal
set ROOT=%~dp0..
set OUT=%ROOT%\BUILD\TOOLS

rem Locate Visual Studio and load the 32-bit (x86) compiler environment.
set VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe
set VSDIR=
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -products * -property installationPath`) do set VSDIR=%%i
if not defined VSDIR (
    echo Visual Studio was not found.
    exit /b 1
)
call "%VSDIR%\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1

if not exist "%OUT%" mkdir "%OUT%"

rem /J matches the module build (char is unsigned); /W4 for extra checking.
cl /nologo /W4 /J /O2 /MT /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%\SRC" ^
   /Fo"%OUT%\\" /Fe"%OUT%\SBSEND.EXE" ^
   "%ROOT%\TOOLS\SBSEND.C" "%ROOT%\SRC\SBNET.C" "%ROOT%\SRC\SBSMTP.C" ^
   "%ROOT%\SRC\SBUTIL.C" "%ROOT%\SRC\SBAPI.C" "%ROOT%\SRC\SBMAIL.C" ^
   ws2_32.lib secur32.lib bcrypt.lib winhttp.lib || exit /b 1

if exist "%ROOT%\TOOLS\SBSEND.INI" copy /y "%ROOT%\TOOLS\SBSEND.INI" "%OUT%\" >nul
echo Built %OUT%\SBSEND.EXE
