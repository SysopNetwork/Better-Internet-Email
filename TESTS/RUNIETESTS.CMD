@echo off
rem ======================================================================
rem  RUNIETESTS.CMD - build and run the SNBIEMLR (receiver) tests
rem
rem  Output: BUILD\TESTS\IETEST.EXE.  Exit code 0 = all tests passed.
rem  No BBS and no network needed.
rem ======================================================================
setlocal
set ROOT=%~dp0..
set OUT=%ROOT%\BUILD\TESTS\IE

set VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe
set VSDIR=
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -products * -property installationPath`) do set VSDIR=%%i
if not defined VSDIR (
    echo Visual Studio was not found.
    exit /b 1
)
call "%VSDIR%\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1
if not exist "%OUT%" mkdir "%OUT%"

rem /WX: a warning in the tests has hidden a real bug before.
cl /nologo /W4 /WX /J /MT /D_CRT_SECURE_NO_WARNINGS ^
   /I"%ROOT%\SRC" /I"%ROOT%\SRC\SNBIEMLR" ^
   /Fo"%OUT%\\" /Fe"%ROOT%\BUILD\TESTS\IETEST.EXE" ^
   "%ROOT%\TESTS\IETEST.C" "%ROOT%\SRC\SNBIEMLR\IEMSG.C" ^
   "%ROOT%\SRC\SNBIEMLR\IETEXT.C" "%ROOT%\SRC\SNBIEMLR\IESPOOL.C" ^
   "%ROOT%\SRC\SBUTIL.C" ws2_32.lib bcrypt.lib || exit /b 1

"%ROOT%\BUILD\TESTS\IETEST.EXE"
