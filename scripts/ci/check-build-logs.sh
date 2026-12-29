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

# Lines that mention a problem without reporting one. The gate must not trip
# on prose or on a tool's own configuration. Every entry names its source.
#
#   Failed to download checksum  aqtinstall cannot fetch the mirror checksum;
#                                the archive itself still verifies
#   This warning is for project developers  CMake's own tail on a dev warning
#   Use -Wno-dev to suppress      CMake's own tail on a dev warning
NOISE='(Note|WARNING) : Failed to download checksum|This warning is for project developers|Use -Wno-dev to suppress'

status=0
for job in "$@"; do
    job_id="$(gh api "repos/${REPO}/actions/runs/${RUN_ID}/jobs?per_page=100" \
        --jq ".jobs[] | select(.name == \"${job}\") | .id" | head -n 1)"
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
    # A line that carries an ANSI colour sequence is a step's own script
    # echoed by the runner, not the output of that script. A line like
    # `echo "::error::..."` is therefore not an error.
    #
    # grep exits 1 when it selects nothing, which is the ordinary answer
    # here, and exits above 1 when it cannot read its input. Only the
    # second kind is a failure, so the status is inspected rather than
    # discarded.
    selection_status=0
    grep -vE "${NOISE}" "${log}" | grep -av $'\033' >"${filtered}" || selection_status=$?
    if [ "${selection_status}" -gt 1 ]; then
        echo "[ERROR] could not filter the log of job '${job}' (grep exit ${selection_status})" >&2
        status=1
        continue
    fi
    # grep stops after the first 40 matches instead of being cut off by a
    # pipe, so a report longer than that still counts as a report.
    if hits="$(grep -aEm 40 "${PATTERNS}" "${filtered}")"; then
        echo "[ERROR] job '${job}' logged a warning or an error:" >&2
        echo "${hits}" | sed 's/^/  /' >&2
        status=1
    else
        echo "[OK] job '${job}' logged no warning or error."
    fi
done

exit "${status}"
