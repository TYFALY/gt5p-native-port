@echo off
rem Gran Turismo 5 Prologue - native port. Keys: arrows = d-pad, Z or Enter = cross, X or Backspace = circle,
rem A = square, S = triangle, Q/E = L1/R1, 1/3 = L2/R2, Space = start, Tab = select, I J K L = left stick.
rem Sound goes to the Windows default playback device. To pick another one, put part of its name here,
rem e.g. set AUDIO=Realtek  (play\game.log lists the devices on lines starting with [AUDIO]).
set AUDIO=
rem Uses the build and the picture settings in release\ (release\gt5p.ini); saves stay in play\data.
cd /d "%~dp0play"
if defined AUDIO (
  "%~dp0release\gt5p.exe" --play "--audio=%AUDIO%" > game.log 2>&1
) else (
  "%~dp0release\gt5p.exe" --play > game.log 2>&1
)
echo [EXIT] process exit code %ERRORLEVEL% >> game.log
