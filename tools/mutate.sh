#!/usr/bin/env bash
# Diff-scoped mutation testing with Mull (spec 001 FR-027, research R-04; config in
# tools/mutate.cfg). Only lines changed relative to --diff <ref> under the embedded-path
# directories are gated, so the CI deep-verify job runs in bounded time.
#
# Gate (ruling docs/OPEN-QUESTIONS.md 2026-08-29): triage, not percentage. With --diff, every
# surviving mutant on a changed line must be killed by a test or carry a label on its source
# line — `// mutant-ok(equivalent|accepted[, mutator...]): <justification>` — and the run
# fails on any unlabelled survivor. Without --diff the whole-tree kill rate is reported as a
# trend (tools/mutate_report.py) and never gates.
#
# A changed file with no function body at all (e.g. a pure abstract interface) can never
# produce a mutant; that would otherwise look identical to the "instrumentation isn't
# reaching the code" blind spot. Opt out per file with `// mutation-exempt(no-body): <why>`
# (docs/OPEN-QUESTIONS.md 2026-08-30) — reviewed like mutant-ok, just at file granularity.
# The same holds line by line and needs no marker: a diff that changes only blank lines and
# `//` comments (a PR rewriting `mutant-ok` justifications) leaves nothing a mutant can sit
# on, so zero in-scope mutants there is structural, not a blind spot (docs/OPEN-QUESTIONS.md
# 2026-09-14). Both halves of the hunk count — the added lines and the deleted ones, which
# tools/mutate_ranges.py records alongside the ranges — so a hunk that deletes a guard and
# leaves a comment in its place fails as before, as does any added line that is neither blank
# nor a `//` comment. So do the shapes that only look like comment-only, each named in
# mutate_report.py's changed_lines_all_comments: a `//` line carrying `*/` (it ends the block
# comment, and the code after it on that line is live), one ending in `\` (phase 2 splices the
# line below into it, deleting code — -Werror=comment normally stops that reaching here, but
# the check does not lean on it), one inserted after a `\`-continued line, a file containing a
# raw string literal, and a file whose hunks are all deletions, which reaches mutate_report.py
# as an empty range list with no added line to read.
#
# With the line filter ON (below) that structural case arrives as an empty REPORT DIRECTORY, not
# as a report holding zero in-scope mutants: Mull has nothing to run, prints "No mutants found"
# and writes no Elements report. mutate_report.py's earlier "no reports" rule could not tell
# that apart from a runner that never executed, so it fired first and the exemption above was
# unreachable on the path that produces it (#1151, CI run 50700274196 — a diff whose only
# in-scope change was comment text in core/core_engine.cpp). The runner loop below records which
# scope dirs' own oracle binaries said "No mutants found" and hands that to the reporter
# (--no-mutant-dirs); the exemption, unchanged, decides from there.
#
# Oracle: for every scope dir with changed files, the tests/unit binaries named test_<dir>_*
# (CMakeLists.txt omgp_add_catch_test) run under the runner. It was a hard-coded test_l3_*
# list until PR #94 (2026-08-30), the first link/ source, produced zero executed mutants and
# tripped the blind-spot rule. A changed dir with no unit binary fails before any build.
#
# Attestation (#146, ruling docs/OPEN-QUESTIONS.md 2026-09-14 "Option A — attest, never
# gate"): a diff that changes tests/unit/test_<dir>_* and NO source under <dir> has no changed
# line to gate, so it used to end at "nothing in scope" — a PR whose whole purpose is killing
# mutants was attested by nothing (observed on #142). That diff now mutates the changed tests'
# directories whole, in TREND mode, and NO FINDING of that run gates: not a survivor, not a
# malformed `mutant-ok` label, not the kill rate. All of them sit on lines the diff did not
# change, so gating on one is the Option B that ruling rejected. What still fails, here and
# in mutate_report.py, is the run failing to HAPPEN — no oracle binary for an attested dir,
# no source file under one, no Mull report, no mutant in a non-empty scope, no mutant executed
# under an attested dir (its own rule: the oracle carries sibling dirs' mutants, so a total
# over the whole scope says nothing about the dir being attested) — because an
# empty attestation reported green is a false green. That is the blind-spot rule the rest of
# this script already applies, not a gate on the PR's content: `gate=blind-spot-only` on the
# mode line says exactly that. A diff that does change a source in scope is untouched by all
# of this.
#
#   ./tools/mutate.sh --diff origin/main --require     # CI: fail if Mull is missing
#   ./tools/mutate.sh --diff HEAD~1                    # local: disclosed skip if Mull is missing
#   ./tools/mutate.sh --diff <ref> --dry-run           # print the scope and stop
#   ./tools/mutate.sh [--diff <ref>] --print-phase2-config   # print that scope's run-time mull.yml and stop
#   ./tools/mutate.sh --trend-log metrics/mutation-trend.jsonl   # whole tree, append trend
#
# Overrides: OMGP_CLANG_MAJOR, MULL_RUNNER (path), MULL_PLUGIN (path) — used to run an
# extracted (not installed) Mull package.
# Every partial path states its blind spot (CLAUDE.md working agreements).
set -euo pipefail
cd "$(dirname "$0")/.."
CFG=tools/mutate.cfg
BUILD=build/mutate

