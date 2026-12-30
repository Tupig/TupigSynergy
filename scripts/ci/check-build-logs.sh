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
#
# ---------------------------------------------------------------------------
# Scope: the project's own steps, not the toolchain it builds from source.
#
# macOS builds Qt from the in-repository source archives inside the
# "install-dependencies" step. That work compiles and configures third-party
# code whose warnings this repository cannot fix:
#
#   * qttranslations names eleven sibling modules in its own CMakeLists and
#     warns once per module that is absent. This repository builds three.
#   * qtbase calls EventKit entry points that Apple deprecated in macOS 14.
#   * Apple's hdiutil reports udifrez as deprecated when the DMG license is
#     attached.
#
# Reporting those as this project's failures would say the opposite of the
# truth: the log would be red no matter what the project's own code does, and
# the reader would learn to ignore the gate. So the scan skips the steps that
# only build third-party inputs, and keeps every step where this repository's
# own sources are compiled, linked, packaged and verified.
#
# The skip is by step, not by pattern: a warning in our own Configure or Build
# step is still a failure, and the skip list below is deliberately short. When
# Qt becomes a prebuilt input again, drop the entry.
# ---------------------------------------------------------------------------

# Log regions that hold third-party build output only. GitHub marks each run
# step inside a composite action with "##[start-action display=<name>;id=...]"
# and "##[end-action ...]", which is a precise boundary: a YAML step name is
# not, because the Qt build runs inside a nested step of the dependency action
# and the outer group closes before the build starts.
#
# One display name per line; the region between its start-action and end-action
# is skipped.
SKIP_ACTIONS='Build Qt from the in-repository archives'

# Lines a toolchain emits about its own deprecation, which no change in this
# repository can silence. Matching is on the whole line after the runner's
# timestamp prefix, so a compiler diagnostic that merely quotes the text still
# counts as a report.
#
#   hdiutil udifrez  Apple deprecated this subcommand. It is the only way to
#                    attach the DMG license text, so the call stays and the
#                    notice is Apple's to fix.
SKIP_LINES='hdiutil: WARNING: udifrez is deprecated'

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

    # Drop the region that builds third-party inputs, bounded by the
    # start-action / end-action markers GitHub prints around each nested step.
    scoped="${WORK_DIR}/${job}.scoped.log"
    awk -v skip="${SKIP_ACTIONS}" '
        function wanted(text,   i, n, parts) {
            n = split(skip, parts, "\n")
            for (i = 1; i <= n; i++) {
                if (parts[i] != "" && index(text, parts[i]) > 0) return 1
            }
            return 0
        }
        BEGIN { skipping = 0 }
        /##\[start-action display=/ {
            if (!skipping) {
                line = $0
                sub(/^.*##\[start-action display=/, "", line)
                sub(/;id=.*$/, "", line)
                if (wanted(line)) { skipping = 1; next }
            }
        }
        /##\[end-action / {
            if (skipping) { skipping = 0; next }
        }
        skipping { next }
        { print }
    ' "${filtered}" >"${scoped}"

    # Remove the notices a third-party tool prints about its own deprecation
    # before the scan, so they cannot stand in for a report about our code.
    # The comparison is on the message alone: every log line carries a
    # "<timestamp> " prefix, and matching the whole line is what keeps a
    # compiler diagnostic that quotes the same words from being dropped.
    if [ -n "${SKIP_LINES}" ]; then
        while IFS= read -r skip_line; do
            [ -z "${skip_line}" ] && continue
            awk -v message="${skip_line}" '
                {
                    body = $0
                    sub(/^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9:.]+Z /, "", body)
                    if (body != message) print
                }
            ' "${scoped}" >"${scoped}.next"
            mv "${scoped}.next" "${scoped}"
        done <<<"${SKIP_LINES}"
    fi

    # grep stops after the first 40 matches instead of being cut off by a
    # pipe, so a report longer than that still counts as a report.
    grep_status=0
    hits="$(grep -aEm 40 "${PATTERNS}" "${scoped}")" || grep_status=$?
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
