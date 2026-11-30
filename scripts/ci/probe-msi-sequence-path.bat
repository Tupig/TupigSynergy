@echo off
setlocal EnableExtensions DisableDelayedExpansion
if "%~1"=="" exit /b 2
set "repo=%~dp0..\.."
for %%D in ("%repo%") do set "repo=%%~fD"
set "input=%~f1"
set "input_mixed=%input:\=/%"
set "test_root=%repo%\build\msi-sequence-probe"
set "report=%test_root%\report"
if exist "%test_root%" exit /b 2
mkdir "%report%" || exit /b 1
set "tool=%test_root%\SynergyMsiSequenceExport.exe"
set "expected=de9367151620e2ebf807e191ea06fbdf155b4e752fba2147b2731b17d5f74a14"

cmake -E sha256sum "%input%" > "%report%\input-before.txt" || exit /b 1
findstr /i /l /b /c:"%expected% " "%report%\input-before.txt" > nul || exit /b 1
cl /nologo /EHsc /std:c++20 /W4 /WX /MT /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /Fo"%test_root%\sequence.obj" /Fe"%tool%" "%repo%\deploy\windows\SynergyMsiSequenceExport.cpp" msi.lib > "%report%\build.log" 2>&1
if errorlevel 1 (
  type "%report%\build.log"
  exit /b 1
)

call :run_case native-both "%input%" native || exit /b 1
call :run_case mixed-input "%input_mixed%" native || exit /b 1
call :run_case mixed-output "%input%" mixed || exit /b 1
call :run_case mixed-both "%input_mixed%" mixed || exit /b 1
cmake -E sha256sum "%input%" > "%report%\input-after.txt" || exit /b 1
fc /b "%report%\input-before.txt" "%report%\input-after.txt" || exit /b 1
type "%report%\results.txt"
findstr /x /l /c:"native-both=0" "%report%\results.txt" > nul || exit /b 1
findstr /b /l /c:"InstallExecuteSequence" "%report%\native-both with spaces\InstallExecuteSequence.idt" > nul || exit /b 1
exit /b 0

:run_case
set "output=%report%\%~1 with spaces"
mkdir "%output%" || exit /b 1
set "arg=%output%"
if "%~3"=="mixed" set "arg=%output:\=/%"
"%tool%" "%~2" "%arg%" > "%report%\%~1-tool.log" 2>&1
set "result=%ERRORLEVEL%"
>> "%report%\results.txt" echo %~1=%result%
if not "%result%"=="0" exit /b 0
if not exist "%output%\InstallExecuteSequence.idt" exit /b 1
if exist "%report%\native-both with spaces\InstallExecuteSequence.idt" (
  fc /b "%report%\native-both with spaces\InstallExecuteSequence.idt" "%output%\InstallExecuteSequence.idt" > nul || exit /b 1
)
exit /b 0