cfg() { sed -n "s/^$1 *= *//p" "$CFG" | head -1 | sed 's/ *#.*//; s/ *$//'; }
VERSION=$(cfg version)
MAX_UNLABELLED=$(cfg max_unlabelled_survivors)
CATEGORIES=$(cfg label_categories)
SCOPE_DIRS=$(cfg scope_dirs)
SOURCE_EXT=$(cfg source_ext)
TIMEOUT_MS=$(cfg timeout_ms)
GROUPS_=$(cfg groups)
# The one extension list (mutate.cfg source_ext): the diff grep, the whole-tree find and
# mutate_report.py's --source-ext are all derived from it, never restated (#141 review).
if [ -z "$SOURCE_EXT" ]; then echo "mutate: source_ext missing from $CFG" >&2; exit 2; fi
EXT_RE="\\.($(echo "$SOURCE_EXT" | tr ' ' '|'))\$"
FIND_EXT=(); for e in $SOURCE_EXT; do [ ${#FIND_EXT[@]} -gt 0 ] && FIND_EXT+=(-o); FIND_EXT+=(-name "*.$e"); done

# Physical path: Mull records the path CMake compiled from, and phase 2's includePaths
# regexes are anchored on it — a symlinked logical path would match nothing (#141 review).
ROOT=$(pwd -P)

# Run-time (phase 2) mull.yml, see "configuration is TWO-PHASE" below: what the RUNNER
# reads. `includePaths` is one regex per scope dir THE RUN TOUCHES — $1 is the changed (or
# attested) dirs; without --diff that is every scope dir holding a source — emitted in
# scope_dirs order and anchored on the physical root with every regex metacharacter in it
# escaped. This is the one line that can silently narrow what gets executed, so it is
# printable (--print-phase2-config, once the scope is known) and pinned by
# tools/refimpl/test_tooling.py without Mull present (#141 review). Until 2026-10-07 it
# listed every scope dir: the oracle binaries link every scope library, so a core/-only diff
# executed every l3/ and link/ mutant they reached and the merge then discarded the lot
# (docs/OPEN-QUESTIONS.md 2026-09-15 named the gap, 2026-10-07 the measurement: PR #871's
# test_core_discovery pass went 1592 mutants / 23m16s → 448 / 6m56s on 12 cores, the 448
# in-scope verdicts unchanged but for three Killed→Timeout flips — both are kills — per
# tools/mutate_diff_reports.py, after CI's 4 cores had hit the job's 45-minute budget).
phase2_config() {
  local root_re dirs
  root_re=$(printf '%s' "$ROOT" | sed 's/[][\.*^$+?(){}|\\]/\\&/g')
  dirs=" $(echo "$1" | tr '\n' ' ') "
  echo "mutators:"; for g in $GROUPS_; do echo "  - $g"; done   # as phase 1; every pre-#141 run carried it here and ran, so the runner tolerates it — kept so phase 2 differs from phase 1 by includePaths alone (#141 review)
  echo "timeout: $TIMEOUT_MS"
  echo "quiet: true"
  echo "includePaths:"
  for d in $SCOPE_DIRS; do
    case "$dirs" in *" $d "*) echo "  - ^$root_re/$d/.*" ;; esac
  done
  # Mull's incremental mode (mutate.cfg's header: gitDiffRef + gitProjectRoot), which restricts
  # execution to mutants on lines the diff CHANGED — exactly the set the merge below keeps, so
  # it stops the runner doing work whose verdict is then discarded. MEASURED on PR #907:
  # test_core_scheduler executed 595 core/ mutants where the gate read 111, and CI spent 40
  # minutes of a 45-minute budget on that one binary without finishing it.
  #
  # Set only when DIFF_REF_FILTER is (see its assignment): never at COMPILE time, where the
  # plugin's own git lookup runs from a build subdirectory and embeds no mutants at all
  # (research.md trap 3), and never when the diff ADDS an in-scope source file, because this
  # filter drops every mutant in a file with no pre-image — the reason the filter was rejected
  # outright until now. The merge is still the gate and still counts only changed lines, so this
  # can only ever REMOVE work, never widen what fails.
  if [ -n "${DIFF_REF_FILTER:-}" ]; then
    echo "gitDiffRef: $DIFF_REF_FILTER"
    echo "gitProjectRoot: $ROOT"
  fi
}

REF=""; REQUIRE=0; DRY=0; TREND_LOG=""; PRINT_PHASE2=0
while [ $# -gt 0 ]; do
  case "$1" in
    --diff) REF="$2"; shift 2 ;;
    --require) REQUIRE=1; shift ;;
    --dry-run) DRY=1; shift ;;
    --print-phase2-config) PRINT_PHASE2=1; shift ;;
    --trend-log) TREND_LOG="$2"; shift 2 ;;
    --threshold) echo "mutate: --threshold was removed — the gate is the survivor triage (tools/mutate.cfg [policy])" >&2; exit 2 ;;
    *) echo "mutate: unknown argument $1" >&2; exit 2 ;;
  esac
done

