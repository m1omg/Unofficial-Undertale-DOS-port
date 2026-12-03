@echo off
rem settings menu (video mode, vsync, quality, sound) - saved in UNDERTAL.CFG
UNDERTAL.EXE -setup
rem code 87: no math co-processor - the settings menu of the version without one
if errorlevel 88 goto end
if errorlevel 87 if exist UTNOFPU.EXE UTNOFPU.EXE -setup
:end
