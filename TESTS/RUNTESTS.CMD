@echo off
rem ======================================================================
rem  RUNTESTS.CMD - build and run the SNBSMTPR tests (no BBS needed)
rem
rem  Output: BUILD\TESTS\SBTEST.EXE.  Exit code 0 = all tests passed.
rem ======================================================================
setlocal
set ROOT=%~dp0..
set OUT=%ROOT%\BUILD\TESTS

set VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe
set VSDIR=
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -products * -property installationPath`) do set VSDIR=%%i
if not defined VSDIR (
    echo Visual Studio was not found.
    exit /b 1
)
call "%VSDIR%\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1
if not exist "%OUT%" mkdir "%OUT%"

cl /nologo /W4 /J /MT /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%\SRC" ^
   /Fo"%OUT%\\" /Fe"%OUT%\SBTEST.EXE" ^
   "%ROOT%\TESTS\SBTEST.C" "%ROOT%\SRC\SBPOLICY.C" "%ROOT%\SRC\SBMAIL.C" ^
   "%ROOT%\SRC\SBUTIL.C" "%ROOT%\SRC\SBAPI.C" bcrypt.lib winhttp.lib || exit /b 1

"%OUT%\SBTEST.EXE"
