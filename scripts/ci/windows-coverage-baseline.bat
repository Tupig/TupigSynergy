@echo off
rem SPDX-License-Identifier: MIT
setlocal EnableExtensions EnableDelayedExpansion
if not defined SYNERGY_CI_VCPKG_CONFIG exit /b 1
set "MSI_SESSION=OFF"
if /i "%~1"=="msi-session" set "MSI_SESSION=ON"
if not defined SYNERGY_CI_QT_NOTICES exit /b 1
if not defined SYNERGY_CI_QT_NOTICES_SHA256 exit /b 1
if not exist build-coverage mkdir build-coverage || exit /b 1
if not exist build-coverage\coverage mkdir build-coverage\coverage || exit /b 1
set "CLANGCL="
for /f "delims=" %%C in ('where clang-cl') do if not defined CLANGCL set "CLANGCL=%%C"
if not defined CLANGCL exit /b 1
rem Use the SDK manifest tool for EXEs with a custom manifest.
set "SDK_MT="
for /f "delims=" %%M in ('where mt.exe') do if not defined SDK_MT set "SDK_MT=%%M"
if not defined SDK_MT exit /b 1
set "RESOURCE_DIR="
for /f "delims=" %%R in ('"!CLANGCL!" /clang:-print-resource-dir') do if not defined RESOURCE_DIR set "RESOURCE_DIR=%%R"
if not defined RESOURCE_DIR exit /b 1
if not exist "!RESOURCE_DIR!\lib\windows\clang_rt.profile-x86_64.lib" exit /b 1
set "LIB=!RESOURCE_DIR!\lib\windows;%LIB%"
for %%D in ("!CLANGCL!") do set "LLVM_BIN=%%~dpD"
if not exist "!LLVM_BIN!llvm-profdata.exe" exit /b 1
if not exist "!LLVM_BIN!llvm-cov.exe" exit /b 1
"!CLANGCL!" --version > build-coverage\coverage\tool-versions.txt || exit /b 1
"!LLVM_BIN!llvm-profdata.exe" --version >> build-coverage\coverage\tool-versions.txt || exit /b 1
"!LLVM_BIN!llvm-cov.exe" --version >> build-coverage\coverage\tool-versions.txt || exit /b 1
>>build-coverage\coverage\tool-versions.txt echo Manifest tool: "!SDK_MT!"
for /f "tokens=1,2,3" %%A in ("%SYNERGY_CI_VCPKG_CONFIG%") do (
  set "VCPKG_TOOLCHAIN=%%A"
  set "VCPKG_TRIPLET=%%B"
  set "VCPKG_MANIFEST=%%C"
)
if not defined VCPKG_TOOLCHAIN exit /b 1
cmake -S . -B build-coverage -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DSKIP_BUILD_TESTS=ON -DSYNERGY_ENABLE_INTERACTIVE_TESTS=OFF -DSYNERGY_ENABLE_LTO=OFF -DSYNERGY_MSI_SESSION_COVERAGE=!MSI_SESSION! -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DSYNERGY_CI_QT_NOTICES="%SYNERGY_CI_QT_NOTICES%" -DSYNERGY_CI_QT_NOTICES_SHA256="%SYNERGY_CI_QT_NOTICES_SHA256%" -DCMAKE_C_COMPILER="!CLANGCL!" -DCMAKE_CXX_COMPILER="!CLANGCL!" "-DCMAKE_MT:FILEPATH=!SDK_MT!" -DCMAKE_EXE_LINKER_FLAGS="clang_rt.profile-x86_64.lib" -DCMAKE_SHARED_LINKER_FLAGS="clang_rt.profile-x86_64.lib" -DCMAKE_MODULE_LINKER_FLAGS="clang_rt.profile-x86_64.lib" -DCMAKE_C_FLAGS="/clang:-fprofile-instr-generate /clang:-fcoverage-mapping" -DCMAKE_CXX_FLAGS="/EHsc /clang:-fprofile-instr-generate /clang:-fcoverage-mapping /clang:-Wno-error=cast-function-type-mismatch /clang:-Wno-error=braced-scalar-init" !VCPKG_TOOLCHAIN! !VCPKG_TRIPLET! !VCPKG_MANIFEST! > build-coverage\coverage\configure.txt 2>&1 || exit /b 1
if /i "%~1"=="object-probe" goto :object_probe
if /i "%~1"=="core-entry-probe" goto :core_entry_probe
rem Use the runner's separate LLVM distribution for COFF section alignment.
rem Keep clang-cl and llvm-profdata from the same installation for raw profiles.
set "COV_READER=%ProgramFiles%\LLVM\bin\llvm-cov.exe"
if not exist "!COV_READER!" exit /b 1
"!COV_READER!" --version > build-coverage\coverage\reader-version.txt || exit /b 1
findstr /r /c:"LLVM version 2[0-9]\." build-coverage\coverage\reader-version.txt >nul || exit /b 1
cmake --build build-coverage --parallel 4 -- -k 0 > build-coverage\coverage\build.txt 2>&1 || exit /b 1
if /i "!MSI_SESSION!"=="ON" goto :msi_session
set "QT_QPA_FONTDIR=%SystemRoot%\Fonts"
set "QT_QPA_PLATFORM=windows"
set "QT_STYLE_OVERRIDE=fusion"
set "LIB=!RESOURCE_DIR!\lib\windows;%LIB%"
set "LLVM_PROFILE_FILE=%CD%\build-coverage\coverage\native-%%p-%%m.profraw"
ctest --test-dir build-coverage\src\unittests --build-config RelWithDebInfo --output-on-failure --no-tests=error --output-junit "%CD%\build-coverage\coverage\ctest.xml" > build-coverage\coverage\ctest.txt 2>&1
set TEST_STATUS=%ERRORLEVEL%
cmake "-DCOVERAGE_BUILD=%CD%/build-coverage" -P scripts/ci/windows-coverage-entry.cmake > build-coverage\coverage\product-entry.txt 2>&1
set ENTRY_STATUS=%ERRORLEVEL%
>build-coverage\coverage\profiles.rsp type nul
for %%P in (build-coverage\coverage\native-*.profraw) do if exist "%%~fP" echo "%%~fP">>build-coverage\coverage\profiles.rsp
"!LLVM_BIN!llvm-profdata.exe" merge -sparse @build-coverage\coverage\profiles.rsp -o build-coverage\coverage\merged.profdata > build-coverage\coverage\profdata.txt 2>&1 || exit /b 1
set "PROFILE_STATUS=0"
rem Preserve evidence even when one executed suite did not write counters.
for %%T in (IpcServerTests ServerProxyTests ServerTests) do (
  "!LLVM_BIN!llvm-profdata.exe" show --function=@%%T@@ build-coverage\coverage\merged.profdata > build-coverage\coverage\profile-%%T.txt 2>&1 || exit /b 1
  findstr /l /c:"@%%T@@" build-coverage\coverage\profile-%%T.txt >nul || set "PROFILE_STATUS=1"
)
set "ENTRY_COUNT=0"
>build-coverage\coverage\entry-profiles.rsp echo "%CD%\build-coverage\coverage\tests-only.profdata"
for %%P in (build-coverage\coverage\entry-*.profraw) do if exist "%%~fP" (
  echo "%%~fP">>build-coverage\coverage\entry-profiles.rsp
  set /a ENTRY_COUNT+=1
)
if !ENTRY_COUNT! GTR 0 (
  copy /y build-coverage\coverage\merged.profdata build-coverage\coverage\tests-only.profdata >nul || exit /b 1
  "!LLVM_BIN!llvm-profdata.exe" merge -sparse @build-coverage\coverage\entry-profiles.rsp -o build-coverage\coverage\merged.profdata > build-coverage\coverage\merged-entry.txt 2>&1 || exit /b 1
)
>build-coverage\coverage\objects.rsp type nul
rem Enumerate production compiler objects; archives may corrupt COFF coverage section boundaries.
for /r build-coverage\src\apps %%B in (*.obj) do if exist "%%~fB" echo -object="%%~fB">>build-coverage\coverage\objects.rsp
for /r build-coverage\src\lib %%B in (*.obj) do if exist "%%~fB" echo -object="%%~fB">>build-coverage\coverage\objects.rsp
set "MSI_ACTION_OBJECT=%CD%\build-coverage\deploy\CMakeFiles\SynergyInstallRoot.dir\windows\SynergyInstallRoot.cpp.obj"
if not exist "!MSI_ACTION_OBJECT!" (
  echo ERROR: Missing product MSI custom action object: "!MSI_ACTION_OBJECT!".
  exit /b 1
)
>>build-coverage\coverage\objects.rsp echo -object="!MSI_ACTION_OBJECT!"
(
  echo only_zero_coverage_input
  echo 0
  echo 1
  echo 0
)>build-coverage\coverage\zero.proftext
"!LLVM_BIN!llvm-profdata.exe" merge build-coverage\coverage\zero.proftext -o build-coverage\coverage\zero.profdata > build-coverage\coverage\zero-profdata.txt 2>&1 || exit /b 1
"!COV_READER!" export --format=lcov @build-coverage\coverage\objects.rsp -instr-profile=build-coverage\coverage\zero.profdata > build-coverage\coverage\coverage-zero.lcov 2>build-coverage\coverage\coverage-zero.txt || exit /b 1
if !ENTRY_COUNT! GTR 0 (
  "!COV_READER!" export --format=lcov @build-coverage\coverage\objects.rsp -instr-profile=build-coverage\coverage\tests-only.profdata > build-coverage\coverage\coverage-tests-only.lcov 2>build-coverage\coverage\coverage-tests-only.txt || exit /b 1
)
"!COV_READER!" export --format=lcov @build-coverage\coverage\objects.rsp -instr-profile=build-coverage\coverage\merged.profdata > build-coverage\coverage\coverage-executed.lcov 2>build-coverage\coverage\coverage-executed.txt || exit /b 1
"!COV_READER!" export --summary-only @build-coverage\coverage\objects.rsp -instr-profile=build-coverage\coverage\merged.profdata > build-coverage\coverage\coverage.json 2>build-coverage\coverage\coverage.txt || exit /b 1
"!COV_READER!" export --summary-only --dump @build-coverage\coverage\objects.rsp -instr-profile=build-coverage\coverage\merged.profdata >nul 2>build-coverage\coverage\coverage-mapping-diagnostics.txt || exit /b 1
findstr /i /c:"Unicode.cpp" build-coverage\coverage\coverage.json >nul || exit /b 1
rem Collect per-object evidence without changing the existing baseline result.
cmake "-DCOVERAGE_BUILD=%CD%/build-coverage" "-DCOV_READER=!COV_READER!" "-DENTRY_COUNT=!ENTRY_COUNT!" "-DPROFILE_TOOL=!LLVM_BIN!llvm-profdata.exe" -P "%~dp0windows-coverage-objects.cmake" > build-coverage\coverage\object-lcov.txt 2>&1
if errorlevel 1 (
  echo ERROR: Per-object LCOV evidence is incomplete. See build-coverage\coverage\object-lcov.txt.
  exit /b 1
)
if not "%TEST_STATUS%"=="0" exit /b %TEST_STATUS%
if not "%ENTRY_STATUS%"=="0" exit /b %ENTRY_STATUS%
if not "%PROFILE_STATUS%"=="0" exit /b %PROFILE_STATUS%
exit /b 0

