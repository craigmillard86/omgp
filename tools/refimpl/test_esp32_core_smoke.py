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
blanked, so each pins the regressions ITS OWN predicate can see, and nothing more. Five ways to
reach the pre-T045 end state — `core_smoke.cpp.obj` dropped from `libmain.a`, no member of
`libomgp_core.a` in the image, every check green — are pinned, each by a control that applies
the mutant in memory to the REAL file rather than to a sample that can rot away from it:

  - the call replaced by a constant (#1229's measured negative control 1) —
    test_the_app_main_guard_rejects_the_measured_regression;
  - the call LINE excluded by an undefined `CONFIG_` symbol (red team, round 3) —
    test_the_app_main_guard_rejects_a_preprocessor_excluded_call;
  - `app_main` ITSELF excluded by one, with an `#else` branch that drops the call, leaving the
    first definition's braces textually pristine (red team, round 4) —
    test_the_app_main_guard_rejects_a_config_excluded_app_main;
  - the call replaced by a block-scope PROTOTYPE of the same name, which emits no reference and
    needs no preprocessor at all (red team, round 4) —
    test_the_app_main_guard_rejects_a_block_scope_prototype_standing_in_for_the_call;
  - the call replaced by the same prototype spelled as the second declarator of an
    init-declarator list (`uint16_t pad, omgp_core_smoke(void);`), which puts a `,` rather than a
    return type before the name (red team, round 5) —
    test_the_app_main_guard_rejects_a_comma_declaration_standing_in_for_the_call.

A regression that keeps the text and defeats the toolchain some other way is NOT covered:
linker-script or `--gc-sections`/`KEEP` games, a weak definition shadowing the real one, a macro
in some header that expands the call away, or a build-system edit that drops `omgp_core` from
REQUIRES — that last one is the sibling guard's subject
(tools/refimpl/test_esp32_core_component.py).

Comments and string literals are stripped before matching (via check_embedded's own stripper),
so a symbol named only in a comment does not satisfy a reference. That stripper has no
`#`-directive handling (tools/check_embedded.py:99-139), which is why the call-site guard reads
app_main's braces, and tracks the conditional depth AROUND them, rather than counting
occurrences file-wide — see call_site_findings(). Nor is its call-vs-declaration test a parser:
it reads the one token before the name (calls()) against a CLOSED whitelist, so for any token
outside that list the misread direction is red — a call form written that way fails this guard
rather than passing it. That is not the same as "no declaration can read as a call": a
declaration putting a whitelisted token immediately before the name would, and round 5 found one
(a `,`) that the earlier blacklist form admitted. calls() states what its whitelist covers.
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


# Statement keywords that can legally precede a call on the same line — see calls().
STATEMENT_KEYWORDS = frozenset(
    ("return", "if", "while", "for", "switch", "case", "else", "do", "goto"))

# The CLOSED set of punctuation that may immediately precede a call, everything outside it read as
# a declaration (see calls()). `;`, `{` and `}` start a new statement; `=` covers every assignment
# and initialiser form; `(` an inner parenthesis or an enclosing call's first argument. `,` is NOT
# here: it is ambiguous between an argument list and an init-declarator list, and calls() resolves
# it with statement_paren_depth(). `*` is not here either — a pointer return type and a
# multiplication are indistinguishable at one token, so it reads as a declaration.
CALL_PRECEDERS = frozenset("=({};")


def statement_paren_depth(source: str, offset: int) -> int:
    """Unclosed `(` count at `offset`, measured from the start of `offset`'s own statement.

    The statement, not the file, is the unit: `;`, `{` and `}` end one, so an unbalanced
    parenthesis in some earlier statement (or in a `#if` line) cannot leak in. Used by calls() for
    the one case a single token cannot decide — see CALL_PRECEDERS.
    """
    start = max(source.rfind(c, 0, offset) for c in ";{}") + 1
    span = source[start:offset]
    return span.count("(") - span.count(")")


def calls(source: str, member: str) -> bool:
    """True if `source` CALLS `member`; a declaration or prototype of it does NOT count.

    declares() cannot tell the two apart — it is `name (`, and `uint16_t omgp_core_smoke(void);`
    matches that as readily as `omgp_core_smoke()` does. A block-scope prototype is legal C,
    emits no reference, and needs no preprocessor, so it reaches negative control 1's end state
    with nothing for app_main_body() or CONDITIONAL_DIRECTIVE to catch (red team, round 4,
    finding 2; test_the_app_main_guard_rejects_a_block_scope_prototype_standing_in_for_the_call
    applies it in memory to the real file).

    The discriminator is the token immediately before the name, and it is a WHITELIST: an
    occurrence counts as a call only when that token is one of CALL_PRECEDERS, a statement keyword,
    the start of the text, or a `,` at statement_paren_depth() > 0 (an argument separator rather
    than an init-declarator one). A blacklist — skip an identifier or a `*`, accept the rest — is
    what round 5 broke: `uint16_t pad, omgp_core_smoke(void);` declares a function through an
    init-declarator list (C11 6.7, 6.7.6.3) with a `,` before the name, and so read as a call it
    was the fifth silent route to negative control 1's end state
    (test_the_app_main_guard_rejects_a_comma_declaration_standing_in_for_the_call).

    What that establishes, at the strength it carries (CLAUDE.md rule 11): for any preceding token
    OUTSIDE the whitelist, the misread direction is red, not green — a call form written that way
    (`(void)omgp_core_smoke();`, say) fails this guard rather than passing it. It is not a claim
    that no declaration can be read as a call: a declaration placing a whitelisted token
    immediately before the name would be, and this predicate is not a parser. The parenthesised
    declarators that come closest — `uint16_t (omgp_core_smoke)(void);`, `uint16_t
    (*omgp_core_smoke)(void);` — do not match the `name (` regex at all (the name is followed by
    `)`), so they fail the guard too, but that is this spelling's property and not a general one.
    """
    for m in re.finditer(rf"\b{re.escape(member)}\s*\(", source):
        before = source[:m.start()].rstrip()
        if not before:
            return True  # start of the text under test: nothing can precede a declarator
        if before[-1] == ",":
            if statement_paren_depth(source, m.start()) > 0:
                return True  # inside some call's parentheses, so an argument separator
            continue  # at statement level, so an init-declarator separator: a declaration
        if before[-1] in CALL_PRECEDERS:
            return True
        word = re.search(r"([A-Za-z_]\w*)$", before)
        if word and word.group(1) in STATEMENT_KEYWORDS:
            return True
    return False


def test_the_call_matcher_is_not_satisfied_by_a_declaration():
    # Discriminating control for calls(): the predicate declares() uses accepts all five of the
    # declaration forms below, which is round 4's finding 2 and round 5's. The call forms after
    # them must still read as calls, so the fix cannot be "reject everything with a `;`" — nor
    # "reject everything with a `,`", which the argument-list form rules out.
    assert not calls("uint16_t omgp_core_smoke(void);", "omgp_core_smoke")
    assert not calls("    extern uint16_t omgp_core_smoke(void);", "omgp_core_smoke")
    # An init-declarator list (C11 6.7) puts a `,` and not a return type before the declarator;
    # the declarator's parameter-type-list still declares a function (C11 6.7.6.3). Red team,
    # round 5: this is a declaration whose preceding token is neither an identifier nor a `*`.
    assert not calls("uint16_t pad, omgp_core_smoke(void);", "omgp_core_smoke")
    assert not calls("    uint16_t pad, *omgp_core_smoke(void);", "omgp_core_smoke")
    assert declares("uint16_t pad, omgp_core_smoke(void);", "omgp_core_smoke")  # the hole itself
    assert declares("uint16_t omgp_core_smoke(void);", "omgp_core_smoke")  # round 4's hole
    assert calls("    omgp_core_smoke();", "omgp_core_smoke")
    assert calls('printf("%x", omgp_core_smoke());', "omgp_core_smoke")
    assert calls("    return omgp_core_smoke();", "omgp_core_smoke")
    assert calls("    x = omgp_core_smoke();", "omgp_core_smoke")
    assert calls("    if (omgp_core_smoke()) { }", "omgp_core_smoke")
    assert calls("    uint16_t x = 0;\n    x = f(1, omgp_core_smoke());", "omgp_core_smoke")


# `#if`/`#ifdef`/`#ifndef` open a conditional region and `#endif` closes one; `#else`/`#elif`
# switch branches without changing depth. Tracked because a conditional that opens BEFORE
# app_main excludes the function as effectively as one inside its braces (red team, round 4,
# finding 1) — with the difference that the braces themselves stay pristine, so
# CONDITIONAL_DIRECTIVE over the body alone sees nothing.
PP_CONDITIONAL = re.compile(r"^[ \t]*#[ \t]*(if|ifdef|ifndef|elif|else|endif)\b", re.MULTILINE)


def conditional_depth_at(source: str, offset: int) -> int:
    """How many `#if` regions are open at `offset` (0 = unconditionally compiled)."""
    depth = 0
    for m in PP_CONDITIONAL.finditer(source):
        if m.start() >= offset:
            break
        kind = m.group(1)
        if kind in ("if", "ifdef", "ifndef"):
            depth += 1
        elif kind == "endif":
            depth -= 1
    return depth


def test_the_conditional_depth_counter_tracks_open_regions():
    # Discriminating control for conditional_depth_at(): balanced regions before the offset must
    # not count, and #else must not close one.
    sample = "#if 0\nvoid a(void) { }\n#endif\n#ifdef X\nvoid b(void) { }\n#else\nvoid c(void) { }\n"
    assert conditional_depth_at(sample, sample.index("void a")) == 1
    assert conditional_depth_at(sample, sample.index("void b")) == 1
    assert conditional_depth_at(sample, sample.index("void c")) == 1
    assert conditional_depth_at(sample, len(sample)) == 1
    assert conditional_depth_at(sample + "#endif\nvoid d(void) { }\n", len(sample) + 8) == 0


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

    Empty list = main.c defines app_main exactly once, that definition is not itself inside a
    preprocessor conditional, and it CALLS omgp_core_smoke() in its own braces with no directive
    among them. A plain `count("omgp_core_smoke") >= 2` over stripped text is NOT enough:
    check_embedded's stripper branches on `//`, `/* */`, `"` and `'` only
    (tools/check_embedded.py:103-138) and has no `#`-directive handling at all, so text inside
    `#if CONFIG_NOT_DEFINED` survives it verbatim and still counts — the mutant that reaches
    negative control 1's end state (no core_smoke.cpp.obj in libmain.a, no member of
    libomgp_core.a in the image) while compiling and linking green (red team, round 3). Reading
    app_main's braces is in turn not enough for the same conditional placed one scope OUT, and
    neither is `name (` for a call, since a prototype matches it (red team, round 4) — in either
    of its spellings, the second being an init-declarator list (red team, round 5). Each of the
    five mutants is applied in memory to the real file by a control below.
    """
    findings: list[str] = []
    whole = strip(main_c_text)
    openings = list(re.finditer(r"\bapp_main\s*\([^)]*\)\s*\{", whole))
    if len(openings) != 1:
        findings.append(
            f"main.c defines app_main() {len(openings)} times: the guard below reads the first "
            "one, and which of them the toolchain compiles is a preprocessor question this "
            "predicate does not answer")
    body = app_main_body(main_c_text)
    if not calls(body, "omgp_core_smoke"):
        findings.append(
            "app_main()'s own body contains no omgp_core_smoke() call (a declaration is not a "
            "call): core_smoke.cpp.obj is then dropped from libmain.a and the esp32 stage links "
            "none of the host-core engine")
    conditionals = CONDITIONAL_DIRECTIVE.findall(body)
    if conditionals:
        findings.append(
            f"app_main()'s body is preprocessor-conditional (#{', #'.join(conditionals)}): an "
            "undefined CONFIG_ symbol then excludes the call while the text still reads as a "
            "call. Guard the smoke call deliberately if you must, and update this guard with it")
    if openings and conditional_depth_at(whole, openings[0].start()):
        findings.append(
            "app_main()'s own definition is inside a preprocessor conditional: an undefined "
            "CONFIG_ symbol then selects some other branch, leaving these braces pristine and "
            "uncompiled. Guard the smoke call deliberately if you must, and update this guard")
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


def _exclude_app_main_itself_with_an_undefined_config(text: str) -> str:
    """`text` with app_main's WHOLE DEFINITION wrapped in an undefined-CONFIG_ conditional.

    The red team's round-4 attack (finding 1): the `#if` sits one scope OUT, around the function,
    and the `#else` branch is the same function without the smoke call. The first definition's
    braces are then textually pristine — the call is in them and no directive is — so a guard that
    only reads those braces accepts it, while the compiler takes the `#else` branch and emits no
    call at all. Built by locating the definition rather than by matching lines verbatim, so
    reflowing main.c makes this control fail loudly instead of passing vacuously.
    """
    opening = re.search(r"\bapp_main\s*\([^)]*\)\s*\{", text)
    assert opening, "main.c defines no app_main() with a body"
    depth = 0
    for i in range(opening.end() - 1, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                end = i + 1
                break
    else:
        raise AssertionError("app_main()'s body has no closing brace")
    # From the START OF ITS LINE, so the inserted directives begin a line as a real one must.
    start = text.rfind("\n", 0, opening.start()) + 1
    definition = text[start:end]
    assert definition.lstrip().startswith("void app_main"), definition[:40]
    assert "omgp_core_smoke()" in definition, "app_main no longer calls omgp_core_smoke()"
    without = definition.replace(", omgp_core_smoke()", "").replace(", core: 0x%04x", "")
    assert "omgp_core_smoke" not in without, "the #else branch still names the entry point"
    return (text[:start] + "#if CONFIG_OMGP_CORE_SMOKE\n" + definition + "\n#else\n"
            + without + "\n#endif" + text[end:])


def test_the_app_main_guard_rejects_a_config_excluded_app_main():
    # Finding 1 of red team round 4, pinned: same end state as negative control 1 (no
    # core_smoke.cpp.obj in libmain.a, no member of libomgp_core.a in the image), reached by
    # excluding the whole function instead of the call line. The occurrence count cannot see it
    # and neither can app_main's own braces — asserted, not described:
    mutant = _exclude_app_main_itself_with_an_undefined_config(MAIN_C.read_text())
    # The mutant must really be preprocessor-shaped, or this control pins nothing:
    assert PP_CONDITIONAL.search(mutant), "the inserted #if does not start a line"
    assert strip(mutant).count("omgp_core_smoke") >= 2
    assert calls(app_main_body(mutant), "omgp_core_smoke")
    assert not CONDITIONAL_DIRECTIVE.findall(app_main_body(mutant))
    findings = call_site_findings(mutant)
    # Named, not merely non-empty: the two-definitions reason alone would pass this control while
    # the depth predicate did nothing, and a #if with no #else branch has one definition only.
    assert any("own definition is inside a preprocessor conditional" in f for f in findings), findings
    assert any("defines app_main() 2 times" in f for f in findings), findings


def _replace_the_call_with_a_block_scope_prototype(text: str) -> str:
    """`text` with app_main's call replaced by a block-scope prototype of the same name.

    The red team's round-4 attack (finding 2): `uint16_t omgp_core_smoke(void);` at block scope is
    legal C, emits no reference, needs no preprocessor, and matches any `name (` predicate exactly
    as a call does.
    """
    assert text.count(", omgp_core_smoke())") == 1, "app_main's call line has been reflowed"
    stripped = text.replace(", omgp_core_smoke())", ")").replace(", core: 0x%04x", "")
    opening = re.search(r"\bapp_main\s*\([^)]*\)\s*\{", stripped)
    assert opening, "main.c defines no app_main() with a body"
    return (stripped[:opening.end()] + "\n    uint16_t omgp_core_smoke(void);"
            + stripped[opening.end():])


def test_the_app_main_guard_rejects_a_block_scope_prototype_standing_in_for_the_call():
    # Finding 2 of red team round 4, pinned: a declaration is not a call, and only a call makes
    # the linker pull core_smoke.cpp.obj out of libmain.a. No directive is involved, so neither
    # app_main_body() nor CONDITIONAL_DIRECTIVE can help here.
    mutant = _replace_the_call_with_a_block_scope_prototype(MAIN_C.read_text())
    assert strip(mutant).count("omgp_core_smoke") >= 2
    assert not CONDITIONAL_DIRECTIVE.findall(app_main_body(mutant))
    assert declares(app_main_body(mutant), "omgp_core_smoke")  # the hole: `name (` is satisfied
    findings = call_site_findings(mutant)
    assert any("contains no omgp_core_smoke() call" in f for f in findings), findings


def _replace_the_call_with_a_comma_declaration(text: str) -> str:
    """`text` with app_main's call replaced by a comma-declaration of the same name.

    The red team's round-5 attack: `uint16_t pad, omgp_core_smoke(void);` is one declaration with
    an init-declarator list (C11 6.7), the second declarator of which declares a function (C11
    6.7.6.3). Legal C at block scope, emits no reference — and the token before the name is a `,`,
    so a predicate that only skips an identifier or a `*` reads it as a call.
    """
    assert text.count(", omgp_core_smoke())") == 1, "app_main's call line has been reflowed"
    stripped = text.replace(", omgp_core_smoke())", ")").replace(", core: 0x%04x", "")
    opening = re.search(r"\bapp_main\s*\([^)]*\)\s*\{", stripped)
    assert opening, "main.c defines no app_main() with a body"
    return (stripped[:opening.end()] + "\n    uint16_t pad, omgp_core_smoke(void);\n    (void)pad;"
            + stripped[opening.end():])


def test_the_app_main_guard_rejects_a_comma_declaration_standing_in_for_the_call():
    # Red team round 5, pinned: the fifth way to reach negative control 1's end state (no
    # core_smoke.cpp.obj in libmain.a, no member of libomgp_core.a in the image). No preprocessor
    # is involved and app_main's braces are its own, so every predicate but calls() is blind here
    # — asserted, not described:
    mutant = _replace_the_call_with_a_comma_declaration(MAIN_C.read_text())
    whole = strip(mutant)
    openings = list(re.finditer(r"\bapp_main\s*\([^)]*\)\s*\{", whole))
    assert whole.count("omgp_core_smoke") >= 2            # the count form sees nothing
    assert not CONDITIONAL_DIRECTIVE.findall(app_main_body(mutant))
    assert len(openings) == 1
    assert conditional_depth_at(whole, openings[0].start()) == 0
    assert declares(app_main_body(mutant), "omgp_core_smoke")  # the hole: `name (` is satisfied
    findings = call_site_findings(mutant)
    assert any("contains no omgp_core_smoke() call" in f for f in findings), findings


def test_the_statement_paren_depth_counter_separates_an_argument_list_from_a_declarator_list():
    # Discriminating control for the helper calls() resolves its `,` case with: a comma inside a
    # call's own parentheses is an argument separator, one at statement level is a declarator
    # separator. The statement, not the file, is the unit — an unbalanced `(` in an earlier
    # statement must not leak into this one.
    args = "    printf( , omgp_l3_smoke(), omgp_core_smoke());"
    assert statement_paren_depth(args, args.index("omgp_core_smoke")) == 1
    decl = "    uint16_t pad, omgp_core_smoke(void);"
    assert statement_paren_depth(decl, decl.index("omgp_core_smoke")) == 0
    earlier = "    f(a);\n    uint16_t pad, omgp_core_smoke(void);"
    assert statement_paren_depth(earlier, earlier.index("omgp_core_smoke")) == 0
    block = "void app_main(void) {\n    uint16_t pad, omgp_core_smoke(void);"
    assert statement_paren_depth(block, block.index("omgp_core_smoke")) == 0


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
    # descriptor_admission.cpp (#160): its entry point admit_descriptor() is named from
    # core_smoke.cpp, pinned by test_core_smoke_names_an_entry_point_of_every_core_unit below.
    assert units == ["core_engine.cpp", "descriptor_admission.cpp"], (
        f"core/ now holds {units}: core_smoke.cpp must name an entry point from each new "
        "translation unit, and this assertion must be updated to list them")


# One entry point per core/ translation unit the list above names. CoreEngine's are pinned by the
# tests above; descriptor_admission.cpp's is its one public function (#160).
@pytest.mark.parametrize("call", ["admit_descriptor"])
def test_core_smoke_names_an_entry_point_of_every_core_unit(smoke, call):
    assert declares(smoke, call), f"core_smoke.cpp never calls {call}()"
