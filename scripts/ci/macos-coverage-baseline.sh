#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Reproducibly collect native macOS arm64 C/C++/Objective-C line coverage.
set -euo pipefail

build_dir=${1:-build-coverage}
coverage_dir="$build_dir/coverage"
mkdir -p "$coverage_dir/profiles"

profdata=$(xcrun --find llvm-profdata)
cov=$(xcrun --find llvm-cov)
objdump=$(xcrun --find llvm-objdump)
clang=$(xcrun --find clang)
cxx=$(xcrun --find clang++)
for tool in "$profdata" "$cov" "$objdump" "$clang" "$cxx"; do
  test -x "$tool"
done

{
  git rev-parse HEAD HEAD^{tree}
  git status --porcelain=v1 --untracked-files=no
  "$clang" --version
  "$profdata" --version
  "$cov" --version
  "$objdump" --version
  xcodebuild -version
} > "$coverage_dir/toolchain-and-checkout.txt"

if test -n "$(git status --porcelain=v1 --untracked-files=no)"; then
  echo "coverage checkout must not contain tracked modifications" >&2
  exit 1
fi

flags='-fprofile-instr-generate -fcoverage-mapping'
openssl_root=$(brew --prefix openssl@3)
cmake -S . -B "$build_dir" -G Ninja \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DSKIP_BUILD_TESTS=ON \
  -DSYNERGY_ENABLE_INTERACTIVE_TESTS=OFF \
  -DSYNERGY_ENABLE_LTO=OFF \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 \
  -DCMAKE_C_COMPILER="$clang" \
  -DCMAKE_CXX_COMPILER="$cxx" \
  -DCMAKE_OBJC_COMPILER="$clang" \
  -DCMAKE_OBJCXX_COMPILER="$cxx" \
  -DCMAKE_C_FLAGS="$flags" \
  -DCMAKE_CXX_FLAGS="$flags" \
  -DCMAKE_OBJC_FLAGS="$flags" \
  -DCMAKE_OBJCXX_FLAGS="$flags" \
  -DCMAKE_EXE_LINKER_FLAGS='-fprofile-instr-generate' \
  -DCMAKE_SHARED_LINKER_FLAGS='-fprofile-instr-generate' \
  -DOPENSSL_ROOT_DIR="$openssl_root" \
  -DSYNERGY_CI_QT_NOTICES="${SYNERGY_CI_QT_NOTICES:?}" \
  -DSYNERGY_CI_QT_NOTICES_SHA256="${SYNERGY_CI_QT_NOTICES_SHA256:?}" \
  > "$coverage_dir/configure.log" 2>&1

cmake --build "$build_dir" --parallel 4 > "$coverage_dir/build.log" 2>&1

export QT_QPA_PLATFORM=cocoa
# The coverage probe runs the unbundled build-tree GUI/core before CPack's
# macdeployqt step. The CI Qt distribution is shared, so give dyld only this
# probe process tree the framework root already selected by the dependency action.
export DYLD_FRAMEWORK_PATH="${QT_ROOT_DIR:?}/lib${DYLD_FRAMEWORK_PATH:+:$DYLD_FRAMEWORK_PATH}"
export LLVM_PROFILE_FILE="$PWD/$coverage_dir/profiles/test-%p-%m.profraw"
ctest --test-dir "$build_dir/src/unittests" --build-config RelWithDebInfo \
  --output-on-failure --no-tests=error --output-junit "$PWD/$coverage_dir/ctest.xml" \
  > "$coverage_dir/ctest.log" 2>&1

if test -f "$build_dir/src/unittests/Testing/Temporary/LastTest.log"; then
  cp "$build_dir/src/unittests/Testing/Temporary/LastTest.log" "$coverage_dir/ctest-LastTest.log"
fi

cmake -DCOVERAGE_BUILD="$PWD/$build_dir" -DCOVERAGE_OUTPUT="$PWD/$coverage_dir" \
  -P scripts/ci/macos-coverage-entry.cmake > "$coverage_dir/entry.log" 2>&1

python3 scripts/ci/macos-coverage-objects.py \
  --root "$PWD" --build "$PWD/$build_dir" --coverage "$PWD/$coverage_dir" \
  --profdata "$profdata" --cov "$cov" --objdump "$objdump" > "$coverage_dir/measure.log" 2>&1