:msi_session
rem Create a real but disposable diagnostic MSI with the instrumented DLL.
cpack --config build-coverage\CPackConfig.cmake -G WIX -C RelWithDebInfo -B build-coverage > build-coverage\coverage\msi-package.txt 2>&1 || exit /b 1
call "%~dp0verify-msi-install-layout.bat" --disposable build-coverage "%ProgramFiles%\TuPig Synergy MSI Coverage Test" build-coverage\coverage\msi-session > build-coverage\coverage\msi-session.txt 2>&1
set "MSI_LIFECYCLE_STATUS=!ERRORLEVEL!"
set "MSI_OBJECT=%CD%\build-coverage\deploy\CMakeFiles\SynergyInstallRoot.dir\windows\SynergyInstallRoot.cpp.obj"
if not exist "!MSI_OBJECT!" exit /b 1
>build-coverage\coverage\msi-profiles.txt type nul
for %%P in (build-coverage\coverage\entry-msi-*.profraw) do if exist "%%~fP" echo "%%~fP">>build-coverage\coverage\msi-profiles.txt
"!LLVM_BIN!llvm-profdata.exe" merge -sparse @build-coverage\coverage\msi-profiles.txt -o build-coverage\coverage\msi-session.profdata > build-coverage\coverage\msi-profdata.txt 2>&1 || exit /b 1
"!COV_READER!" export --format=lcov "-object=!MSI_OBJECT!" -instr-profile=build-coverage\coverage\msi-session.profdata > build-coverage\coverage\msi-session.lcov 2>build-coverage\coverage\msi-lcov-diagnostics.txt || exit /b 1
findstr /r /c:"^FNDA:[1-9][0-9]*,SynergyResolveInstallRoot$" build-coverage\coverage\msi-session.lcov || exit /b 1
findstr /r /c:"^FNDA:[1-9][0-9]*,SynergyGuardInstallRoot$" build-coverage\coverage\msi-session.lcov || exit /b 1
exit /b !MSI_LIFECYCLE_STATUS!

