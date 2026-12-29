#!/usr/bin/env bash
# OMGP pipeline — single definition used by CI, developers, and agents.
# Usage: ./pipeline.sh [stage...]   (default: all local stages)
# Stages: codegen quality build unit refimpl diffcheck scenarios esp32 | fuzz (optional, clang)
set -euo pipefail
cd "$(dirname "$0")"
STAGES=("${@:-codegen quality build unit refimpl diffcheck scenarios}")
[ $# -eq 0 ] && STAGES=(codegen quality build unit refimpl diffcheck scenarios)
BIN=build/native
CXXFLAGS_BOOT="-std=c++17 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -Ibuild/gen"
# Counting heap guard for Catch2 tests (tests/support/heap_guard.hpp) — mirrors CMakeLists.txt.
WRAP_LDFLAGS="-Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc -Wl,--wrap=_Znwm -Wl,--wrap=_Znam"

# The unit test SOURCE set, one line per file: every test_*.cpp under tests/unit and
# tests/property, at any depth, sorted — symlinks not followed (find -P), and refused by name
# in unit_sources_plain() below, as is a directory the walk cannot enter. Shared by the bootstrap build and the bootstrap unit
# walk (and mirrored by tools/check_test_set.py) so all three agree on what "every source"
# means; a flat glob would leave tests/unit/<sub>/test_x.cpp silently unchecked (#172 red team
# @ceab86f, finding 4). find's -name matches the file name only, so sorting is by full path.
# Only the directories that exist are walked: find exits 1 for a missing one, which under
# pipefail made `srcs=$(unit_sources)` a silent `set -e` exit of the stage (red team
# @2f40596, lead c — met as a real failure in the fake trees, which have no tests/property).
unit_sources() {
  local d dirs=()
  for d in tests/unit tests/property; do [ -d "$d" ] && dirs+=("$d"); done
  [ "${#dirs[@]}" -gt 0 ] || return 0
  find "${dirs[@]}" -name 'test_*.cpp' | LC_ALL=C sort
}
# The bootstrap path has ONE binary per basename by construction ($BIN/$(basename $t .cpp)),
# so two sources sharing a basename would clobber each other's build and let the survivor
# vouch for both — twice into the floor sum (#172 red team @3dde163, finding 1). Refused by
# name before the bootstrap build and before the bootstrap unit walk. The cmake path is
# unaffected: targets are named in CMakeLists, and the tool matches by object, not basename.
# Basenames are taken line-wise in the shell, not via `xargs -n1 basename` (red team @6fbdebf
# finding 2): xargs reads quotes as syntax, so a source named test_a'q.cpp made it print an
# error and STOP, dropping every later line — and a colliding pair sorting after it went
# unnamed, with xargs' status lost in `$(...)`. Names with a newline are outside what any
# line-based list here can carry (find -name 'test_*.cpp' output); not handled.
unit_sources_unique() {
  local dup p rc=0
  while IFS= read -r dup; do
    [ -n "$dup" ] || continue
    echo "unit: $(unit_sources | while IFS= read -r p; do [ "${p##*/}" = "$dup" ] && printf '%s ' "$p"; done)— same basename $dup: the bootstrap path builds one binary per basename, so these would share (and clobber) one" >&2
    rc=1
  done < <(unit_sources | while IFS= read -r p; do printf '%s\n' "${p##*/}"; done | LC_ALL=C sort | uniq -d)
  return "$rc"
}
# No symlink under the test source directories, at any depth, directory or file (red team
# @8b0e4f4 finding 2): `find` without -L does not descend a symlinked directory, so a source
# behind one was outside the set and never named. The set is plain files and directories
# only; a link is refused by name, and so is a directory the walk cannot enter (red team
# @3713ab0 finding 1) — the same rules as tools/check_test_set.py's walk().
unit_sources_plain() {
  local d dirs=() l rc=0
  for d in tests/unit tests/property; do [ -d "$d" ] && dirs+=("$d"); done
  [ "${#dirs[@]}" -gt 0 ] || return 0
  # A directory the walk cannot enter hides whatever it holds (red team @3713ab0 finding 1):
  # find -P exits 1 on it, so this path already failed closed — but named by find, not by
  # the stage. Named here first, like a symlink.
  while IFS= read -r l; do
    [ -n "$l" ] || continue
    echo "unit: $l: could not be read (not readable and searchable by this uid) under the test source directories: a directory the walk cannot enter hides whatever it holds from the set — fix its permissions" >&2
    rc=1
  done < <(find "${dirs[@]}" -type d \( ! -readable -o ! -executable \) 2>/dev/null | LC_ALL=C sort) # find's own 'Permission denied' for the same dir is dropped: this loop names it; unit_sources()' find below still surfaces every other error
  while IFS= read -r l; do
    [ -n "$l" ] || continue
    echo "unit: $l: a symlink (-> $(readlink "$l")) under the test source directories: the source set is plain files and directories only, so whatever the link reaches is outside the set — replace the link with the files themselves" >&2
    rc=1
  done < <(find "${dirs[@]}" -type l | LC_ALL=C sort)
  return "$rc"
}

# raise when tests are added; NEVER lower to get green (that change is itself T3)
# 133865 = 133870 executed (9 binaries; the seeded property tests dominate) minus 5 slack —
# T008/T009 follow-up, raised 2026-08-30 with test_link_types.cpp (was 133821)
# 197000 = 197100 executed (12 binaries) minus ~100 slack — T014-T017+T022, raised
# 2026-08-31 with test_link_frame/test_link_stuffing/test_link_resync.cpp (was 133865)
# 200580 = 200682 executed (16 binaries) minus ~102 slack — T023-T026 added
# test_canonical_frame/test_l3_helper_dispatch/test_mock_wire/test_link_health.cpp;
# raised 2026-09-05 (T027/#45, was 197000). NEVER lowered.
# 509360 = 509460 executed (17 binaries) minus 100 slack AT THE RAISING COMMIT — T029/T031
# added test_link_master.cpp (then 308753 checks: its microsecond-cadence timing loops REQUIRE
# per poll); raised 2026-09-06 (#137 review, MEDIUM: at 200580 the gate could not notice this
# binary being dropped — 236588 executed at 40355cf was 36008 above it). The suite grows and
# the floor is not chased upward, so the CURRENT total is the `unit: executed N check(s)`
# line of the latest run, not this comment (it went stale twice: #137 reviews @050f397 and
# @c0bf71c). What the floor protects is the invariant, restated with the figures measured
# at 1a55116 (515373 = test_link_master 310744 + the other 16 binaries 204629): the other
# 16 together stay BELOW the floor, so dropping test_link_master fires the gate —
# demonstrated by that arithmetic, assuming those 16 have not grown by 304731 (slack over
# the floor is 6013; over the 16-binary sum it is 304731). Was 200580.
# 582296 = 582301 executed (19 binaries) minus 5 slack — T033-T035 added test_link_responder
# (61784 checks) and test_link_loop (3066); raised 2026-09-11 at the T036/#54 checkpoint
# (contracts/tooling.md "pipeline.sh": "raised to the new total minus 5, never lowered").
# Was 509360. Measured on the ctest path at this commit; the two engine binaries are the ones
# US3 adds, and the remaining 17 sum to 517451.
# At total-5 the gate fires if ANY ONE of the 19 binaries stops reporting: the smallest
# (test_link_interfaces, 6 checks) leaves 582295, below the floor — demonstrated by that
# arithmetic over this run's per-binary EXECUTED lines, and only while no binary shrinks to
# 5 checks or fewer. The wider margin the older entries above describe (dropping the single
# biggest binary, test_link_master at 312820, leaves 269481) still holds a fortiori.
# 582360 = 582365 executed (19 binaries) minus 5 slack — raised 2026-09-12 at the T040/#58
# US4 checkpoint (contracts/tooling.md "pipeline.sh": "raised to the new total minus 5, never
# lowered"). Was 582296. The US4 binaries are NOT what moved it: test_link_health (T037) and
# test_link_loop's three US4 scripts (T039) were already on main when T036 measured 582301
# (e230c65 is an ancestor of 09dabd5 — `git merge-base --is-ancestor`), so they are inside
# the old floor already. The +64 since then is test_link_master (312884 here, 312820 at the
# #137 review). The raise is the ratchet catching up to the measured total, not new US4 checks.
# At total-5 the gate still fires if ANY ONE of the 19 binaries stops reporting: the smallest
# (test_link_interfaces, 6 checks) leaves 582359, below the floor — demonstrated by that
# arithmetic over this run's per-binary EXECUTED lines, and only while no binary shrinks to
# 5 checks or fewer.
# 606565 = 606570 executed (20 binaries) minus 5 slack — raised 2026-09-15 at the T032/#50
# US2 checkpoint (contracts/tooling.md "pipeline.sh": "raised to the new total minus 5, never
# lowered"). Was 582360. Measured on the ctest path at this commit and reproduced identically
# by a second consecutive run at the same head (reproducible on this host; cross-host
# stability is what CI's own run establishes, not this measurement).
# Where the +24205 since T040's 582365 comes from, stated only as far as the evidence goes
# (rule 11): 19 binaries became 20 — test_link_busfault (587 checks here) did not exist at
# that raise (`git merge-base --is-ancestor 1bdae09 3ad363c` is false), and it is US5 work
# (T041/T042), not US2's. test_link_master is 313287 here against the 312884 the entry above
# records, i.e. +403. The remaining ~+23215 is growth inside binaries whose T040-run figures
# were never recorded, so it is measured here and NOT attributed — in particular the share
# contributed by US2's own T028/T030 additions to test_mock_wire (6372 here) is unknown, not
# zero. What IS established by the dates: the two US2 binaries themselves (test_link_master,
# test_mock_wire) were on main before the T040 raise, so this checkpoint's raise is the
# ratchet catching up to the measured total, not US2 binaries arriving.
# At total-5 the gate still fires if ANY ONE of the 20 binaries stops reporting: the smallest
# (test_link_interfaces, 6 checks) leaves 606564, below the floor — demonstrated by that
# arithmetic over this run's per-binary EXECUTED lines, and only while no binary shrinks to
# 5 checks or fewer, which is a property of the repo's current contents, not a guarantee.
# 609580 = 609585 executed (20 binaries) minus 5 slack — raised 2026-09-15 at the T044/#62
# US5 checkpoint (contracts/tooling.md "pipeline.sh": "raised to the new total minus 5, never
# lowered"). Was 606565. Measured on the ctest path at this commit; the same total printed on
# two separate stage runs at this head (reproducible on this host — cross-host stability is
# what CI's own run establishes, not this measurement).
# The whole +3015 since the entry above's 609585-3015 = 606570 is test_link_loop, and here
# that attribution IS demonstrated rather than left open: `git diff --stat 45b75a5..HEAD --
# tests/ link/ l3/ core/ third_party/` (45b75a5 is the head that entry measured at) names
# exactly one compiled test source, tests/unit/test_link_loop.cpp — T042's wrong-rate script,
# landed via #572/PR #630. test_link_loop is 6145 checks here against the 3130 that leaves.
# Corroborating: the three per-binary figures that entry recorded are byte-identical in this
# run (test_link_busfault 587, test_link_master 313287, test_mock_wire 6372), so none of the
# growth is theirs. This checkpoint's raise is therefore US5 checks arriving, not only the
# ratchet catching up — the opposite of what the two entries above had to record.
# At total-5 the gate still fires if ANY ONE of the 20 binaries stops reporting: the smallest
# (test_link_interfaces, 6 checks) leaves 609579, below the floor — demonstrated by that
# arithmetic over this run's per-binary EXECUTED lines, and only while no binary shrinks to
# 5 checks or fewer, which is a property of the repo's current contents, not a guarantee.
# 616794 = 616799 executed (24 binaries) minus 5 slack — raised 2026-09-27 at the T050/#68
# final polish checkpoint of feature 002 (contracts/tooling.md "pipeline.sh": "raised to the
# new total minus 5, never lowered"). Was 609580. Measured on the ctest path at this commit.
# Where the +7214 since the entry above's 609585 comes from, and what it is NOT (rule 11):
# 20 binaries became 24, and all four additions are feature 003 (host-core-engine) work, not
# this feature's — `git diff --name-status --diff-filter=A 7f51da1..HEAD -- tests/unit
# tests/property` (7f51da1 is the commit that set 609580) names exactly
# test_core_callback_queue (2411 checks here, added by b49da5d/#685), test_core_types (845,
# d883b19/#682), test_mock_l3_node (3168, 207ab50, spec 003 T013) and test_l3_bp_slot_map
# (465, c6f513b/#676) = 6889 of the 7214. The remaining +325 is growth inside binaries that
# already existed: test_link_busfault is 833 here against the 587 that entry recorded (+246),
# and the last +79 is measured but NOT attributed, because the per-binary figures for the rest
# were never recorded at that raise. So this final F2 checkpoint raise is the ratchet catching
# up to F003 binaries landing on main, NOT T001-T049 checks arriving — those were already
# inside 609580, which is the opposite of what a "sum of what this feature added" reading of
# SC-009 would predict, and is recorded here rather than smoothed over.
# At total-5 the gate still fires if ANY ONE of the 24 binaries stops reporting: the smallest
# (test_link_interfaces, 6 checks) leaves 616793, below the floor — demonstrated by that
# arithmetic over this run's per-binary EXECUTED lines, and only while no binary shrinks to
# 5 checks or fewer, which is a property of the repo's current contents, not a guarantee.
# 1686409 = 1686414 executed (25 binaries) minus 5 slack — raised 2026-10-07 at the T024/#695
# US1 checkpoint of feature 003 (contracts/tooling.md "pipeline.sh": "raised to the new total
# minus 5, never lowered"). Was 616794. Measured on the ctest path at this commit.
# Where the +1069615 since the entry above's 616799 comes from (rule 11): one binary,
# test_core_discovery (1069615 checks here; tests/unit/test_core_discovery.cpp, T017/#688 via
# PR #871). `git diff --name-status --diff-filter=A b994320..HEAD -- tests/unit tests/property`
# (b994320 is the commit that set 616794) names exactly that source, and the other 24 binaries
# sum to 616799, the entry above's total to the check; per binary they are byte-identical to a
# `pipeline.sh codegen build unit` run at b994320 on this host (demonstrated: that run's
# LastTest.log EXECUTED lines against this one's, 24 of 24 equal), so none of the growth is
# theirs. This checkpoint's raise is therefore US1 checks arriving, as a "sum of what this
# feature added" reading of SC-009 predicts — the first of the raises above for which it holds.
# At total-5 the gate still fires if ANY ONE of the 25 binaries stops reporting: the smallest
# (test_link_interfaces, 6 checks) leaves 1686408, below the floor — demonstrated by that
# arithmetic over this run's per-binary EXECUTED lines, and only while no binary shrinks to
# 5 checks or fewer, which is a property of the repo's current contents, not a guarantee.
# 6617363 = 6617368 executed (29 binaries) minus 5 slack — raised 2026-12-20 at the T032/#703
# US2 checkpoint of feature 003 (contracts/tooling.md "pipeline.sh": "raised to the new total
# minus 5, never lowered"). Was 1686409. Measured on the ctest path at this commit; the same
# total printed on all four stage_unit runs taken at this head (reproducible on this host —
# cross-host stability is what CI's own run establishes, not this measurement). One of those
# four was the falsifier: at UNIT_TEST_FLOOR=6617369, one above the total, stage_unit exits 1
# with "executed check count (6617368) below floor (6617369)", so a green run here is evidence
# about the number and not just about the tests (CLAUDE.md working agreements).
# Where the +4930954 since the entry above's 1686414 comes from (rule 11): 25 binaries became
# 29, and the four new ones carry 4930783 of it — test_core_lifecycle 2424761 (T041/#712, US5
# write-first), test_core_events 1847534 (T038/#709, US4 write-first), test_core_scheduler
# 573884 (T025/#696) and test_core_params 84604 (T026/#697).
# `git diff --name-status --diff-filter=A d813b15..HEAD -- tests/unit tests/property`
# (d813b15 is the commit that set 1686409) names exactly those four sources. The remaining
# +171 is two pre-existing binaries whose own sources that same diff lists as MODIFIED:
# test_core_discovery 1069734 here against the 1069615 the entry above records (+119) and
# test_core_types 897 against the 845 the 002-final entry above records (+52). +119 +52 = the
# whole +171, so the closure is exact and no third binary is hiding inside it.
# Of the 25 pre-existing binaries only three have ANY input in that diff — those two plus
# test_mock_l3_node, via tests/support/mock_l3_node.{cpp,hpp} (grep: that support source is
# used by test_mock_l3_node, test_core_discovery and the four new binaries, and by nothing
# else), and test_mock_l3_node is 3168 here, byte-identical to the figure the 002-final entry
# records. The other 22 have no changed source of their own and CMakeLists.txt's only change
# in that range is the four additive omgp_add_catch_test lines (no flag, no preset), so their
# counts are unchanged BY CONSTRUCTION from the diff on this host's toolchain — not merely by
# aggregate arithmetic; seven of them (test_link_master 313287, test_mock_wire 6372,
# test_core_callback_queue 2411, test_link_loop 6145, test_link_busfault 833,
# test_l3_bp_slot_map 465, test_link_interfaces 6) additionally match the per-binary figures
# the entries above record, byte-for-byte. The remaining 15 are assumed equal on that
# construction; no entry above records their figures to check them against.
# So this raise is NOT "the checks US2 added": two of its four new binaries (test_core_events,
# test_core_lifecycle) are US4's and US5's write-first suites, which landed on main ahead of
# this checkpoint. It is the ratchet catching up to every binary added since the US1
# checkpoint, and that is recorded here rather than smoothed into an SC-009 story.
# At total-5 the gate still fires if ANY ONE of the 29 binaries stops reporting: the smallest
# (test_link_interfaces, 6 checks) leaves 6617362, below the floor — demonstrated by that
# arithmetic over this run's per-binary EXECUTED lines, and only while no binary shrinks to
# 5 checks or fewer, which is a property of the repo's current contents, not a guarantee.
# 6831186 = 6831191 executed (30 binaries) minus 5 slack — raised 2026-12-20 at the T037/#708
# US3 checkpoint of feature 003. 003 has no contracts/tooling.md, so the "minus 5, never
# lowered" slack rule is carried over from specs/002-trunk-link-layer/contracts/tooling.md
# ("unit") and from this feature's own T024/#695 and T032/#703 raises above, which both used
# it — assumed to still bind, not derived from a 003 artefact. Was 6617363. Measured on the
# ctest path at this commit.
# Where the +213823 since the entry above's 6617368 comes from (rule 11): one binary,
# test_core_channel (213823 checks here; tests/unit/test_core_channel.cpp, T033/#704 via
# PR #1085). 29 binaries became 30, and the delta is that binary's count EXACTLY — the other
# 29 sum to 6617368, the entry above's total to the check (demonstrated: this run's 30
# EXECUTED lines, summed, minus test_core_channel's). `git diff --name-status 099728d..HEAD
# -- tests/unit tests/property` (099728d is the commit that set 6617363) names exactly that
# one addition, and CMakeLists.txt's only change in that range is the single additive
# omgp_add_catch_test line for it (no flag, no preset, no removal).
# What that closure does NOT establish, stated rather than smoothed: the same range MODIFIES
# core/core_engine.{cpp,hpp} and core/core_types.hpp (T034-T036, #705-#707), which are inputs
# to all eight test_core_* binaries, so their counts are NOT unchanged by construction here —
# unlike the l3/link binaries, which have no changed source of their own and are unchanged by
# construction from that diff on this host's toolchain. They are unchanged by MEASUREMENT: all
# seven pre-existing ones match the figures the T032 entry above records, byte-for-byte
# (test_core_lifecycle 2424761, test_core_events 1847534, test_core_discovery 1069734,
# test_core_scheduler 573884, test_core_params 84604, test_core_callback_queue 2411,
# test_core_types 897), and the 29-binary aggregate closes exactly, so no compensating pair is
# hiding inside it. The remaining 15 binaries' figures are recorded by no entry above; they are
# assumed equal on the no-changed-input construction.
# So this raise IS "the checks US3 added", the SC-009-style reading that held at T024/#695 and
# did not at T032/#703: test_core_channel is US3's own write-first suite and is the whole delta.
# At total-5 the gate still fires if ANY ONE of the 30 binaries stops reporting: the smallest
# (test_link_interfaces, 6 checks) leaves 6831185, below the floor — demonstrated by that
# arithmetic over this run's per-binary EXECUTED lines, and only while no binary shrinks to
# 5 checks or fewer, which is a property of the repo's current contents, not a guarantee.
# 6831186 HELD, not raised, at the T040/#711 US4 checkpoint of feature 003 (2026-12-20): there
# was nothing to raise it by. stage_unit printed `unit: executed 6831191 check(s) (ctest path)`
# over `unit: verified 30 test binaries` — the same total, over the same 30 binaries, that the
# T037 entry above records — so total-5 is the value already set, and the ratchet's "never
# lowered" direction leaves it alone. This entry exists so the next reader does not conclude the
# checkpoint skipped its measurement.
# Why the delta is zero, and why that is not a measurement accident (rule 11): the ONLY change
# between 87577cc (the commit that set 6831186) and this checkpoint's base is 46 lines of prose
# in specs/003-host-core-engine/tasks.md — `git diff --name-status 87577cc..HEAD` names that one
# file, and `git diff 87577cc..HEAD -- tests/ core/ link/ l3/ CMakeLists.txt protocol/ tools/`
# is EMPTY. Every input to every binary is byte-identical, so the count is unchanged BY
# CONSTRUCTION; the run above is confirmation, not the argument. Per binary it also closes
# exactly: the 29 Catch2 binaries' "All tests passed (N assertions...)" lines sum to 6831183 and
# test_smoke prints EXECUTED: 8 (demonstrated: this run's build/native/Testing/Temporary/
# LastTest.log), and all 14 figures that any entry above records match byte-for-byte
# (test_core_events 1847534, test_core_lifecycle 2424761, test_core_channel 213823,
# test_core_discovery 1069734, test_core_scheduler 573884, test_core_params 84604,
# test_core_callback_queue 2411, test_core_types 897, test_link_master 313287, test_mock_wire
# 6372, test_link_loop 6145, test_link_busfault 833, test_mock_l3_node 3168,
# test_link_interfaces 6).
# What that means for the SC-009-style "sum of what this story added" reading: it fails here, as
# it did at 002's T050/#68 and at T032/#703. US4's own suite (test_core_events, 1847534 checks,
# 29 cases) was already inside 6617363 — it landed on main via PR #952 (T038/#709 write-first,
# T039/#710 implementation) BEFORE the US2 checkpoint measured, which the T032 entry above
# already states in as many words. So US4's checks were ratcheted in two checkpoints early and
# this one has an empty delta. Recorded rather than smoothed, and raised as a question about the
# criterion in docs/OPEN-QUESTIONS.md, 2026-12-20, "T040 (#711): a checkpoint's
# `UNIT_TEST_FLOOR` clause can have nothing left to raise".
# The gate is still live at this value, by the falsifier the working agreements ask for: at
# UNIT_TEST_FLOOR=6831192, one above the total, stage_unit exits 1 with "executed check count
# (6831191) below floor (6831192)" while all 30 binaries still report Passed (demonstrated — that
# run was taken on this branch and the constant reverted in the same session, so the green run
# certified for T040 is evidence about the NUMBER and not only about the tests).
# 7599771 = 7599776 executed (33 binaries) minus 5 slack — raised 2026-12-21 at the T044/#715
# US5 checkpoint of feature 003 (slack rule carried over exactly as the T037 entry above states).
# Was 6831186. Measured on the ctest path with main merged in AT THE NAMED SHA 72fec1b (PR #1208,
# task/1124): stage_unit printed `unit: executed 7599776 check(s) (ctest path)` over
# `unit: verified 33 test binaries` and `100% tests passed out of 33`, and the 33 EXECUTED lines
# in build/native/Testing/Temporary/LastTest.log sum to that total exactly (summed by hand).
# Read that sha, not "this commit". This entry has now been restated TWICE on the same PR, both
# times because main moved while the PR was open and the committed number was true only of a tree
# the branch no longer merged into:
#   (1) 6995276 = 6995281 over 30 binaries, on a base taken 59 seconds before PR #1156 put
#       test_core_response_filter and test_core_response_filter_property on main;
#   (2) 7079685 = 7079690 over 32 binaries at 36592bb, overtaken when PR #1168 (ba39dcc) added
#       test_core_descriptor_read, making 33 — caught by the review of PR #1201, not by a gate.
# Nothing mechanically ties this constant to the sha it was measured at; closing that gap is a
# FOLLOW-UP issue off that review, not something this entry does. What the anchor does buy: a
# base that later ADDS checks leaves the gate green with surplus slack, because the ratchet only
# moves up — so a stale entry here is an under-ratchet, never a false red.
# Where the +768585 since the T040 entry's 6831191 comes from (rule 11), in the three anchored
# hops the base actually took.
# Hop 1, c1aa7f7..36592bb, +248499 over 30 -> 32 binaries: `git diff --name-status
# c1aa7f7..36592bb -- tests/unit tests/property tests/support CMakeLists.txt protocol` (c1aa7f7
# holds 6831186) is ten M lines and TWO A lines. The two A lines are new binaries, registered by
# the only CMakeLists.txt change in the range, two additive omgp_add_catch_test lines (no flag,
# no preset, no removal): test_core_response_filter 80041 and test_core_response_filter_property
# 116 = +80157. Four binaries with a recorded T040-era figure grew: test_core_channel
# 213823 -> 322704 (+108881), test_core_params 84604 -> 138930 (+54326), test_core_lifecycle
# 2424761 -> 2429013 (+4252), test_mock_l3_node 3168 -> 3277 (+109) = +167568. 80157 + 167568 =
# 247725; the last +774 sits in the aggregate of the 16 binaries no entry records per-binary — it
# is measured but NOT attributed to one binary. test_link_responder (83376 here; its source is in
# the M list, via the #527 work) is the likely carrier, and that is an assumption — the generated
# header also changed with the YAML in that range.
# Hop 2, 36592bb..ba39dcc, +472831 over 32 -> 33 binaries, and this one closes EXACTLY with no
# remainder: PR #1168 added tests/unit/test_core_descriptor_read.cpp (472748 checks, registered
# by the single additive omgp_add_catch_test line at CMakeLists.txt:134) and modified
# tests/unit/test_core_discovery.cpp, which went 1069734 -> 1069817 (+83). 472748 + 83 = 472831,
# and 7079690 + 472831 = 7552521, the total stage_unit printed at that base on this host.
# Hop 3, ba39dcc..72fec1b, +47255 over the same 33 binaries, also exact: PR #1208 modified
# tests/unit/test_core_channel.cpp, which went 322704 -> 369959. No binary was added or removed
# (`git diff --name-status ba39dcc..72fec1b` names four files, no CMakeLists.txt change). That
# hop also modified core/core_engine.{cpp,hpp} and core/core_types.hpp, which are inputs to every
# test_core_* binary, so THOSE counts are not unchanged by construction — they are unchanged by
# MEASUREMENT: test_core_lifecycle 2429013, test_core_events 1847534, test_core_discovery
# 1069817, test_core_scheduler 573884, test_core_params 138930, test_core_callback_queue 2411,
# test_core_types 897, test_core_response_filter 80041, test_core_response_filter_property 116 and
# test_core_descriptor_read 472748 are each byte-identical to the hop-2 run, so no compensating
# pair is hiding inside the aggregate. The other 22 binaries (l3, link, smoke) have no changed
# input of their own in that hop and are unchanged BY CONSTRUCTION; their figures match that run
# too. All 33 per-binary EXECUTED lines are listed in the commit message.
# So this raise is still NOT "the checks US5 added" in the SC-009 sense: US5's own suite
# test_core_lifecycle (T041/#712, implementation T042/T043 in PR #1064, before c1aa7f7) had all
# 2424761 of its original checks inside the floor since T032/#703, and contributes only the +4252
# that #1126 added to it on main after T043. The rest is post-T040 growth in existing binaries
# plus the three binaries #1156 and #1168 added — the same "ratchet catching up" reading as T032
# and T040.
# At total-5 the gate still fires if ANY ONE of the 33 binaries stops reporting: the smallest
# (test_link_interfaces, 6 checks) leaves 7599770, below the floor — demonstrated by that
# arithmetic over this run's per-binary EXECUTED lines, and only while no binary shrinks to
# 5 checks or fewer, which is a property of the repo's current contents, not a guarantee. Hop 2
# falsified exactly this sentence for the previous value: that tree executed 7552521 against a
# floor of 7079685, so 472836 of surplus slack let the 25 smallest of its 33 binaries (384604
# checks, summed by hand) stop reporting with the COUNT gate still green. (The PR #1201 review
# put it at "28 of the 32"; that bound does not hold — keeping only the four largest leaves
# 5920248, BELOW 7079685, so the gate would have fired. 25 is the figure; the finding stands.)
# The SET gate, tools/check_test_set.py, would still have named any binary that vanished BY NAME;
# the live exposure was checks disappearing from inside surviving binaries. So the sentence above
# is re-derived at this total, not carried over.
# The gate is live at this value by the falsifier: at UNIT_TEST_FLOOR=7599777, one above the
# total, `./pipeline.sh unit` printed "executed check count (7599776) below floor (7599777)"
# while all 33 binaries passed (demonstrated on this branch; constant reverted before commit).
# 10682823 = 10682828 executed (35 binaries) minus 5 slack — raised 2026-12-22 at the T049/#720
# final polish checkpoint of feature 003 (slack rule carried over exactly as the T037 entry above
# states). Was 7599771. Measured on the ctest path at 157636a (main at branch point; this
# branch changes only this comment, this constant and docs/OPEN-QUESTIONS.md, none of them an
# input to any binary): stage_unit printed `unit: executed 10682828 check(s) (ctest path)` over
# `unit: verified 35 test binaries`, and the 35 EXECUTED lines in
# build/native/Testing/Temporary/LastTest.log sum to that total exactly.
# Where the +3083052 since the T044 entry's 7599776 comes from (rule 11), one hop, 039b0a6
# (the commit that set 7599771) ..157636a. `git diff --name-status 039b0a6..157636a -- tests/unit
# tests/property tests/support CMakeLists.txt protocol` is two A lines and five M lines, and
# CMakeLists.txt's only change is two additive omgp_add_catch_test lines (no flag, no preset, no
# removal) registering the two A lines, which are new binaries: test_core_busy_budget 1179257
# (#157; added by 2e73261) and test_core_descriptor_admission 608075 (#160; added by 5c63fda) =
# +1787332 — neither adding commit is an ancestor of 039b0a6 (`git merge-base --is-ancestor`,
# both false), so neither is inside the old floor. Three binaries with a figure recorded at T044
# moved: test_core_descriptor_read 472748 -> 1481492 (+1008744; its source is in the M list, #161
# follow-ups), test_core_discovery 1069817 -> 1359727 (+289910; source in the M list) and
# test_core_response_filter 80041 -> 77107 (-2934). +1787332 +1008744 +289910 -2934 = +3083052,
# the whole delta, so the closure is exact and no compensating pair hides in the aggregate.
# The -2934 is a binary that SHRANK with its own source unchanged (test_core_response_filter.cpp is
# not in the M list). Its assertions run once per transcript line and per delivery, and core/
# changed in the range (trunk §7's ERR_BUSY back-off, #157), so fewer lines is the likely cause —
# ASSUMED, not demonstrated; no case was removed or renamed (the SET gate names the same 35).
# test_mock_l3_node 3277 and test_mock_wire 6372 are byte-identical to the T044 figures although
# tests/support/mock_{l3_node,wire}.cpp are in the M list, and every other test_core_* figure
# recorded there matches byte-for-byte (lifecycle 2429013, events 1847534, scheduler 573884,
# params 138930, channel 369959, callback_queue 2411, types 897, response_filter_property 116).
# The l3/link binaries have no changed source of their own and are unchanged in aggregate by the
# exact closure above; per binary they are assumed equal, as at T044.
# What it is NOT, in the SC-009 sense: none of the growth is T001-T048 test content arriving —
# feature 003's write-first suites were all inside the floor by T044. At f376613 (the head #720's
# body was read at; an ancestor of 157636a) no tests/unit/test_core_*.cpp existed at all, so all
# twelve here postdate it; ten were already counted in 7599771, and the two A lines above are the
# #157/#160 follow-up suites. This final raise is the ratchet catching up to post-T044 growth.
# At total-5 the gate still fires if ANY ONE of the 35 binaries stops reporting: the smallest
# (test_link_interfaces, 6 checks) leaves 10682822, below the floor — demonstrated by that
# arithmetic over this run's per-binary EXECUTED lines, and only while no binary shrinks to
# 5 checks or fewer, which is a property of the repo's current contents, not a guarantee.
# The gate is live at this value by the falsifier: at UNIT_TEST_FLOOR=10682829, one above the
# total, `./pipeline.sh unit` printed "executed check count (10682828) below floor (10682829)"
# and exited 1 while all 35 binaries passed (demonstrated on this branch; constant reverted
# before commit). That run also reproduced the total on a second stage_unit run at this head.
# The floor is the COUNT gate. The SET gate — every tests/{unit,property}/test_*.cpp compiled,
# registered and executed, by name — is tools/check_test_set.py in stage_unit (#133).
# Raised 2026-12-22 by #1113 (the #1066/#1061 cases plus post-10682828 growth on main) to the same
# total-5 rule: total 11704794 at that branch's head after the review-fix round (the owed-report
# counting case added 3199 checks over the 11701595 counted before it); at
# UNIT_TEST_FLOOR=11704795 `./pipeline.sh unit` printed "executed check count (11704794) below
# floor (11704795)" (demonstrated on that branch; constant reverted before commit). Total-6
# (test_link_interfaces stopping) is 11704788, below the floor — arithmetic, as above.
# Raised again 2026-12-22 by #1113's review-fix round 2 (the two cancelled-owed-report cases, red
# team round 2 finding 1, added 6405 checks): total 11711199, floor total-5.
# Raised again 2026-12-22 by #1113's review-fix round 3 (review round 4 finding 1): round 2's
# floor was left at 11711194 after commit 5603342 added the two mutant-killing cases
# (tests/unit/test_core_lifecycle.cpp), which took the total to 11716985 — total-5791, so the
# "total-5" rule above had stopped holding and the smallest binary stopping would no longer have
# fired the gate. Restored to the rule: total 11716985, floor total-5 = 11716980 (demonstrated by
# `./pipeline.sh build unit` at 5603342: "executed 11716985 check(s) (ctest path)", 35/35 passed).
# Total-6 (test_link_interfaces, still the smallest at 6 checks in this run's per-binary EXECUTED
# lines) is 11716979, below the floor — arithmetic, as above, and a property of the repo's current
# contents. The gate is live at this value by the falsifier: at UNIT_TEST_FLOOR=11716986, one above
# the total, `./pipeline.sh unit` printed "executed check count (11716985) below floor (11716986)"
# and exited 1 while all 35 binaries passed (demonstrated on this branch; constant reverted before
# commit).
# Raised again 2026-12-26 by #1113's review-fix round 4 (review round 6 finding 2). Round 3's
# figures above were measured LOCALLY at 5603342; the gate runs on CI's `pull_request` MERGE REF,
# and at 31cee179 that ref counted more: the review reports "unit: executed 11728632 check(s)"
# for run 51158919304 (NOT EXAMINED here — the job log is not reachable from this sandbox, so
# that figure is the reviewer's), i.e. ~11652 above the 11716980 floor, not 5. The merge ref
# carries main's growth, so "total-5" was true of the local tree and FALSE of the tree gated.
# 5634ac6 merges origin/main into the branch, so the two trees agreed there, and the floor is
# re-ratcheted to the MERGED tree's measured total: 12154661 over 36 binaries (the 36th,
# test_core_evidence, came from main), demonstrated by `./pipeline.sh build unit` at 5634ac6 —
# "100% tests passed out of 36", "unit: executed 12154661 check(s) (ctest path)". Floor =
# total-5 = 12154656. Total-6 (test_link_interfaces, still the smallest at 6 checks in this run's
# per-binary EXECUTED lines) is 12154655, below the floor — arithmetic over this run's log, and a
# property of the repo's current contents. WHICH ENVIRONMENT: measured locally on the merged tree.
# It equals CI's merge ref only while main does not move; a later main merge re-opens the margin
# (gate weaker, never falsely red) and a main commit that REMOVES checks could push CI below this
# floor (falsely red). Deriving the floor mechanically, or naming the measuring environment in
# specs/002-trunk-link-layer/contracts/tooling.md:53, is the proposed follow-up, not done here.
# The gate is live at this value by the falsifier: at UNIT_TEST_FLOOR=12154662, one above the
# total, `./pipeline.sh unit` printed "executed check count (12154661) below floor (12154662)" and
# exited 1 while all 36 binaries passed (demonstrated at 5634ac6; constant reverted before
# commit). That run also reproduced the total — 12154661 again, so it is not seed-dependent.
# Raised again 2026-12-26 for the merge of main at #1482 (#1355's and #1127's cases): total 12248673
# over 36 binaries on that merged tree, floor total-5 = 12248668. Falsifier, demonstrated there: at
# 12248674, one above the total, `./pipeline.sh unit` printed "executed check count (12248673) below
# floor (12248674)". A later merge of main re-opens the margin, as the note above says.
# Raised again 2026-12-26 by #1112 (the switch-burst case in test_core_events), on the tree that
# merges main at #1374: total 12357814 over 36 binaries, floor total-5 = 12357809. Falsifier,
# demonstrated there: at 12357815, one above the total, `./pipeline.sh unit` printed "executed check
# count (12357814) below floor (12357815)".
# Raised again 2026-12-26 by #1322 (the windowed-demotion cases in test_core_scheduler), on the tree
# that merges main at #1371 (2a425d8): total 12494587 over 36 binaries, floor total-5 = 12494582 —
# demonstrated by `./pipeline.sh build unit` at that head, "100% tests passed out of 36", "unit:
# executed 12494587 check(s) (ctest path)", and the same figure is what CI's native job measured on
# its merge ref for this head (run 52013521682, read from the review comment, NOT EXAMINED here).
# Total-6 (test_link_interfaces, still the smallest at 6 checks in this run's per-binary EXECUTED
# lines, the next smallest being test_smoke at 8) is 12494581, below the floor — arithmetic over the
# 36 EXECUTED lines of this run's build/native/Testing/Temporary/LastTest.log, which sum to the
# 12494587 printed above, and a property of the repo's current contents, not a guarantee.
# WHICH ENVIRONMENT: measured locally on this branch's merged tree. origin/main has since moved to
# 09dac2f (#1517), whose commits touch only .github/workflows/ and tools/refimpl/, so no unit-test
# source differs between this tree and CI's merge ref and the two counts agree; a LATER main commit
# that adds checks re-opens the margin (gate weaker, never falsely red) and one that REMOVES checks
# could push CI below this floor (falsely red), exactly as the 2026-12-26 note above records.
# The gate is live at this value by the falsifier: at UNIT_TEST_FLOOR=12494588, one above the total,
# `./pipeline.sh unit` printed "executed check count (12494587) below floor (12494588)" and did not
# reach "pipeline green" while all 36 binaries passed (demonstrated on this branch; constant
# reverted to total-5 before commit).
# Raised again 2026-12-26 on the tree that also merges #1515 (its event-hold cases in
# test_core_events): total 12718014 over 36 binaries, floor total-5 = 12718009. Falsifier, demonstrated
# there: at 12718015, one above the total, `./pipeline.sh unit` printed "executed check count (12718014)
# below floor (12718015)".
# Raised again 2026-12-27 by #1348 (the lifecycle ring's reserve cases), on the tree that merges main
# at 806a333: total 17317618 over 36 binaries, floor total-5 = 17317613. Falsifier, demonstrated
# there: at 17317619, one above the total, `./pipeline.sh unit` printed "executed check count
# (17317618) below floor (17317619)".
# Raised again 2026-12-27 by #1431 (the yield cases in test_core_events), on the tree that merges main
# at a208d00 (#1348): total 18864119 over 36 binaries, floor total-5 = 18864114. #1431's slowest
# cases keep one flag per run where the inner loop once asserted, so that the mutation run can
# finish; an earlier head of that branch therefore carried a higher value, which main never did.
# Falsifier, demonstrated there: at 18864120, one above the total, `./pipeline.sh unit` printed
# "executed check count (18864119) below floor (18864120)".
# Raised again 2026-12-27 by #1352's mutation follow-up (cases in test_core_scheduler and
# test_core_discovery), on the tree that merges main at 639d64e (#1431): total 19104477 over 36
# binaries, floor total-5 = 19104472. Falsifier, demonstrated there: at 19104478, one above the
# total, `./pipeline.sh unit` printed "executed check count (19104477) below floor (19104478)".
# Raised again 2026-12-27 by #1367 (messages that are not answers), on the tree that merges main at
# 870b452 (#1539): total 19808497 over 36 binaries, floor total-5 = 19808492. Falsifier,
# demonstrated there: at 19808498, one above the total, `./pipeline.sh unit` printed "executed
# check count (19808497) below floor (19808498)".
# Raised again 2026-12-28 by #1511 (discovery and parameters take turns), on the tree that merges
# main at e34a877: total 21185484 over 36 binaries, floor total-5 = 21185479. Falsifier,
# demonstrated there: at 21185485, one above the total, `./pipeline.sh unit` printed "executed
# check count (21185484) below floor (21185485)".
# Raised again 2026-12-28 by #1521 (a module's run of unreadable answers), on the tree that merges
# main at e16ae15: total 21243544 over 36 binaries, floor total-5 = 21243539. Falsifier,
# demonstrated there: at 21243545, one above the total, `./pipeline.sh unit` printed "executed
# check count (21243544) below floor (21243545)".
# Raised again 2026-12-28 by #1511's refused turn, on the tree that merges
# main at f471962: total 21374353 over 36 binaries, floor total-5 = 21374348. Falsifier,
# demonstrated there: at 21374354, one above the total, `./pipeline.sh unit` printed "executed
# check count (21374353) below floor (21374354)".
# Raised again 2026-12-28 by #1362 (one filler per descriptor), on the tree that merges
# main and PR #1553 at b2d5c12: total 22558250 over 36 binaries, floor total-5 = 22558245. Falsifier,
# demonstrated there: at 22558251, one above the total, `./pipeline.sh unit` printed "executed
# check count (22558250) below floor (22558251)".
# Raised again 2026-12-28 by #1351 (one silence, one party), on the tree that merges
# main at 128711f: total 23256206 over 36 binaries, floor total-5 = 23256201. Falsifier,
# demonstrated there: at 23256207, one above the total, `./pipeline.sh unit` printed "executed
# check count (23256206) below floor (23256207)".
# Raised again 2026-12-28 by #1558 (16 ids for one backplane), on the tree that merges
# main at 4418d8a: total 23256352 over 36 binaries, floor total-5 = 23256347. Falsifier,
# demonstrated there: at 23256353, one above the total, `./pipeline.sh unit` printed "executed
# check count (23256352) below floor (23256353)".
# Raised again 2026-12-28 by #1530, on a branch from
# main at 0c419aa: total 23257942 over 36 binaries, floor total-5 = 23257937. Falsifier,
# demonstrated there: at 23257943, one above the total, `./pipeline.sh unit` printed "executed
# check count (23257942) below floor (23257943)".
# Raised again 2026-12-28 by #1540, on a branch from
# main at 0c419aa: total 23342143 over 36 binaries, floor total-5 = 23342138. Falsifier,
# demonstrated there: at 23342144, one above the total, `./pipeline.sh unit` printed "executed
# check count (23342143) below floor (23342144)".
# Raised again 2026-12-28 by #1540, on a branch that merges
# main at 689309c: total 23352072 over 36 binaries, floor total-5 = 23352067. Falsifier,
# demonstrated there: at 23352073, one above the total, `./pipeline.sh unit` printed "executed
# check count (23352072) below floor (23352073)".
# Raised again 2026-12-28 by #1566, on a branch from
# main at 357b286: total 23440185 over 36 binaries, floor total-5 = 23440180. Falsifier,
# demonstrated there: at 23440186, one above the total, `./pipeline.sh unit` printed "executed
# check count (23440185) below floor (23440186)".
# Raised again 2026-12-28 by #1535, on a branch from
# main at e58ee18: total 23663559 over 36 binaries, floor total-5 = 23663554. Falsifier,
# demonstrated there: at 23663560, one above the total, `./pipeline.sh unit` printed "executed
# check count (23663559) below floor (23663560)".
# Raised again 2026-12-29 by #1571, on a branch from
# main at 3ed2a63: total 24078179 over 36 binaries, floor total-5 = 24078174. Falsifier,
# demonstrated there: at 24078180, one above the total, `./pipeline.sh unit` printed "executed
# check count (24078179) below floor (24078180)".
# Raised again 2026-12-29 by #1573, on a branch from
# the #1571 branch at bdf9ba8: total 27294834 over 36 binaries, floor total-5 = 27294829. Falsifier,
# demonstrated there: at 27294835, one above the total, `./pipeline.sh unit` printed "executed
# check count (27294834) below floor (27294835)".
# Raised again 2026-12-29 by #1534, on a branch from
# main at aecb202: total 27350317 over 36 binaries, floor total-5 = 27350312. Falsifier,
# demonstrated there: at 27350318, one above the total, `./pipeline.sh unit` printed "executed
# check count (27350317) below floor (27350318)".
# Raised again 2026-12-29 by #1575, on a branch from
# main at 291eac1: total 27585201 over 36 binaries, floor total-5 = 27585196. Falsifier,
# demonstrated there: at 27585202, one above the total, `./pipeline.sh unit` printed "executed
# check count (27585201) below floor (27585202)".
UNIT_TEST_FLOOR=27585196
# How far the executed count may stand above the floor before the stage says so (ruling 2026-12-28,
# docs/OPEN-QUESTIONS.md). A loss smaller than that gap is one the floor cannot see. A warning and
# not a failure: this file is an owned path, so a failure would put every change that adds many
# tests in front of the maintainer. Raise the floor by hand to total-5 when it shows.
UNIT_TEST_FLOOR_SLACK_MAX=500

# unit_floor_check <executed count>: the COUNT gate, both of its directions.
unit_floor_check() {
  if [ "$1" -lt "$UNIT_TEST_FLOOR" ]; then
    echo "unit: executed check count ($1) below floor ($UNIT_TEST_FLOOR) - test filter may be broken" >&2
    return 1
  fi
  if [ $(($1 - UNIT_TEST_FLOOR)) -gt "$UNIT_TEST_FLOOR_SLACK_MAX" ]; then
    echo "unit: executed check count ($1) is more than $UNIT_TEST_FLOOR_SLACK_MAX above floor ($UNIT_TEST_FLOOR) - raise UNIT_TEST_FLOOR in pipeline.sh to $(($1 - 5))" >&2
    if [ -n "${GITHUB_ACTIONS:-}" ]; then   # shown on the run's page, where a passing job's log is not read
      echo "::warning title=UNIT_TEST_FLOOR lags::executed $1, floor $UNIT_TEST_FLOOR - raise it to $(($1 - 5))"
    fi
  fi
}

stage_codegen() {
  # Constants + vectors header from the YAML, then prove the human-authored docs tables
  # still match it (the docs drift guard; spec 001 FR-001, SC-002).
  python3 tools/codegen.py --vectors tests/vectors
  python3 tools/codegen.py --check-docs
}

stage_quality() {
  # Code quality gates: formatting + embedded-path rules. A CI gate since #135 (ci.yml's
  # native job names this stage; before that nothing in CI ran it).
  #
  # The formatter is PINNED in tools/requirements.txt (clang-format==N, a pip wheel) because
  # releases format differently: an unpinned gate would red every PR the day the runner image
  # moved. The stage checks `clang-format --version` against that pin. On a CI runner
  # (GITHUB_ACTIONS/CI set) a missing or mismatched formatter FAILS the stage — the silent
  # `command -v` skip this replaced is exactly the hole #135 closed — so EVERY job that can
  # run this stage must `pip install -r tools/requirements.txt` (the runner image's own
  # clang-format was 18.1.3 on 2026-09-06, not the pin; tools/refimpl/test_quality_stage.py checks each
  # job). Locally it is a disclosed skip with the fix named, and check_embedded still runs.
  # No env override for the binary: one honoured on CI would let a stand-in vouch for files
  # it never read (red team on #167); the tests shadow clang-format on PATH instead.
  local want have
  want=$(sed -n 's/^clang-format==\([0-9][0-9.]*\).*/\1/p' tools/requirements.txt)
  [ -n "$want" ] || { echo "quality: tools/requirements.txt does not pin clang-format==N" >&2; return 1; }
  have=$({ clang-format --version 2>/dev/null || true; } | sed -n 's/.*clang-format version \([0-9][0-9.]*\).*/\1/p')   # `|| true`: an absent binary is a finding, not a crash (set -eo pipefail)
  if [ "$have" = "$want" ]; then
    # Formatted set: the host-side and portable trees. esp32-host/ is NOT in it (pre-existing;
    # follow-up filed from the #167 red team) and third_party/ is vendored.
    local files
    files=$(find core link l3 sim cli transport tools tests -name '*.cpp' -o -name '*.hpp' 2>/dev/null)
    echo "$files" | xargs -r clang-format --dry-run --Werror
    echo "quality: clang-format $want clean ($(echo "$files" | grep -c .) files)"
  elif [ -n "${GITHUB_ACTIONS:-}${CI:-}" ]; then
    echo "quality: clang-format $want is required on CI, found '${have:-none}' — pip install -r tools/requirements.txt" >&2
    return 1
  else
    echo "quality: clang-format $want not on PATH (found '${have:-none}') — formatting NOT checked; pip install -r tools/requirements.txt"
  fi
  # clang-tidy: OFF CI it runs automatically when it is on PATH and a cmake build tree exists
  # (unchanged from before #135 — narrowing it would need a human instruction naming the
  # check, GOVERNANCE §1). ON CI it is opt-in (OMGP_CLANG_TIDY=1): it is not pinned, and
  # build/native/compile_commands.json exists there only on a warm cache — an automatic run
  # would make the gate's verdict depend on cache state and on the runner's analyser version.
  # Nothing in CI ran it before #135. Pinning it and making it a CI gate is a separate decision.
  local tidy_ready=0
  command -v clang-tidy >/dev/null 2>&1 && [ -f build/native/compile_commands.json ] && tidy_ready=1
  if [ -n "${OMGP_CLANG_TIDY:-}" ] && [ "$tidy_ready" -eq 0 ]; then
    echo "quality: OMGP_CLANG_TIDY is set but clang-tidy or build/native/compile_commands.json is missing" >&2
    return 1
  fi
  if [ -n "${OMGP_CLANG_TIDY:-}" ] || { [ "$tidy_ready" -eq 1 ] && [ -z "${GITHUB_ACTIONS:-}${CI:-}" ]; }; then
    find core link l3 -name '*.cpp' 2>/dev/null \
      | xargs -r clang-tidy -p build/native --warnings-as-errors='*'
  elif [ "$tidy_ready" -eq 1 ]; then
    echo "quality: clang-tidy not run on CI (opt-in: OMGP_CLANG_TIDY=1; unpinned, cache-dependent build tree)"
  else
    echo "quality: clang-tidy not run (needs clang-tidy on PATH and a cmake build tree; on CI also OMGP_CLANG_TIDY=1)"
  fi
  # CLAUDE.md rules 1/4/5 for embedded-path code: no heap/exceptions/RTTI, no protocol
  # literals that the YAML defines, spec citations in l3/. Pure Python; runs on every path.
  python3 tools/check_embedded.py
}

stage_build() {
  if command -v cmake >/dev/null 2>&1; then
    cmake --preset native && cmake --build --preset native
  else
    # Bootstrap mode: constrained environments (sandboxes, minimal agent hosts).
    # Same sources, same sanitizers; CMake presets remain the canonical build.
    echo "build: cmake not found -> bootstrap g++ build (sanitizers on)"
    echo "bootstrap build: same sources+sanitizers as CMake preset; ctest/coverage paths not exercised"
    mkdir -p "$BIN"
    # Vendored Catch2 (third_party/catch2/VERSION), compiled once and reused while unchanged;
    # third-party warnings never fail the build, so -Werror is dropped for this object only.
    if [ ! -f "$BIN/catch2.o" ] || [ third_party/catch2/catch_amalgamated.cpp -nt "$BIN/catch2.o" ]; then
      g++ ${CXXFLAGS_BOOT/-Werror/} -Ithird_party/catch2 -c third_party/catch2/catch_amalgamated.cpp -o "$BIN/catch2.o"
    fi
    local support l3srcs linksrcs coresrcs t name
    # canonical.cpp/l3_helper_dispatch.cpp: host-only, used by tests + l3_helper
    support="$(ls tests/support/*.cpp) tools/canonical.cpp tools/l3_helper_dispatch.cpp"
    l3srcs=$(ls l3/*.cpp 2>/dev/null || true)
    linksrcs=$(ls link/*.cpp 2>/dev/null || true)
    # core/ holds only .gitkeep until T015 lands core_engine.cpp, so the glob must tolerate
    # zero matches exactly as the two above do (specs/003-host-core-engine tasks.md T002).
    coresrcs=$(ls core/*.cpp 2>/dev/null || true)
    # One binary per unit_sources() entry, named by basename — so basenames must be unique.
    # test_smoke keeps its own main (linking it with Catch2's main would be a duplicate symbol).
    unit_sources_plain || return 1
    unit_sources_unique || return 1
    while IFS= read -r t; do
      name=$(basename "$t" .cpp)
      if [ "$name" = test_smoke ]; then
        g++ $CXXFLAGS_BOOT "$t" -o "$BIN/test_smoke"
      else
        g++ $CXXFLAGS_BOOT -I. -Il3 -Icore -Itools -Ithird_party/catch2 -Itests/support \
          "$t" $support $l3srcs $linksrcs $coresrcs "$BIN/catch2.o" $WRAP_LDFLAGS -o "$BIN/$name"
      fi
    done < <(unit_sources)
    g++ $CXXFLAGS_BOOT tools/crc_helper.cpp -o "$BIN/crc_helper"
    g++ $CXXFLAGS_BOOT -I. -Il3 -Icore -Itools tools/l3_helper.cpp tools/l3_helper_dispatch.cpp \
      tools/canonical.cpp $l3srcs $linksrcs $coresrcs -o "$BIN/l3_helper"
  fi
}

stage_unit() {
  if command -v ctest >/dev/null 2>&1 && [ -f build/native/CTestTestfile.cmake ]; then
    # Two paths, one predicate each. This one runs whatever cmake registered (ctest sees
    # add_test lines only, so check_test_set.py has to prove every source is in that set);
    # the bootstrap path below runs one binary per SOURCE, which its own stage_build made
    # one-for-one by construction. A cmake build tree with no CTestTestfile takes the
    # bootstrap path and fails by name at the first source with no $BIN binary.
    # The JUnit record is this run's execution evidence (#172 red team: LastTest.log
    # interleaves the tests' stdout with ctest's framing, so a test could forge it; the
    # record's framing is XML the tests cannot write). Deleted first so a stale record can
    # never stand in for this run's. --test-output-size-passed: ctest keeps only the first
    # 1024 bytes of a PASSING test's stdout in the record by default, and EXECUTED: is the
    # LAST line the listener prints, so a chatty green binary would lose its evidence
    # (red team @3880d35). Raised to 10 MB per test; the tool names a truncated record as
    # such. (`--test-output-truncation head` is accepted and ignored by CMake 3.22 — measured.)
    # Pre-run snapshot (red team @f8bce32; the source set @2f40596): the test source set,
    # compile_commands.json, every source's object, the registration set and every registered
    # binary are fingerprinted BEFORE ctest and must be found unchanged after it — a test that
    # writes any of them while running (a forged compile entry + object for a source no target
    # built made escape 2 green; deleting an unregistered source mid-run made escape 1 green,
    # since the tool walks the sources after ctest) is refused.
    # Held in this shell's memory and handed over on stdin, not written under build/, so a
    # running test cannot rewrite the snapshot as well. (A test that reaches this shell's
    # memory, or rewrites tools/check_test_set.py or this script while running, is outside
    # what artefact reading can establish — stated, not covered.)
    rm -f build/native/Testing/junit.xml   # first: a failed snapshot must not leave a stale record either
    local pre
    pre=$(python3 tools/check_test_set.py --snapshot) \
      || { echo "unit: pre-run snapshot of the build artefacts failed (nothing to compare the run against)" >&2; return 1; }
    ctest --preset native --output-on-failure --output-junit Testing/junit.xml \
      --test-output-size-passed 10000000
    # ctest only prints test-binary stdout inline on failure, so on a green
    # run the "EXECUTED: <n>" line lives in ctest's per-test log instead.
    local log="build/native/Testing/Temporary/LastTest.log"
    local n=0
    if [ -f "$log" ]; then
      n=$(grep -o 'EXECUTED: [0-9]\+' "$log" | awk -F': ' '{s+=$2} END{print s+0}') || true
    fi
    n=${n:-0}
    echo "unit: executed $n check(s) (ctest path)"
    # The floor sees a mass loss of checks; it cannot see ONE tests/{unit,property}/test_*.cpp
    # that is built but never add_test-ed, compiled by no target, or DISABLED, while the rest
    # keep the sum above it (#133). check_test_set.py reads compile_commands.json, the objects,
    # `ctest --show-only` and this run's JUnit record, and names every escaped source (or
    # fails when there are no sources at all). The two checks are independent: each reports
    # its own failure, neither masks the other. It runs AFTER the sum because
    # `ctest --show-only` rewrites LastTest.log (the tool restores it, belt and braces).
    local rc=0
    python3 tools/check_test_set.py --ctest --pre - <<<"$pre" || rc=1
    unit_floor_check "$n" || rc=1
    return "$rc"
  else
    # One binary per SOURCE (the same unit_sources() list stage_build compiles): a source
    # whose binary is missing fails by name (#133) instead of dropping out of a walk over
    # build/native/test_*. Every binary runs; its output is always printed (even on failure)
    # and the EXECUTED: lines are summed across binaries for the floor. The same predicate as
    # the ctest path (red team @ceab86f, finding 1): exit 0 alone is not execution — the
    # binary must print `EXECUTED: n` with n > 0, else it is named and the stage fails. A
    # source newer than its binary is named too (@3dde163 finding 2; the ctest path's
    # source-vs-object rule in kind) — an mtime comparison is a control, not a guarantee.
    # Three passes, not one (red team @2f40596 finding 2): the evidence for every source —
    # the source list itself, its binary's existence and freshness, and the binary's identity
    # (dev, ino, size, mtime, ctime; what `stat` shows, as the ctest path's snapshot) — is
    # gathered BEFORE any binary runs, because a binary is arbitrary code that can mint a
    # later source's binary or overwrite it in place. After the run the source list and every
    # identity must be unchanged. Identity by stat is a control, not a guarantee (ctime is
    # what utime cannot put back; root or a moved clock can).
    local total=0 count=0 t bin out rc n srcs
    local -A pre_id
    unit_sources_plain || return 1
    unit_sources_unique || return 1
    srcs=$(unit_sources)   # taken ONCE, before the run; the loops below walk this list, not a fresh find
    while IFS= read -r t; do
      [ -n "$t" ] || continue
      bin="$BIN/$(basename "$t" .cpp)"
      if [ ! -x "$bin" ]; then
        echo "unit: $t: no binary at $bin (not built, or built under another name)" >&2
        return 1
      fi
      if [ "$t" -nt "$bin" ]; then
        echo "unit: $t: source is newer than its binary $bin; rebuild before verifying" >&2
        return 1
      fi
      pre_id[$t]=$(stat -c '%d %i %s %.9Y %.9Z' "$bin")
    done <<<"$srcs"
    while IFS= read -r t; do
      [ -n "$t" ] || continue
      bin="$BIN/$(basename "$t" .cpp)"
      set +e
      out=$("$bin" </dev/null)   # not the loop's source list: a binary reading stdin must not eat it (review @3dde163)
      rc=$?
      set -e
      echo "$out"
      if [ "$rc" -ne 0 ]; then
        echo "unit: $(basename "$bin") failed (exit $rc)" >&2
        return "$rc"
      fi
      n=$(printf '%s\n' "$out" | grep -o '^EXECUTED: [0-9]\+$' | grep -o '[0-9]\+' | tail -1) || true
      if [ -z "$n" ]; then
        echo "unit: $t: $(basename "$bin") exited 0 but printed no EXECUTED line — that is not execution" >&2
        return 1
      fi
      if [ "$n" -eq 0 ]; then
        echo "unit: $t: $(basename "$bin") reported EXECUTED: 0 — no test case executed" >&2
        return 1
      fi
      total=$((total + n))
      count=$((count + 1))
    done <<<"$srcs"
    if [ "$(unit_sources)" != "$srcs" ]; then
      echo "unit: test source set changed during the run (before: $(tr '\n' ' ' <<<"$srcs")— after: $(unit_sources | tr '\n' ' ')) — a test deleted or added a test source? rerun" >&2
      return 1
    fi
    while IFS= read -r t; do
      [ -n "$t" ] || continue
      bin="$BIN/$(basename "$t" .cpp)"
      if [ "$(stat -c '%d %i %s %.9Y %.9Z' "$bin")" != "${pre_id[$t]}" ]; then
        echo "unit: $t: $bin changed during the run (the file that ran is not the file stage_build produced — overwritten by an earlier test?); rebuild and rerun" >&2
        return 1
      fi
    done <<<"$srcs"
    if [ "$count" -eq 0 ]; then
      echo "unit: no test sources under tests/unit, tests/property (nothing to verify is a failure, not a pass)" >&2
      return 1
    fi
    echo "unit: verified $count test binaries (built and executed; bootstrap path)"   # one per source: basenames are unique (checked above)
    echo "unit: executed $total check(s) (bootstrap path)"
    unit_floor_check "$total" || return 1
  fi
}

stage_refimpl() {
  # Ordering dependency (red team @ceab86f, finding 2): tools/refimpl/test_test_set_gate.py's
  # two real-tree controls read build/native's artefacts AND the JUnit record that THIS
  # pipeline's `unit` stage wrote — so `refimpl` must follow `build unit` in the same
  # invocation, as the default list and ci.yml's explicit list both do. Without them the
  # controls skip locally and FAIL on CI (GITHUB_ACTIONS): a bare `./pipeline.sh refimpl`
  # on a runner is a failure, not a pass.
  python3 tools/refimpl/omgp_crc.py
  python3 tools/refimpl/genvectors.py --check   # committed vectors byte-identical to the generator (rule 9; red-team finding 3 on PR #107)
  python3 -m pytest -q -rs tools/refimpl   # reference implementation + tool tests (jinja2/pytest: tools/requirements.txt); -rs names every skip, so a CI log says WHICH blind spot a skip is (#141 review: "3 skipped" was unreadable)
}
stage_diffcheck() { python3 tools/diffcheck.py; }
stage_scenarios() {
  if [ -x "$BIN/scenario_runner" ]; then "$BIN/scenario_runner" tests/scenarios/
  else python3 tools/scenario_lint.py; fi   # lint-only until F4 delivers the runner
}
stage_fuzz() {
  # Optional (not in the default list): libFuzzer smoke over every decoder, clang only.
  # CI deep-verify runs tools/fuzz-smoke.sh 600 directly; FUZZ_SECONDS=… for a longer soak.
  tools/fuzz-smoke.sh "${FUZZ_SECONDS:-60}"
}
stage_esp32() {
  # Codegen runs on the host: the IDF image has no Jinja2, and build/gen/ is inside the mount.
  stage_codegen
  docker run --rm -v "$PWD":/w -w /w/esp32-host "espressif/idf:$(cat IDF_VERSION)" \
    bash -c "idf.py set-target esp32s3 && idf.py build"
}

for s in ${STAGES[@]}; do
  echo "==> stage: $s"
  "stage_$s"
done
echo "==> pipeline green"
