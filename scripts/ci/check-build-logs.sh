#!/usr/bin/env bash
# ============================================================================
#  scripts/ci/check-build-logs.sh
#
#  Fails when a successful job logged a warning or an error.
#
#  A green job only says the step returned zero. A compiler warning, a CMake
#  policy notice or a package manager complaint still reaches the log, and a
#  reader who trusts "green" then misses it. This gate reads the logs of the
#  jobs the workflow ran and refuses the run when any of them reports
#  something that should have been fixed.
#
#  The scan is deliberately narrow. It looks for the shapes a toolchain uses
#  to report a problem, not for the word "warning" anywhere, because build
#  scripts legitimately print sentences that contain it.
#
#  Usage: scripts/ci/check-build-logs.sh <run-id> <job-name>...
# ============================================================================

set -euo pipefail

RUN_ID="${1:-}"
if [ -z "${RUN_ID}" ]; then
    echo "[ERROR] usage: $0 <run-id> <job-name>..." >&2
    exit 1
fi
shift

if [ "$#" -eq 0 ]; then
    echo "[ERROR] no job named; nothing to scan" >&2
    exit 1
fi

if ! command -v gh >/dev/null 2>&1; then
    echo "[ERROR] gh not found in PATH." >&2
    exit 1
fi

REPO="${GITHUB_REPOSITORY:-}"
if [ -z "${REPO}" ]; then
    echo "[ERROR] GITHUB_REPOSITORY is not set." >&2
    exit 1
fi

WORK_DIR="$(mktemp -d)"
trap 'rm -rf "${WORK_DIR}"' EXIT

# ---------------------------------------------------------------------------
# The shapes a toolchain uses to report a problem. A tool that reports with a
# different spelling has to be added here; the gate cannot guess it.
#
#   compiler-warning  "<file>:<line>:<col>: warning: <text>" (clang)
#   gnu-warning       "<file>:<line>: warning: <text>"       (gcc and mingw)
#   msvc-warning      "<file>(<line>,<col>): warning C####:" (MSVC)
#   link-warning      "warning: <text>" on a line of its own   (linkers)
#   cmake-warning     "CMake Warning at <file>:<line>"      (also "(dev)")
#   compiler-error    "<file>:<line>:<col>: error: <text>"  (clang and gcc)
#   msvc-error        "<file>(<line>,<col>): error C####:"   (MSVC)
#   link-error        "<file> : error LNK####: <text>"       (linkers)
#   fatal-error       "fatal error: <text>"
#
# The error shapes require a path, a line number or an error code in front of
# them, so a tool that echoes a configuration value such as "expect-error:
# false" is not mistaken for a report.
# ---------------------------------------------------------------------------
PATTERNS='[^[:space:]]+:[[:space:]]*[0-9]+:[[:space:]]*[0-9]+:[[:space:]]*(warning|error):|[^[:space:]]+:[[:space:]]*[0-9]+:[[:space:]]*(warning|error):|\([0-9]+,[0-9]+\):[[:space:]]*(warning|error)[[:space:]]+[A-Z]+[0-9]+:|(warning|WARNING)[[:space:]]*:|CMake Warning|error +[A-Z]+[0-9]+:|fatal error:|: error:'

# Warnings are not excluded: missing checksums and other diagnostics must be
# reported and addressed at their source.

status=0
for job in "$@"; do
    # Jobs can span multiple pages. Resolve the first matching job without
    # interpolating its name into a jq expression.
    job_ids="$(gh api --paginate "repos/${REPO}/actions/runs/${RUN_ID}/jobs?per_page=100" \
        --jq '.jobs[] | [.name, (.id | tostring)] | @tsv')"
    job_id="$(printf '%s\n' "${job_ids}" | awk -F '\t' -v wanted="${job}" \
        '$1 == wanted && !found { id=$2; found=1 } END { if (found) print id }')"
    if [ -z "${job_id}" ]; then
        echo "[ERROR] job '${job}' is not part of run ${RUN_ID}" >&2
        status=1
        continue
    fi
    log="${WORK_DIR}/${job}.log"
    if ! gh api --allow-escape-sequences "repos/${REPO}/actions/jobs/${job_id}/logs" >"${log}" 2>/dev/null; then
        echo "[ERROR] could not read the log of job '${job}'" >&2
        status=1
        continue
    fi
    if [ ! -s "${log}" ]; then
        echo "[ERROR] the log of job '${job}' is empty" >&2
        status=1
        continue
    fi
    filtered="${WORK_DIR}/${job}.filtered.log"
    # Strip ANSI colour codes rather than discarding coloured lines: compiler
    # diagnostics can be coloured too. Preserve every line for inspection.
    sed $'s/\033\\[[0-9;]*[[:alpha:]]//g' "${log}" >"${filtered}"
    # grep stops after the first 40 matches instead of being cut off by a
    # pipe, so a report longer than that still counts as a report.
    grep_status=0
    hits="$(grep -aEm 40 "${PATTERNS}" "${filtered}")" || grep_status=$?
    if [ "${grep_status}" -eq 0 ]; then
        echo "[ERROR] job '${job}' logged a warning or an error:" >&2
        printf '%s\n' "${hits}" | sed 's/^/  /' >&2
        status=1
    elif [ "${grep_status}" -eq 1 ]; then
        echo "[OK] job '${job}' logged no warning or error."
    else
        echo "[ERROR] could not scan the log of job '${job}' (grep exit ${grep_status})" >&2
        status=1
    fi
done

exit "${status}"