# --- scope: changed embedded-path sources -------------------------------------------------------
# A depth-1 CI checkout has no origin/<branch> refs. `git diff <ref>` only needs the ref's
# tree (no merge base), so a shallow fetch of that one ref is enough to recover.
if [ -n "$REF" ] && ! git rev-parse --verify --quiet "$REF^{commit}" >/dev/null; then
  case "$REF" in
    origin/*)
      b=${REF#origin/}
      echo "mutate: '$REF' not in this clone — fetching it shallowly"
      # Explicit refspec: a --depth clone is --single-branch, so its configured refspec
      # would not map the fetched branch onto refs/remotes/origin/<branch>.
      git fetch --quiet --depth=1 origin "+refs/heads/$b:refs/remotes/origin/$b" 2>/dev/null || true ;;
  esac
  if ! git rev-parse --verify --quiet "$REF^{commit}" >/dev/null; then
    echo "mutate: --diff ref '$REF' is not a commit in this clone and could not be fetched" >&2
    exit 2
  fi
fi
if [ -n "$REF" ]; then
  # shellcheck disable=SC2086
  SCOPE=$(git diff --name-only "$REF" -- $SCOPE_DIRS | grep -E "$EXT_RE" || true)
else
  # shellcheck disable=SC2086
  SCOPE=$(find $SCOPE_DIRS -type f \( "${FIND_EXT[@]}" \) 2>/dev/null | sort)
fi

# --- test-derived scope: a diff that changes a dir's unit tests and no source ------------------
# #146 (ruling docs/OPEN-QUESTIONS.md 2026-09-14): the changed TESTS name the dirs to attest.
# The dir list is scope_dirs and the extensions are source_ext — the one list, as above; no
# second one is introduced here. Only tests/unit counts: the unit binaries are the only
# mutation oracle this harness has (see the oracle section below).
oneline() { echo "$1" | tr '\n' ' ' | sed 's/ *$//'; }
ATTEST=0
REPORT_REF="$REF"            # what mutate_report.py is given: empty = trend mode = no gate
TEST_SCOPE=""
ATTEST_DIRS=""
DIRS_RE=$(echo "$SCOPE_DIRS" | tr ' ' '|')
if [ -z "$SCOPE" ] && [ -n "$REF" ]; then
  TEST_SCOPE=$(git diff --name-only "$REF" -- tests/unit |
    grep -E "^tests/unit/test_($DIRS_RE)_[^/]*$EXT_RE" || true)
fi
if [ -z "$SCOPE" ] && [ -z "$TEST_SCOPE" ]; then
  echo "mutation: nothing in scope (${REF:-full tree}) — no changed sources under: $SCOPE_DIRS"
  exit 0
fi
if [ -n "$TEST_SCOPE" ]; then
  ATTEST=1; REPORT_REF=""
  # `#` as the sed delimiter: DIRS_RE is an alternation, so `|` would end the expression.
  ATTEST_DIRS=$(echo "$TEST_SCOPE" | sed -E "s#^tests/unit/test_($DIRS_RE)_.*#\1#" | sort -u)
  echo "mutation: mode=attest ref=$REF dirs=$(oneline "$ATTEST_DIRS") report=trend gate=blind-spot-only tests=$(oneline "$TEST_SCOPE")"
  echo "mutation: that diff changes no source under $SCOPE_DIRS, only unit tests of the dir(s) above — mutating them whole and reporting; no finding of this run gates (a survivor or a malformed label on a line this diff did not change is listed, never gated), but a run that cannot happen at all still fails closed (#146, docs/OPEN-QUESTIONS.md 2026-09-14)"
  # Trend mode has no changed-line ranges to narrow to, so the dirs' own sources are the scope.
  # shellcheck disable=SC2086
  SCOPE=$(find $ATTEST_DIRS -type f \( "${FIND_EXT[@]}" \) 2>/dev/null | sort)
fi
if [ -n "$SCOPE" ]; then echo "mutation: scope: $(echo "$SCOPE" | tr '\n' ' ')"; fi

# --- Mull's line-level filter, and the one case it is wrong for ---------------------------------
# Only with a gating ref (an attestation's REPORT_REF is empty — it mutates whole dirs on
# purpose), and only when this diff ADDS no in-scope source file. Mull's gitDiffRef keeps
# mutants in MODIFIED files and drops every mutant in an added one, so a PR that adds a core/
# file would otherwise execute nothing of it and pass vacuously; such a run takes the full path
# instead and pays the time. Belt and braces: mutate_report.py's per-changed-dir rule already
# fails a run that executed no mutant under a changed dir, so a filter that silently matched
# nothing fails closed rather than passing green.
DIFF_REF_FILTER=""
if [ -n "$REPORT_REF" ]; then
  # shellcheck disable=SC2086
  ADDED_SCOPE=$(git diff --name-only --diff-filter=A "$REPORT_REF" -- $SCOPE_DIRS |
    grep -E "$EXT_RE" || true)
  if [ -n "$ADDED_SCOPE" ]; then
    echo "mutation: line filter OFF — this diff adds $(oneline "$ADDED_SCOPE"), and Mull's gitDiffRef drops every mutant in a file with no pre-image; running every mutant under the changed dir(s) instead"
  else
    DIFF_REF_FILTER="$REPORT_REF"
    echo "mutation: line filter ON (gitDiffRef=$REPORT_REF): the runner executes only mutants on changed lines, which is the set the gate reads"
  fi
fi
if [ -n "${OMGP_MUTATE_NO_LINE_FILTER:-}" ]; then
  DIFF_REF_FILTER=""
  echo "mutation: line filter OFF by OMGP_MUTATE_NO_LINE_FILTER"
fi

# The whole-tree trend log records whole-tree scores; an attestation mutates one or two dirs,
# so its numbers are not comparable with the log's and are never appended to it. Decided here,
# before the tool check, so --dry-run discloses it.
TREND=()
if [ -n "$TREND_LOG" ]; then
  if [ "$ATTEST" -eq 1 ]; then
    echo "mutation: --trend-log not appended for a test-only attestation: this run mutates only $(oneline "$ATTEST_DIRS"), and that log's lines are whole-tree scores"
  else
    TREND=(--trend-log "$TREND_LOG")
  fi
fi

# --- oracle: the unit binaries of every changed scope dir --------------------------------------
# Unit tests are the oracle: the seeded property tests (tests/property) are too slow per
# mutant at -O0 and assert invariants, not specific values. Names come from CMakeLists.txt so
# a new test_<dir>_* binary joins the oracle without touching this script; a changed dir with
# no unit binary can never kill a mutant, so that is a blind spot and fails here, unbuilt.
# Attesting: the dirs come from the changed tests, not from the (whole-dir) source scope, so
# that a dir whose tests changed is oracle-checked even if it holds no source file at all.
if [ "$ATTEST" -eq 1 ]; then
  CHANGED_DIRS="$ATTEST_DIRS"
else
  CHANGED_DIRS=$(echo "$SCOPE" | cut -d/ -f1 | sort -u)
fi
# The runner's path filter is derived from CHANGED_DIRS, so it cannot be printed any earlier.
if [ "$PRINT_PHASE2" -eq 1 ]; then phase2_config "$CHANGED_DIRS"; exit 0; fi
# Comment lines are dropped first: a commented-out registration is not a binary.
UNIT_BINS=$(grep -vE '^[[:space:]]*#' CMakeLists.txt | grep -oE 'omgp_add_catch_test\(test_[A-Za-z0-9_]+ +tests/unit/' | sed -E 's/omgp_add_catch_test\(//; s/ .*//')
ORACLE=""
for d in $CHANGED_DIRS; do
  bins=$(echo "$UNIT_BINS" | grep -E "^test_${d}_" || true)
  if [ -z "$bins" ]; then
    echo "mutation: no unit-test oracle for changed dir '$d/' (no test_${d}_* under tests/unit in CMakeLists.txt) — failing (blind spot: its mutants could never be executed)" >&2
    exit 1
  fi
  ORACLE="$ORACLE $bins"
