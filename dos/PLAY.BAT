@echo off
rem UNDERTALE, experimental build: with or without a math co-processor.
rem   PLAY        asks which version to run
rem   PLAY 387    the version for a 387 co-processor (any 486DX or Pentium has one)
rem   PLAY NOFPU  the version for a 386 without a co-processor (software maths)
if "%1"=="387" goto fpu
if "%1"=="nofpu" goto nofpu
if "%1"=="NOFPU" goto nofpu
echo.
echo   UNDERTALE - experimental 386 build
echo.
echo     1   with a 387 math co-processor  (also any 486DX/DX2/DX4 or Pentium)
echo     2   without a co-processor        (software floating point - slower)
echo.
choice /c:12 Which one
if errorlevel 2 goto nofpu
:fpu
UNDERTAL.EXE
rem UNDERTAL.EXE ends with code 87 when the PC has no co-processor
if errorlevel 88 goto end
if errorlevel 87 goto nofpu
goto end
:nofpu
if not exist UTNOFPU.EXE goto missing
UTNOFPU.EXE
goto end
:missing
echo UTNOFPU.EXE (the version without a co-processor) is not in this folder.
:end
