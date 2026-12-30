#!/usr/bin/env bash
# SPDX-FileCopyrightText: (C) 2026 TuPig
# SPDX-License-Identifier: MIT
#
# 从仓库内的源码归档构建 macOS 用的 Qt。
#
# 为什么不入库展开树：完整 SDK 里有三个文件超过仓库主机的单文件上限
# （两个 QML 静态库和一个 qdoc 工具）。剔减会留下引用缺失文件的 CMake
# 元数据，等于交付一棵自称完整、实际残缺的树。从源码只构建本项目用到的
# 四个子模块，既没有超限文件，元数据也是自洽的：
#
#   qtbase         Core Gui Widgets Network DBus Xml、插件、macdeployqt
#   qtsvg          Svg 与图标引擎插件
#   qttools        LinguistTools（lupdate/lrelease/lconvert/lcheck）
#   qttranslations 内置对话框的 qt_*.qm
#
# 不构建 qtdeclarative：它是 qttools 的可选依赖，不构建时 qdoc 的特性
# 条件不满足，qdoc 与两个 QML 静态库自然不进入产物。
#
# 用法：scripts/ci/build-qt-macos.sh <输出前缀> [--jobs N]

set -euo pipefail

if [ $# -lt 1 ]; then
  echo "usage: $0 <install-prefix> [--jobs N]" >&2
  exit 2
fi

prefix="$1"
shift
jobs="$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"
while [ $# -gt 0 ]; do
  case "$1" in
    --jobs)
      jobs="$2"
      shift 2
      ;;
    *)
      echo "error: unknown option $1" >&2
      exit 2
      ;;
  esac
done

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
sources="${repo_root}/third_party/sources/qt"
version="6.11.3"
work="${prefix}.build"

# 部署目标必须 ≤14：qtbase 的 cocoa 平台插件在 15.0 及以上无条件 FATAL
# （它使用的 QCocoaScreen API 在 15.0 被移除）。项目自身的 15.0 目标仍成立，
# 因为应用的最低版本高于 Qt 的最低版本是允许的。
deployment_target="14.0"

# 归档的摘要由台账校验；这里只确认文件在位。
for module in qtbase qtsvg qttools qttranslations; do
  archive="${sources}/${module}-everywhere-src-${version}.tar.xz"
  if [ ! -f "${archive}" ]; then
    echo "::error::the Qt source archive is missing: ${archive}" >&2
    exit 1
  fi
done

mkdir -p "${work}/src" "${prefix}"

for module in qtbase qtsvg qttools qttranslations; do
  archive="${sources}/${module}-everywhere-src-${version}.tar.xz"
  if [ ! -d "${work}/src/${module}-everywhere-src-${version}" ]; then
    tar -xf "${archive}" -C "${work}/src"
  fi
done

# Qt 的跨模块构建按「同级目录名就是模块名」去找源码，例如 qttranslations
# 会去 ../qtbase 找翻译源。我们的目录带版本后缀，所以补一组不带版本名的
# 符号链接，否则它会把翻译目标整个跳过、产物里没有 qt_*.qm。
for module in qtbase qtsvg qttools qttranslations; do
  link="${work}/src/${module}"
  if [ ! -e "${link}" ]; then
    ln -s "${module}-everywhere-src-${version}" "${link}"
  fi
done

common=(
  -G Ninja
  -DCMAKE_BUILD_TYPE=Release
  -DCMAKE_INSTALL_PREFIX="${prefix}"
  -DCMAKE_OSX_ARCHITECTURES=arm64
  -DCMAKE_OSX_DEPLOYMENT_TARGET="${deployment_target}"
  # 测试与示例不构建。
  -DQT_BUILD_TESTS=OFF
  -DQT_BUILD_EXAMPLES=OFF
)

echo "=== qtbase ==="
cmake -S "${work}/src/qtbase-everywhere-src-${version}" -B "${work}/build-qtbase" \
  "${common[@]}"
cmake --build "${work}/build-qtbase" --parallel "${jobs}"
cmake --install "${work}/build-qtbase"

for module in qtsvg qttools; do
  echo "=== ${module} ==="
  cmake -S "${work}/src/${module}-everywhere-src-${version}" -B "${work}/build-${module}" \
    "${common[@]}" -DCMAKE_PREFIX_PATH="${prefix}"
  cmake --build "${work}/build-${module}" --parallel "${jobs}"
  cmake --install "${work}/build-${module}"
done

# qttranslations 的 CMakeLists 里写死了一张模块清单（qtbase、qtdeclarative、
# qtmultimedia、qtconnectivity、qtlocation、qtwebsockets、qtserialport、
# qtwebengine），逐个去 ../<模块>/src 找源串。本方案只建四个模块，其余模块
# 的目录不存在，它每缺一个就 message(WARNING) 一次。那些警告说的正是「这个
# 仓库没有那个模块」，不是配置错误；要消掉它们只能把整套 Qt 都拉下来。
#
# 项目自身只用到 qtbase_<lang>.qm（见 src/translations/CMakeLists.txt），
# 其余模块的翻译用不到。这一步只为产出 qtbase 的语言包。
echo "=== qttranslations ==="
cmake -S "${work}/src/qttranslations-everywhere-src-${version}" -B "${work}/build-qttranslations" \
  "${common[@]}" -DCMAKE_PREFIX_PATH="${prefix}"
cmake --build "${work}/build-qttranslations" --parallel "${jobs}"
cmake --install "${work}/build-qttranslations"

# 源码安装不输出 Qt 的许可正文，而打包步骤要求 SDK 根目录带许可文本。
# 从同一批已校验的归档里取 qtbase 的 LICENSES/（其余三个模块的许可是它的
# 子集），连同 qtbase 的许可规则与 REUSE 声明一起放进前缀顶层。
licenses_src="${work}/src/qtbase-everywhere-src-${version}/LICENSES"
if [ ! -d "${licenses_src}" ]; then
  echo "::error::the Qt 6.11.3 archive carries no LICENSES directory" >&2
  exit 1
fi
cp -R "${licenses_src}" "${prefix}/LICENSES"
for extra in licenseRule.json REUSE.toml; do
  source_file="${work}/src/qtbase-everywhere-src-${version}/${extra}"
  if [ -f "${source_file}" ]; then
    cp "${source_file}" "${prefix}/${extra}"
  fi
done

echo "=== 完成：${prefix} ==="
