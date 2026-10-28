@echo off
rem ======================================================================
rem  BUILDIETOOLS.CMD - build the SNBIEMLR (receiver) command-line tools
rem
rem  Output: BUILD\TOOLS\IEFETCH.EXE
rem  Needs Visual Studio 2022 (or Build Tools) with the C++ workload.
rem ======================================================================
setlocal
set ROOT=%~dp0..
set OUT=%ROOT%\BUILD\TOOLS\IE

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
cl /nologo /W4 /J /O2 /MT /D_CRT_SECURE_NO_WARNINGS ^
   /I"%ROOT%\SRC" /I"%ROOT%\SRC\SNBIEMLR" ^
   /Fo"%OUT%\\" /Fe"%ROOT%\BUILD\TOOLS\IEFETCH.EXE" ^
   "%ROOT%\TOOLS\IEFETCH.C" "%ROOT%\SRC\SNBIEMLR\IEPOP3.C" ^
   "%ROOT%\SRC\SNBIEMLR\IEMSG.C" "%ROOT%\SRC\SNBIEMLR\IETEXT.C" ^
   "%ROOT%\SRC\SNBIEMLR\IESPOOL.C" "%ROOT%\SRC\SNBIEMLR\IEWORK.C" ^
   "%ROOT%\SRC\SBNET.C" "%ROOT%\SRC\SBUTIL.C" ^
   ws2_32.lib secur32.lib bcrypt.lib || exit /b 1

if exist "%ROOT%\TOOLS\IEFETCH.INI" copy /y "%ROOT%\TOOLS\IEFETCH.INI" "%ROOT%\BUILD\TOOLS\" >nul
echo Built %ROOT%\BUILD\TOOLS\IEFETCH.EXE
