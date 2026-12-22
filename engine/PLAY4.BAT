@echo off
rem Optional 4 MB settings. PLAY4 -nosound skips Sound Blaster audio.
rem Pass NOFPU first to skip loading the 387 executable on a plain 386.
if "%1"=="NOFPU" goto plain
if "%1"=="nofpu" goto plain
UNDERTAL -profile fast -13h -novsync -lite -stilltext 1 -fasttext 1 -386flowey -snowlite -rate 11025 -catchup %1
if errorlevel 88 goto end
if errorlevel 87 goto nf
goto end
:plain
shift
:nf
UTNOFPU -profile fast -13h -novsync -lite -stilltext 1 -fasttext 1 -386flowey -snowlite -rate 11025 -catchup %1
:end
