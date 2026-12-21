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
behaves correctly on hardware — nothing in CI executes it.

What they establish, stated at the strength the predicates actually carry (CLAUDE.md rule 11):
every assertion here is a text match over the sources with comments and string literals
blanked, so each pins the regressions ITS OWN predicate can see, and nothing more. Both halves
of the link are pinned against the two regressions measured on #1229 — the call replaced by a
constant, and the call excluded by an undefined `CONFIG_` symbol — each demonstrated by a
control that applies the mutant in memory to the real file
(test_the_app_main_guard_rejects_the_measured_regression,
test_the_app_main_guard_rejects_a_preprocessor_excluded_call). A regression that keeps the
text and defeats the toolchain some other way is NOT covered: linker-script or
`--gc-sections`/`KEEP` games, a weak definition shadowing the real one, or a build-system edit
that drops `omgp_core` from REQUIRES — that last one is the sibling guard's subject
(tools/refimpl/test_esp32_core_component.py).

Comments and string literals are stripped before matching (via check_embedded's own stripper),
so a symbol named only in a comment does not satisfy a reference. That stripper has no
`#`-directive handling (tools/check_embedded.py:99-139), which is why the call-site guard reads
app_main's braces rather than counting occurrences file-wide — see call_site_findings().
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


def app_main_body(main_c_text: str) -> str:
    """The text between app_main()'s own braces, comments and string literals blanked.

    Brace-scoped rather than whole-file, because the whole file also holds the forward
    declaration — which no object file needs and which satisfies a bare occurrence count on its
    own. Demonstrated, not assumed: with this function returning `strip(main_c_text)` instead,
    test_the_app_main_guard_rejects_the_measured_regression and
    test_the_app_main_guard_rejects_a_preprocessor_excluded_call both go red (measured on #1229,
    review-fix 2, before this body was written).
    """
    source = strip(main_c_text)
    opening = re.search(r"\bapp_main\s*\([^)]*\)\s*\{", source)
    assert opening, "main.c defines no app_main() with a body"
    depth = 0
    for i in range(opening.end() - 1, len(source)):
        if source[i] == "{":
            depth += 1
        elif source[i] == "}":
            depth -= 1
            if depth == 0:
                return source[opening.end():i]
    raise AssertionError("app_main()'s body has no closing brace")


# `#else` and `#elif` are listed too: a body can be reached by the else-branch of a conditional
# that opened before app_main, so an unbalanced tail is as much an escape as a whole `#if` block.
CONDITIONAL_DIRECTIVE = re.compile(r"^\s*#\s*(if|ifdef|ifndef|elif|else)\b", re.MULTILINE)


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
# Fully qualified, and matched at both word boundaries, for the reason references() records.
REFERENCED_TYPES = ("omgp::core::CoreEngine", "omgp::link::HealthListener",
                    "omgp::link::ByteWire", "omgp::Clock")


def references(source: str, sym: str) -> bool:
    """True if `source` names `sym` as a qualified type, bounded at both ends.

    Not a plain substring, for the same reason declares() is not (and which this file's own
    matcher control argued while the type guard still ignored it): the unqualified `Clock` case
    was satisfied by core_smoke.cpp's own `SmokeClock` even with every reference to
    `omgp::Clock` deleted — the guard checked nothing of its own (red team, round 3). The
    leading `(?<![\\w:])` is what stops `omgp::Clock` matching inside a longer qualification,
    and the trailing `\\b` what stops it matching `omgp::ClockAdapter`.
    """
    return re.search(rf"(?<![\w:]){re.escape(sym)}\b", source) is not None


def test_the_type_matcher_is_not_satisfied_by_a_name_merely_ending_in_the_type():
    # Discriminating control for the guard below, the twin of the member matcher's. Under the
    # old substring form the second assertion fails — which is the whole point of it being here.
    own_class_only = "class SmokeClock final {\n  public:\n    uint64_t now_us() { return 0; }\n};"
    assert "Clock" in own_class_only
    assert not references(own_class_only, "omgp::Clock")
    assert references("class SmokeClock final : public omgp::Clock {", "omgp::Clock")
    assert not references("omgp::ClockAdapter a;", "omgp::Clock")


@pytest.mark.parametrize("sym", REFERENCED_TYPES)
def test_core_smoke_references_the_engine_and_its_seats(smoke, sym):
    assert references(smoke, sym), f"core_smoke.cpp names no {sym}"


def test_the_type_guard_rejects_dropping_the_clock_base_class(smoke):
    # The red team's round-3 attack, applied in memory to the real file: with SmokeClock no
    # longer deriving from omgp::Clock the reference is gone, and the old substring form still
    # passed on the file's own class name. (On Xtensa this particular mutant is also a compile
    # error — CoreEngine's constructor takes an omgp::Clock& — so the `esp32` stage catches it
    # too; the guard is here so the assertion checks what it says it checks.)
    mutant = strip(SMOKE.read_text().replace(
        "class SmokeClock final : public omgp::Clock {", "class SmokeClock final {", 1))
    assert mutant != smoke, "the mutation did not apply — core_smoke.cpp's SmokeClock reflowed"
    assert "Clock" in mutant
    assert not references(mutant, "omgp::Clock")


# Constructing an engine references only its constructor; a member call is what forces the rest
# of core_engine.cpp's code to be needed at link time. run_superframe() is also the only one of
# these that reaches the engine's link::Master and link::HealthTracker members at all.
@pytest.mark.parametrize("call", ["run_superframe", "on_notice", "drain_callbacks"])
def test_core_smoke_drives_the_engine_rather_than_only_constructing_it(smoke, call):
    assert declares(smoke, call), f"core_smoke.cpp never calls {call}()"


# --- half 2: app_main calls it (the load-bearing half) -----------------------------------


def call_site_findings(main_c_text: str) -> list[str]:
    """Reasons `main_c_text` does not compile the `omgp_core_smoke()` call unconditionally.

    Empty list = the call is inside app_main's own braces with no preprocessor escape. A plain
    `count("omgp_core_smoke") >= 2` over stripped text is NOT enough: check_embedded's stripper
    branches on `//`, `/* */`, `"` and `'` only (tools/check_embedded.py:103-138) and has no
    `#`-directive handling at all, so text inside `#if CONFIG_NOT_DEFINED` survives it verbatim
    and still counts — the mutant that reaches negative control 1's end state (no
    core_smoke.cpp.obj in libmain.a, no member of libomgp_core.a in the image) while compiling
    and linking green (red team, round 3; the controls below apply both mutants in memory).
    """
    findings: list[str] = []
    whole = strip(main_c_text)
    body = app_main_body(main_c_text)
    if not declares(body, "omgp_core_smoke"):
        findings.append(
            "app_main()'s own body contains no omgp_core_smoke() call: core_smoke.cpp.obj is "
            "then dropped from libmain.a and the esp32 stage links none of the host-core engine")
    conditionals = CONDITIONAL_DIRECTIVE.findall(body)
    if conditionals:
        findings.append(
            f"app_main()'s body is preprocessor-conditional (#{', #'.join(conditionals)}): an "
            "undefined CONFIG_ symbol then excludes the call while the text still reads as a "
            "call. Guard the smoke call deliberately if you must, and update this guard with it")
    if re.search(r"^\s*#\s*(define|undef)\s+omgp_core_smoke\b", whole, re.MULTILINE):
        findings.append("main.c redefines omgp_core_smoke with the preprocessor")
    return findings


def test_app_main_calls_the_core_smoke_entry_point():
    # Without this, core_smoke.cpp.obj is dropped from libmain.a and the esp32 stage links no
    # member of libomgp_core.a at all — measured, and green, as #1229's negative control 1.
    main_c = code(MAIN_C)
    assert "omgp_core_smoke" in main_c, (
        "app_main does not call omgp_core_smoke(): core_smoke.cpp.obj is then dropped from "
        "libmain.a and the esp32 stage links none of the host-core engine")
    assert main_c.count("omgp_core_smoke") >= 2, (
        "expected both a declaration and a call of omgp_core_smoke() in main.c")


def test_the_core_smoke_call_in_app_main_is_unconditional():
    # The assertion above counts occurrences anywhere in the file; this one pins WHERE and
    # UNDER WHAT the one that matters sits. Both mutants it rejects are demonstrated below.
    assert call_site_findings(MAIN_C.read_text()) == []


def test_the_app_main_guard_rejects_the_measured_regression():
    # Discriminating control for the assertions above: #1229's negative control 1 replaced the
    # call with a constant and every check in the tree stayed green. Applied in memory here, to
    # the real file's text, so no file is modified and the control cannot rot away from it.
    nc1 = MAIN_C.read_text().replace("omgp_core_smoke()", "(uint16_t)0")
    assert strip(nc1).count("omgp_core_smoke") < 2
    assert call_site_findings(nc1) != []


def _exclude_the_call_with_an_undefined_config(text: str) -> str:
    """`text` with app_main's call line excluded by a CONFIG_ symbol no Kconfig defines.

    The red team's round-3 attack, built by locating the call rather than by matching the line
    verbatim, so reflowing main.c makes this control fail loudly instead of passing vacuously.
    """
    lines = text.splitlines()
    hits = [i for i, line in enumerate(lines) if "omgp_core_smoke()" in line]
    assert len(hits) == 1, f"expected exactly one omgp_core_smoke() call line, found {len(hits)}"
    i = hits[0]
    lines[i:i + 1] = ["#if CONFIG_OMGP_CORE_SMOKE", lines[i], "#else",
                      lines[i].replace("omgp_core_smoke()", "0"), "#endif"]
    return "\n".join(lines) + "\n"


def test_the_app_main_guard_rejects_a_preprocessor_excluded_call():
    # The second way to reach negative control 1's end state, and the one this PR's own body
    # invites ("Worth a CONFIG_ guard" for the .bss cost). With no Kconfig entry for the symbol
    # that `#if` is `#if 0`: no call is compiled, core_smoke.cpp.obj leaves libmain.a, and no
    # member of libomgp_core.a reaches the image — green through `quality` and `esp32` both.
    mutant = _exclude_the_call_with_an_undefined_config(MAIN_C.read_text())
    # The count form above cannot see it — this is the hole, asserted rather than described:
    assert strip(mutant).count("omgp_core_smoke") >= 2
    assert call_site_findings(mutant) != []


def test_the_body_extractor_takes_only_app_mains_own_braces():
    # Discriminating control for app_main_body(): nested braces close with their own, and
    # directives outside app_main (an #if 0 around some other function) are not its business.
    sample = ("#if 0\nuint16_t omgp_core_smoke(void);\n#endif\n"
              "void app_main(void) {\n    if (1) { omgp_core_smoke(); }\n}\n"
              "#ifndef NDEBUG\nvoid other(void) { }\n#endif\n")
    body = app_main_body(sample)
    assert declares(body, "omgp_core_smoke")
    assert "#if" not in body and "#ifndef" not in body
    assert "other" not in body
    assert call_site_findings(sample) == []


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