:core_entry_probe
cmake --build build-coverage --target synergy-core --parallel 4 --verbose > build-coverage\coverage\build.txt 2>&1 || exit /b 1
set "QT_QPA_PLATFORM=windows"
set "QT_STYLE_OVERRIDE=fusion"
cmake "-DCOVERAGE_BUILD=%CD%/build-coverage" -DCORE_ONLY=ON -P scripts/ci/windows-coverage-entry.cmake > build-coverage\coverage\product-entry.txt 2>&1
set ENTRY_STATUS=%ERRORLEVEL%
"%SystemRoot%\System32\wevtutil.exe" qe Application "/q:*[System[Provider[@Name='SideBySide']]]" /rd:true /c:8 /f:text > build-coverage\coverage\loader-events.txt 2>&1
exit /b %ENTRY_STATUS%

:object_probe
set "PROBE_DIR=build-coverage\coverage"
set "PROBE_TARGET=src/lib/arch/CMakeFiles/arch.dir/win32/ArchLogWindows.cpp.obj"
cmake --build build-coverage --target "!PROBE_TARGET!" > "!PROBE_DIR!\build.txt" 2>&1 || exit /b 1
copy /y "build-coverage\!PROBE_TARGET:/=\!" "!PROBE_DIR!\ArchLogWindows.obj" >nul || exit /b 1
(
  echo int branch^(int value^) { return value ^> 10 ? value + 1 : value - 1; }
  echo int leaf^(int value^) { return value + 9; }
)> "!PROBE_DIR!\fixture.cpp"
"!CLANGCL!" /nologo /c /O2 /Zi /clang:-fprofile-instr-generate /clang:-fcoverage-mapping /Fo"!PROBE_DIR!\fixture.obj" /Fd"!PROBE_DIR!\fixture.pdb" "!PROBE_DIR!\fixture.cpp" > "!PROBE_DIR!\fixture-build.txt" 2>&1 || exit /b 1
(
  echo only_zero_coverage_input
  echo 0
  echo 1
  echo 0
)> "!PROBE_DIR!\zero.proftext"
"!LLVM_BIN!llvm-profdata.exe" merge "!PROBE_DIR!\zero.proftext" -o "!PROBE_DIR!\zero.profdata" > "!PROBE_DIR!\zero-profdata.txt" 2>&1 || exit /b 1
>"!PROBE_DIR!\objects.rsp" echo -object="%CD%\!PROBE_DIR!\ArchLogWindows.obj"
call :probe_cov fixture "!PROBE_DIR!\fixture.obj"
call :probe_cov direct "!PROBE_DIR!\ArchLogWindows.obj"
call :probe_cov response @"!PROBE_DIR!\objects.rsp"
exit /b 0

:probe_cov
"!LLVM_BIN!llvm-cov.exe" export --format=lcov %2 -instr-profile="!PROBE_DIR!\zero.profdata" > "!PROBE_DIR!\%1.lcov" 2> "!PROBE_DIR!\%1.txt"
>> "!PROBE_DIR!\export-status.txt" echo %1 !ERRORLEVEL!
exit /b 0