done
ORACLE=$(echo $ORACLE | tr ' ' '\n' | sort -u | tr '\n' ' ')
# --- oracle ORDER, which the early stop below makes load-bearing -------------------------------
# The gate is "0 unlabelled survivors on changed lines", and an oracle can only ever KILL a
# mutant, never resurrect one, so once no unlabelled survivor is left NO further oracle can
# change the verdict. The runner loop stops there, which makes the order matter — and the order
# that pays is not cheapest-first: it is the binaries whose own test source THIS DIFF CHANGED.
# This repo lands a write-first test and the code it covers as one dispatch unit
# (docs/DEFINITION-OF-READY.md, ruling 2026-08-30), so a PR's own test is by construction the
# oracle for that PR's own changed lines, and the siblings are the ones that mostly re-execute
# mutants it has already killed.
#
# MEASURED on PR #907's 103 in-scope mutants (docs/OPEN-QUESTIONS.md 2026-10-09), per oracle,
# kills / kills no other binary makes / CI time: test_core_scheduler (the test that diff adds)
# 79 / 70 / ~28 min; test_core_types 4 / 3 / ~1 s; test_core_discovery 6 / 0 / ~24 min;
# test_core_params 6 / 0 / ~3 min; test_core_callback_queue 4 / 0 / ~5 s. Ordered this way that
# run stops after the first two with the gate already satisfied, and never spends the 24
# minutes that killed nothing — which is what had been exceeding deep-verify's 45-minute budget.
#
# The one thing this COSTS, stated rather than left to be discovered: stale-label detection
# weakens. mutate_report.py reports a label that covers no surviving mutant, and fewer oracles
# leave more survivors, so a label that the full oracle would expose as stale can still be
# covering a survivor here. OMGP_MUTATE_FULL_ORACLE=1 runs every binary for exactly that check;
# the weekly whole-tree run has no --diff, so it never stops early and keeps that check whole.
# Three classes, not two, because "the diff changed this test" is too coarse on its own:
# MEASURED on this very branch, whose merge of main also touched tests/unit/test_core_discovery
# .cpp, a two-class order led with that binary — 24 CI minutes for 6 kills and no unique one —
# and saved nothing. A test file the diff ADDS is the sharper signal: a new test binary exists
# because new source lines needed an oracle, which is the dispatch unit this repo mandates.
#   0  its test source is ADDED by this diff
#   1  its test source is MODIFIED by this diff
#   2  untouched
# Within a class, ascending measured cost (below, once the binaries exist) — so the cheap
# sibling that holds the last few kills is reached before an expensive one that holds none.
ADDED_TESTS=""
CHANGED_TESTS=""
if [ -n "$REF" ]; then
  CHANGED_TESTS=$(git diff --name-only "$REF" -- tests/unit || true)
  ADDED_TESTS=$(git diff --name-only --diff-filter=A "$REF" -- tests/unit || true)
fi
oracle_class() {
  # The binary's own source, by the one extension list (mutate.cfg source_ext). A test HELPER
  # that is not itself a registered binary matches nothing here and changes no order, which is
  # right — it is the binaries that kill mutants.
  if [ -n "$ADDED_TESTS" ] && echo "$ADDED_TESTS" | grep -qE "/$1$EXT_RE"; then
    echo 0
  elif [ -n "$CHANGED_TESTS" ] && echo "$CHANGED_TESTS" | grep -qE "/$1$EXT_RE"; then
    echo 1
  else
    echo 2
  fi
}
# Attesting: only the CHANGED test binaries (#1426; ruling 2026-12-23 item 8), so that a test-only
# diff fits deep_verify_timeout_minutes. A dir whose changed tests are not registered binaries (a
# helper, a deleted test) keeps its whole oracle: the cap must never leave a dir unexecuted.
if [ "$ATTEST" -eq 1 ]; then
  CAPPED=""
  for d in $ATTEST_DIRS; do
    all=""; changed=""
    for b in $ORACLE; do
      case "$b" in "test_${d}_"*) ;; *) continue ;; esac
      all="$all $b"
      [ "$(oracle_class "$b")" -lt 2 ] && changed="$changed $b"
    done
    CAPPED="$CAPPED ${changed:-$all}"
  done
  ORACLE="$CAPPED"
fi
ORACLE=$(for b in $ORACLE; do echo "$(oracle_class "$b") $b"; done | sort -k1,1n -k2,2 |
  cut -d' ' -f2 | tr '\n' ' ')
echo "mutation: oracle: $ORACLE"
ORACLE_LED=$(for b in $ORACLE; do [ "$(oracle_class "$b")" -lt 2 ] && printf ' %s' "$b"; done || true)
if [ -n "$ORACLE_LED" ]; then
  echo "mutation: oracle order: this diff's own test(s) first —$ORACLE_LED"
