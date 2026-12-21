"""Shape guard for the ESP32-S3 host-core link-time smoke program (spec 003 T045, issue #716).

The twin of test_esp32_link_smoke.py, and it exists for the measured reason that file's
docstring records. `./pipeline.sh esp32` going green does NOT prove `core/` survives the
Xtensa link: `omgp_core` is a static library, and an archive member that no referenced
symbol pulls in is silently dropped. Before T045 that was `omgp_core`'s actual state — the
component compiled `core/core_engine.cpp` and `esp32-host/build/omgp-host.map` mentioned
`libomgp_core.a` only as two `LOAD` lines, green throughout (measured on #1229, and again as
that PR's "negative control 1": replacing the `omgp_core_smoke()` call in `app_main` with a
constant put the tree back in exactly that state with every check still passing).

So the link-time check has two halves, and this file pins both as SOURCE SHAPE:

  1. `core_smoke.cpp` must reference and DRIVE `CoreEngine`, which is what pulls
     `core_engine.cpp.obj` out of `libomgp_core.a` — and, through the engine's own
     `link::Master` / `link::HealthTracker` members (research.md R-02/R-03), what makes
     T045's "references `CoreEngine`, `link::Master`, `link::HealthTracker`" true;
  2. `app_main` must call `omgp_core_smoke`, which is what pulls `core_smoke.cpp.obj` out of
     `libmain.a` in the first place. Without it (1) is unreachable and the whole file is dead
     weight — the state omgp_core was in before T045.

Plus one thing the link guard has no need of: T045's criterion is that EVERY translation
unit of `omgp_core` links, and the component registers `SRC_DIRS core/`, which today holds a
single `.cpp`. That makes "every" true of the repo's CURRENT CONTENTS, not by construction
(CLAUDE.md rule 11). test_core_has_one_translation_unit_or_this_guard_is_incomplete turns
that control into an enforced one: a second `core/*.cpp` goes red here until someone gives it
its own reference, rather than being silently dropped from the image.

These are static assertions about the sources, NOT proof that the link succeeded: that is the
`esp32` stage's job, and only the IDF toolchain can run it. Nor do they prove the program
behaves correctly on hardware — nothing in CI executes it. What they establish is that the
sources cannot silently regress to a shape in which the `esp32` stage has nothing to check.

Comments and string literals are stripped before matching (via check_embedded's own stripper),
so a symbol named only in a comment does not satisfy a reference.
"""
from __future__ import annotations

import pathlib
import re
import sys

import pytest

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import check_embedded  # noqa: E402  (needs the path insert above)

MAIN_DIR = ROOT / "esp32-host" / "main"
SMOKE = MAIN_DIR / "core_smoke.cpp"
MAIN_C = MAIN_DIR / "main.c"
CORE_DIR = ROOT / "core"


def strip(text: str) -> str:
    """`text` with comments and string literals blanked out."""
    return "\n".join(check_embedded.strip_comments_and_strings(text.splitlines()))


def code(path: pathlib.Path) -> str:
    return strip(path.read_text())


@pytest.fixture(scope="module")
def smoke() -> str:
    return code(SMOKE)


def declares(source: str, member: str) -> bool:
    """True if `source` names `member` as a call/definition, at a word boundary.

    Word boundary rather than plain substring, for the reason test_esp32_link_smoke.py's own
    `declares()` records: a substring form is satisfied by a longer name that contains the
    member (`bit_rate(` inside `set_bit_rate(`), so the guard would check nothing of its own.
    """
    return re.search(rf"\b{re.escape(member)}\s*\(", source) is not None


def test_the_member_matcher_is_not_satisfied_by_a_longer_name():
    # Discriminating check for the guards below, mirroring the link guard's own.
    sample = "void run_superframe(uint64_t t);\nvoid pre_run_superframe(uint64_t t);"
    assert declares(sample, "run_superframe")
    assert not declares("void pre_run_superframe(uint64_t t);", "run_superframe")


# --- half 1: core_smoke.cpp references and drives the engine -----------------------------

# The types T045 names. CoreEngine comes from core/core_engine.cpp, the one member the Xtensa
# link must pull out of libomgp_core.a; link::Master and link::HealthTracker are reached as the
# engine's OWN members (research.md R-02 / R-03), and HealthListener is the seat the tracker
# calls the engine back from, so naming it is what forces dispatch through the -fno-rtti vtable.
REFERENCED_TYPES = ("CoreEngine", "HealthListener", "ByteWire", "Clock")


@pytest.mark.parametrize("sym", REFERENCED_TYPES)
def test_core_smoke_references_the_engine_and_its_seats(smoke, sym):
    assert sym in smoke, f"core_smoke.cpp names no {sym}"


# Constructing an engine references only its constructor; a member call is what forces the rest
# of core_engine.cpp's code to be needed at link time. run_superframe() is also the only one of
# these that reaches the engine's link::Master and link::HealthTracker members at all.
@pytest.mark.parametrize("call", ["run_superframe", "on_notice", "drain_callbacks"])
def test_core_smoke_drives_the_engine_rather_than_only_constructing_it(smoke, call):
    assert declares(smoke, call), f"core_smoke.cpp never calls {call}()"


# --- half 2: app_main calls it (the load-bearing half) -----------------------------------


def test_app_main_calls_the_core_smoke_entry_point():
    # Without this, core_smoke.cpp.obj is dropped from libmain.a and the esp32 stage links no
    # member of libomgp_core.a at all — measured, and green, as #1229's negative control 1.
    main_c = code(MAIN_C)
    assert "omgp_core_smoke" in main_c, (
        "app_main does not call omgp_core_smoke(): core_smoke.cpp.obj is then dropped from "
        "libmain.a and the esp32 stage links none of the host-core engine")
    assert main_c.count("omgp_core_smoke") >= 2, (
        "expected both a declaration and a call of omgp_core_smoke() in main.c")


def test_the_app_main_guard_rejects_the_measured_regression():
    # Discriminating control for the assertion above: #1229's negative control 1 replaced the
    # call with a constant and every check in the tree stayed green. Applied in memory here, to
    # the real file's text, so no file is modified and the control cannot rot away from it.
    nc1 = strip(MAIN_C.read_text().replace("omgp_core_smoke()", "(uint16_t)0"))
    assert nc1.count("omgp_core_smoke") < 2


# --- the "every translation unit" half ----------------------------------------------------


def test_core_has_one_translation_unit_or_this_guard_is_incomplete():
    # esp32-host/components/omgp_core/CMakeLists.txt registers SRC_DIRS core/ (non-recursive),
    # so core/'s own .cpp files ARE omgp_core's translation units. T045 asks that every one of
    # them link; one reference to CoreEngine covers that only while there is exactly one. When a
    # second lands, it needs its own entry point named from core_smoke.cpp — otherwise it is
    # dropped from the image silently, which is the whole failure mode this file guards.
    units = sorted(p.name for p in CORE_DIR.glob("*.cpp"))
    assert units == ["core_engine.cpp"], (
        f"core/ now holds {units}: core_smoke.cpp must name an entry point from each new "
        "translation unit, and this assertion must be updated to list them")
