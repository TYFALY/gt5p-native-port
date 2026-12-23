@echo off
rem Gran Turismo 5 Prologue - native PC port. Settings are in gt5p.ini next to this file.
rem Save data goes to data\ in this folder; game.log is rewritten on every start.
cd /d "%~dp0"
"%~dp0gt5p.exe" --play %* > game.log 2>&1
if errorlevel 1 (
  echo The game stopped with an error. See game.log in this folder.
  pause
)