fi
# Attesting only, and after the oracle rule so that a dir with neither is reported as the
# blind spot the source path already names: a dir holding no source file can produce no
# mutant, so there is nothing for its changed tests to attest. Per attested DIR, never over
# their union: an attestation of `l3 link` where only l3/ holds sources has a non-empty
# SCOPE, so a whole-scope test would pass it through with link/ in dirs= and its seven
# binaries in the oracle, attesting nothing (#593 red-team round 4).
if [ "$ATTEST" -eq 1 ]; then
  SOURCELESS=""
  for d in $ATTEST_DIRS; do
    if [ -z "$(find "$d" -type f \( "${FIND_EXT[@]}" \) 2>/dev/null)" ]; then
      SOURCELESS="$SOURCELESS $d"
    fi
  done
  if [ -n "$SOURCELESS" ]; then
    echo "mutation: no source file under the attested dir(s) '${SOURCELESS# }' — failing (blind spot: the changed tests attest nothing there)" >&2
    exit 1
  fi
fi
[ "$DRY" -eq 1 ] && exit 0

# --- tool presence -------------------------------------------------------------------------------
CLANG_MAJOR=${OMGP_CLANG_MAJOR:-$(clang++ --version 2>/dev/null | grep -oE 'version [0-9]+' | head -1 | grep -oE '[0-9]+' || true)}
CLANG_MAJOR=${CLANG_MAJOR:-$(cfg clang_major)}
RUNNER=${MULL_RUNNER:-$(cfg runner | sed "s/{clang_major}/$CLANG_MAJOR/")}
PLUGIN=${MULL_PLUGIN:-$(cfg plugin | sed "s/{clang_major}/$CLANG_MAJOR/")}
if ! command -v "$RUNNER" >/dev/null 2>&1 || [ ! -f "$PLUGIN" ] || ! command -v clang++ >/dev/null 2>&1; then
  if [ "$REQUIRE" -eq 1 ]; then
    echo "mutation: mull $VERSION required but not found (runner: $RUNNER, plugin: $PLUGIN, clang major: ${CLANG_MAJOR:-?})" >&2
    exit 1
  fi
  echo "mutation: mull not present — skipped (blind spot: no mutation coverage in this environment; CI deep-verify runs it with --require)"
  exit 0
fi
if [ "$ATTEST" -eq 1 ]; then
  echo "mutation: mull $VERSION via $RUNNER (clang $CLANG_MAJOR); test-only attestation of $(oneline "$ATTEST_DIRS") — trend only; no finding gates, a blind spot still does"
elif [ -n "$REF" ]; then
  echo "mutation: mull $VERSION via $RUNNER (clang $CLANG_MAJOR); gate: max ${MAX_UNLABELLED} unlabelled survivor(s) on changed lines"
else
  echo "mutation: mull $VERSION via $RUNNER (clang $CLANG_MAJOR); whole tree — trend only, no gate"
fi

# --- configuration is TWO-PHASE ----------------------------------------------------------------
# The IR frontend plugin reads mull.yml at COMPILE time (mutators, include/exclude paths) and
# the runner reads it again at RUN time (path filter, git diff filter, timeout). Both use the
# build directory as cwd, so the file lives there. Measured on Mull 0.34.0: gitDiffRef present
# at compile time makes the plugin embed NO mutants (its git lookup runs from a build
# subdirectory and matches nothing), while the same key at run time filters correctly. So
# phase 1 instruments every TU; phase 2 narrows what the runner EXECUTES to the scope dirs.
# The build is always fresh: objects compiled without the config contain no mutants.
python3 tools/codegen.py --vectors tests/vectors >/dev/null
rm -rf "$BUILD" && mkdir -p "$BUILD"
# Compile-time config: mutators only — every translation unit is instrumented. Measured on
# 0.34.0: any includePaths/excludePaths HERE leaves the runner with "No mutants found",
# because excluding the TU that holds main() (Catch2's amalgamated source) removes the
# run-time mutant dispatch the plugin injects there. The same keys at RUN time are safe
# (phase 2 below); the report post-filter (only scope_dirs are counted) stays as the gate.
{
  echo "mutators:"; for g in $GROUPS_; do echo "  - $g"; done   # names must be known to Mull (see mutate.cfg)
  echo "timeout: $TIMEOUT_MS"
  echo "quiet: true"
} > "$BUILD/mull.yml"

# --- instrumented build -------------------------------------------------------------------------
# Only the oracle binaries (and, through their link dependencies, the scope-dir libraries) are
# built: the other unit binaries, the sim, the CLI and the tools never run under the runner,
# so instrumenting them was pure build time (measured: the whole-tree instrumented build of
# 17 binaries took ~15 min of a 17-min mutate.sh run at PR #137 round 19 on 12 cores). Ninja
# when present (CI installs it); the default generator otherwise.
GEN=()
command -v ninja >/dev/null 2>&1 && GEN=(-G Ninja)
# QUIET ON SUCCESS, LOUD ON FAILURE — and the build below is why the distinction is written out
# rather than left to a plain `>/dev/null`. Ninja writes the compiler's diagnostics AND its own
# "ninja: build stopped" line to STDOUT, not stderr (ninja 1.11 StatusPrinter::Info), so
# discarding stdout discarded the whole of a failed build's evidence: CI run 36453322675 printed
# the scope, the oracle and the gate line and then exited 1 with nothing else, which names
# neither the failing file nor whether a compiler ever ran. Both logs are kept beside the build
# tree, and the failing one is echoed here, because a gate that fails with no evidence is the
# same blind spot the rest of this script refuses everywhere else.
CONFIGURE_LOG="$BUILD/configure.log"
BUILD_LOG="$BUILD/build.log"
if ! cmake -S . -B "$BUILD" "${GEN[@]}" -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Debug \
     -DOMGP_SANITIZERS=OFF -DCMAKE_CXX_FLAGS="-fpass-plugin=$PLUGIN -g -grecord-command-line -O0" \
     > "$CONFIGURE_LOG" 2>&1; then
  echo "mutation: instrumented cmake configure failed — failing (last 80 lines of $CONFIGURE_LOG):" >&2
  tail -80 "$CONFIGURE_LOG" >&2
  exit 1
