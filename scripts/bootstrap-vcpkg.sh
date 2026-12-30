#!/usr/bin/env bash
# ============================================================================
#  scripts/bootstrap-vcpkg.sh
#
#  Verifies the repository-local vcpkg in third_party/vcpkg.
#
#  Self-contained by design:
#    * no VCPKG_ROOT / no global vcpkg required
#    * the tool and the port tree ship inside the repository, so the build
#      never downloads them
#    * the pinned baseline is read from ../vcpkg.json (single source of truth)
#    * idempotent: safe to re-run
#
#  Intended for Linux and macOS. ASCII-only messages on purpose.
# ============================================================================

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
VCPKG_DIR="${REPO_ROOT}/third_party/vcpkg"
MANIFEST="${REPO_ROOT}/vcpkg.json"

echo
echo "=== vcpkg preparation ==="

# --- the tool and the port tree ship inside the repository --------------------
for required in vcpkg.exe scripts/buildsystems/vcpkg.cmake .vcpkg-root; do
    if [ ! -e "${VCPKG_DIR}/${required}" ]; then
        echo "[ERROR] third_party/vcpkg/${required} is missing."
        echo "        The repository must carry the vcpkg tool and port tree so a"
        echo "        build needs no download."
        exit 1
    fi
done

# --- read pinned baseline from vcpkg.json ------------------------------------
BASELINE="$(sed -n 's/.*"builtin-baseline"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' "${MANIFEST}" | head -n 1)"
if [ -z "${BASELINE}" ]; then
    echo "[ERROR] \"builtin-baseline\" not found in vcpkg.json"
    exit 1
fi
echo "Baseline (from vcpkg.json): ${BASELINE}"

echo "[OK] vcpkg ready: ${VCPKG_DIR}"
echo
