@echo off
set JAVA_HOME=C:\Program Files\Java\jdk-25.0.5.0.3
set W=E:\Games\PS3 Dump\GranTurismo5Prologue\work
call "%W%\tools\ghidra_12.2_PUBLIC\support\analyzeHeadless.bat" "%W%\ghidra_proj" GT5P -process EMAIN.elf -noanalysis -readOnly -scriptPath "%W%\tools\ghidra_scripts" -postScript ExportAll.java "%W%\ghidra_export" %1 > "%W%\ghidra_decomp_all.log" 2>&1