fi
# shellcheck disable=SC2086
if ! cmake --build "$BUILD" --parallel --target $ORACLE > "$BUILD_LOG" 2>&1; then
  # The tail is the error: both generators stop at the first failing edge by default, so the
  # last lines of the log are the diagnostic that stopped it, not an unrelated later one.
  echo "mutation: instrumented build failed — failing (last 80 lines of $BUILD_LOG):" >&2
  tail -80 "$BUILD_LOG" >&2
  exit 1
fi
# Library objects only: header-only code (constexpr helpers) is instrumented inside the test
# TUs and shows up in the report, not in this count — the count is a sanity signal, the gate
# is mutate_report.py's blind-spot rule.
embedded=""
for d in $CHANGED_DIRS; do
  n=$(nm "$BUILD/$d"/CMakeFiles/*.dir/*.o 2>/dev/null | grep -c ' t mull_' || true)
  embedded="$embedded $d=${n:-0}"
done
echo "mutation: instrumented build done (mutated functions in library objects:$embedded)"

# Phase 2 (run time): timeout + a path filter restricting EXECUTION to the scope dirs this
# run changes or attests (every scope dir with a source, without --diff; see phase2_config). The
# runner's includePaths (regexes over the absolute source path; mull_filters FilePathFilter)
# are applied after discovery, so the Catch2 main() TU stays instrumented and dispatch works.
# The report merge counts only scope_dirs anyway (mutate_report.py in_scope), so this drops
# nothing the gate ever looked at — it stops executing what the merge discards: measured on
# 0.34.0 at PR #137 round 19, test_link_master went 4050 mutants / 14m30s → 260 / 43s on 12
# cores, every in-scope status identical (tools/mutate_diff_reports.py). The merge can only
# REMOVE mutants, never restore ones the runner declined to execute, so a filter regex that
# silently misses a dir WOULD narrow the gate: mutate_report.py fails when a changed dir has
# no executed mutant at all (its per-changed-dir blind-spot rule; #141 review). Diff scoping is
# still NOT delegated to Mull's gitDiffRef: measured on 0.34.0, its filter keeps mutants in
# modified files but drops every mutant in a file the diff ADDS (new-file hunks) — useless
# for a feature whose PRs mostly add files. The merge below keeps only mutants on lines
# `git diff -U0 <ref>` marks as added/changed under scope_dirs.
phase2_config "$CHANGED_DIRS" > "$BUILD/mull.yml"
# Both halves of the diff per in-scope file (tools/mutate_ranges.py, tested from a real
# `git diff` in tools/refimpl/test_tooling.py): the added/changed line ranges the gate scopes
# survivors to (new files are whole-file ranges), and the deleted lines — each with the
# post-image line of its surviving predecessor — which the comment-only blind-spot exemption
# below reads so that a hunk deleting a guard in favour of a comment is not certified on its
# added half alone, and so that a comment deleted from after a `\`-ended line is caught too.
if [ -n "$REPORT_REF" ]; then
  # shellcheck disable=SC2086
  git diff -U0 "$REPORT_REF" -- $SCOPE_DIRS |
    python3 tools/mutate_ranges.py --ranges-out "$BUILD/scope_ranges.json" \
      --removed-out "$BUILD/scope_removed.json"
else
  echo '{}' > "$BUILD/scope_ranges.json"
  echo '{}' > "$BUILD/scope_removed.json"
fi

# --- run the oracle binaries under the runner ----------------------------------------------------
# Reporters (mull-runner --help, 0.34.0): IDE, SQLite, GitHubAnnotations, Patches, Elements
# (Mutation Testing Elements JSON), Sarif.
rc=0
REPORTS="$BUILD/reports"
rm -rf "$REPORTS" && mkdir -p "$REPORTS"
EXTRA=()
[ -n "${GITHUB_ACTIONS:-}" ] && EXTRA=(--reporters GitHubAnnotations)

# Every oracle binary must EXIST before the first run, including ones the early stop may never
# execute: "CMakeLists.txt names it but the instrumented build did not produce it" is a blind
# spot whether or not this run needed that binary (#141's rule), and checking it only where the
# loop reaches would let a skipped binary hide it.
for name in $ORACLE; do
  if [ ! -x "$BUILD/$name" ]; then
    echo "mutation: oracle binary $name was not built — failing (blind spot: CMakeLists.txt names it but the instrumented build did not produce it)" >&2
    rc=1
  fi
done

# True when the reports collected SO FAR already satisfy the gate, so no further oracle can
# change the verdict (see the oracle ORDER note above). Quiet, and deliberately not the run that
# writes report.json: the real invocation below is the one that prints and the one the artefact
# comes from. --trend-log is never passed here either — a probe per binary would append a trend
# line per binary — and a trend run is excluded outright, since stopping early would understate
# the kill rate that log exists to record.
gate_satisfied() {
  [ -n "$REPORT_REF" ] || return 1            # trend/attest mode: no gate to satisfy
  [ "${#TREND[@]}" -eq 0 ] || return 1        # --trend-log: the kill rate must be the whole one
  [ -z "${OMGP_MUTATE_FULL_ORACLE:-}" ] || return 1
  python3 tools/mutate_report.py --reports "$REPORTS" --root "$ROOT" --scope-dirs "$SCOPE_DIRS" \
    --ranges "$BUILD/scope_ranges.json" --removed "$BUILD/scope_removed.json" \
    --source-ext "$SOURCE_EXT" --ref "$REPORT_REF" --no-mutant-dirs "$NO_MUTANT_DIRS" --objects "$BUILD" \
    --out "$BUILD/probe.json" \
    --max-unlabelled "$MAX_UNLABELLED" --categories "$CATEGORIES" > "$BUILD/probe.log" 2>&1
}

# Ascending measured cost WITHIN each class (see the oracle ORDER note): the mutant count is
# the same for every binary — all of them execute every mutant under the changed dirs — so a
# binary's mutation cost is proportional to its own unmutated runtime, and one timed run each
# (tens of milliseconds to a few seconds) buys the order. Timed here because it needs the built
# binaries; the class order above is what --dry-run can disclose without a build.
#
# The same measurement sizes the SHARDS (#1426). Mull's warmup runs the whole unmutated binary
# under timeout_ms, a T3 constant, and three core/ binaries outgrew it on CI: no report, red gate,
# nothing wrong in the diff. A binary over the target below runs as N Catch2 shards instead, each
# with its own warmup and report. The merge counts a mutant killed if ANY report kills it, so the
# shards together kill what the whole binary kills, given that they cover every case. That needs
# `--order decl`: Catch2 shuffles by default and shards of different shuffles overlap and miss.
# N never exceeds the number of cases, because an empty shard exits non-zero. One case that alone
# outlasts timeout_ms still fails, as it should. The target is an eighth of timeout_ms: the
# warmup shares the machine, and an attestation's budget is checked between shards.
SHARD_MS=${OMGP_MUTATE_SHARD_MS:-$((TIMEOUT_MS / 8))}
if [ "$rc" -eq 0 ]; then
  TIMED=$(for name in $ORACLE; do
    t0=$(date +%s%N)
    ( cd "$BUILD" && "./$name" > /dev/null 2>&1 ) || true
    echo "$(oracle_class "$name") $(( ($(date +%s%N) - t0) / 1000000 )) $name"
  done | sort -k1,1n -k2,2n)
  ORACLE=$(echo "$TIMED" | awk '{print $3}' | tr '\n' ' ')
  echo "mutation: oracle run order (class, then measured cost): $ORACLE"
fi

shards_of() {   # how many shards binary $1 runs as: measured ms over the target, at most one per case
  local ms cases
  ms=$(echo "${TIMED:-}" | awk -v n="$1" '$3 == n {print $2}')
  cases=$( (cd "$BUILD" && "./$1" --list-tests --verbosity quiet 2>/dev/null) | grep -c . || true)
  if [ "$cases" -eq 0 ] && awk -v ms="${ms:-0}" -v t="$SHARD_MS" 'BEGIN { exit !(ms > t) }'; then
    echo "mutation: $1: slow, but it lists no test case — running it whole" >&2
  fi
  awk -v ms="${ms:-0}" -v t="$SHARD_MS" -v c="$cases" \
    'BEGIN { n = int(ms / t) + 1; if (n > c) n = c; print (n < 1 ? 1 : n) }'
}

# An attestation never gates on a finding, so a partial one is still a report, while one cancelled
# at the job's limit is nothing. Past this budget no further shard starts, one still running is
# ended (`timeout`; a shard on #1371 ran for 34 minutes), and what did not run is named.
ATTEST_BUDGET_S=${OMGP_MUTATE_ATTEST_BUDGET_S:-1200}
RUN_T0=$(date +%s)
STOPPED=""
UNREACHED_DIRS=""

RAN=""
# Scope dirs whose own oracle binary RAN and reported "No mutants found" without writing a
# report. mutate_report.py cannot tell an empty report directory apart from a runner that never
# executed, and with Mull's line filter on a diff no mutant can sit on produces exactly that
# empty directory — the comment-only case the reporter has a documented exemption for
# (docs/OPEN-QUESTIONS.md 2026-09-14), which until #1151 that earlier rule made unreachable.
# Recorded per DIR of the binary that said it, never as a count: a test_l3_* binary need not
# link core/'s objects, so its "No mutants found" is no evidence about core/'s mutants, and the
# reporter requires every CHANGED dir to be covered before it reads an empty report set as
# anything but the blind spot.
NO_MUTANT_DIRS=""
for name in $ORACLE; do
  bin="$BUILD/$name"
  if [ ! -x "$bin" ]; then
    echo "mutation: oracle binary $name was not built — failing (blind spot: CMakeLists.txt names it but the instrumented build did not produce it)" >&2
    rc=1; continue
  fi
  # mull-runner exits non-zero whenever survivors exist, so its exit code is not a failure
  # signal; a missing report is. (Every mutant under the changed dirs runs here, on changed
  # and unchanged lines alike; the diff's line scoping happens in the merge below, so
  # per-binary survivor counts are NOT the gate's numbers.)
  # --no-output: kills are detected by exit status; the oracle's Catch2 stdout per mutant is
  # never read, so it is not captured.
  # `--abort` goes to the oracle (the runner passes what follows the binary through to it:
  # a bogus flag fails Mull's baseline run, measured on 0.34.0): Catch2 stops at its first
  # failing assertion. The kill signal is the exit status, which Catch2 sets non-zero on any
  # failure, so a killed mutant ends at the assertion that caught it instead of running the
  # remaining test cases. A survivor is a run with no failure, which `--abort` leaves alone,
  # and so is the unmutated baseline — so by construction the flag can turn no survivor into
  # a kill or kill into a survivor, only shorten a kill (it can turn a Timeout into a Killed,
  # both kills). Measured on PR #871's 448 core/ mutants, 12 cores (docs/OPEN-QUESTIONS.md
  # 2026-10-07): 6m56s → 1m56s, the same 44 survivors, 75 of 77 Timeouts now Killed and no
  # other difference (tools/mutate_diff_reports.py) — a mutant that stalls discovery fails
  # the cold-boot case in its first second, and the flag spares it the stall-horizon cases.
  n=$(shards_of "$name")
  [ "$n" -gt 1 ] && echo "mutation: $name: slow — running it as $n shards of its test cases"
  for ((i = 0; i < n; i++)); do
    rep="$name"; shown="$name"; SHARD=()
    if [ "$n" -gt 1 ]; then
      rep="$name.$i"; shown="$name [$((i + 1))/$n]"
      SHARD=(--order decl --shard-count "$n" --shard-index "$i")
    fi
    if [ "$ATTEST" -eq 1 ] && [ -n "$RAN$( ls "$REPORTS" )$NO_MUTANT_DIRS" ] &&
       [ $(($(date +%s) - RUN_T0)) -ge "$ATTEST_BUDGET_S" ]; then
      STOPPED="$shown"; break
    fi
    LIMIT=()
    if [ "$ATTEST" -eq 1 ]; then
      # Never negative (checked above), except for the first shard under a zero budget: `timeout 0`
      # sets no limit, so that one runs to its end.
      left=$((ATTEST_BUDGET_S - ($(date +%s) - RUN_T0)))
      LIMIT=(timeout -k 10 "$((left > 0 ? left : 0))")
    fi
    shard_rc=0
    ( cd "$BUILD" && "${LIMIT[@]}" "$RUNNER" --reporters IDE --reporters Elements "${EXTRA[@]}" --report-dir reports \
        --report-name "$rep" --ide-reporter-show-killed --timeout "$TIMEOUT_MS" --no-output \
        --workers "${OMGP_MUTATE_WORKERS:-$(nproc)}" "./$name" --abort "${SHARD[@]}" > "$rep.mull.log" 2>&1 ) || shard_rc=$?
    # 124: ended by `timeout`; 137: by its follow-up KILL.
    if [ "$ATTEST" -eq 1 ] && [ ! -f "$REPORTS/$rep.json" ] &&
       { [ "$shard_rc" -eq 124 ] || [ "$shard_rc" -eq 137 ]; }; then
      STOPPED="$shown (ended while running)"; break
    fi
    if [ ! -f "$REPORTS/$rep.json" ]; then
      if grep -q 'No mutants found' "$BUILD/$rep.mull.log"; then
        for d in $SCOPE_DIRS; do
          case "$name" in "test_${d}_"*) NO_MUTANT_DIRS="$NO_MUTANT_DIRS $d" ;; esac
        done
      else
        echo "mutation: $shown: runner produced no report — failing (see $BUILD/$rep.mull.log):" >&2
        { grep -iE 'error' "$BUILD/$rep.mull.log" || true; } | head -3 >&2
        rc=1
      fi
    fi
    echo "mutation: $shown: $(grep -oE 'Surviving mutants: [0-9]+|No mutants found' "$BUILD/$rep.mull.log" | head -1 || echo 'ran')"
    # No early stop between shards: a shard is a fraction of an oracle, and a mutant whose cases
    # sit in a later one is NoCoverage so far, which the gate does not read (PR #1512).
  done
  if [ -n "$STOPPED" ]; then
    echo "mutation: attestation time budget ($ATTEST_BUDGET_S s) used up — stopped before $STOPPED; survivors below may be killed by what did not run (trend only, nothing here gates)"
    # Each attested dir with a binary of its own still unfinished: the reporter must not read an
    # empty result there as the blind spot whose cause is unknown.
    for d in $ATTEST_DIRS; do
      for other in $ORACLE; do
        case " $RAN " in *" $other "*) continue ;; esac
        case "$other" in "test_${d}_"*) UNREACHED_DIRS="$UNREACHED_DIRS $d"; break ;; esac
      done
    done
    break
  fi
  RAN="$RAN $name"
  if [ "$rc" -eq 0 ] && gate_satisfied; then
    REMAINING=""
    for other in $ORACLE; do
      case " $RAN " in *" $other "*) ;; *) REMAINING="$REMAINING $other" ;; esac
    done
    if [ -n "$REMAINING" ]; then
      echo "mutation: gate already satisfied by$RAN — not running$REMAINING (an oracle only ever kills a mutant, never resurrects one, so none of those can change the verdict; OMGP_MUTATE_FULL_ORACLE=1 runs them all)"
    fi
    break
  fi
done

# --- merge the Elements reports and apply the triage gate (tools/mutate_report.py) ---------------
# TREND was decided with the scope (above). The attestation's provenance — the ref it was
# derived from and the changed tests that named the dirs — goes into report.json too, so the
# artefact says where it came from without anyone having to keep the stdout (#146).
ATTEST_ARGS=()
if [ "$ATTEST" -eq 1 ]; then
  ATTEST_ARGS=(--attest-ref "$REF" --attest-tests "$(oneline "$TEST_SCOPE")" \
               --attest-dirs "$(oneline "$ATTEST_DIRS")" --attest-unreached "$UNREACHED_DIRS")
fi
python3 tools/mutate_report.py --reports "$REPORTS" --root "$ROOT" --scope-dirs "$SCOPE_DIRS" \
  --ranges "$BUILD/scope_ranges.json" --removed "$BUILD/scope_removed.json" \
  --source-ext "$SOURCE_EXT" --ref "$REPORT_REF" --no-mutant-dirs "$NO_MUTANT_DIRS" --objects "$BUILD" \
  --out "$BUILD/report.json" \
  --max-unlabelled "$MAX_UNLABELLED" --categories "$CATEGORIES" \
  "${ATTEST_ARGS[@]}" "${TREND[@]}" || rc=1
[ "$rc" -eq 0 ] && echo "mutation: PASS" || echo "mutation: FAIL" >&2
exit $rc
