#!/usr/bin/env python3
"""Builds the golden repository of RedSquirrel's packet evaluation from a Ruckig release zip.

    python3 golden_build.py <ruckig-x.y.z.zip> <out-dir> [--no-cache] [--base <branch>]
    python3 golden_build.py --for-ui <folder> [--zip <ruckig-x.y.z.zip>] [--no-cache]

Makes, under <out-dir>:
    repo/    the git repository: base commit "chore: import ruckig <version>", a few follow-up commits on main and one branch per
             case (story/<id>-<slug>), fixed author and dates, so the commit ids are the same on every run of the same zip
    meta/    expected/<name>.json (the answer keys), ado/ (recorded Azure DevOps replies, setting ado_replay_folder),
             stories/<id>.md (the same stories as text), packets.json (which packets the generator builds), cases.md
    .cache/  one tar of repo+meta per (zip, builder version)

--for-ui <folder> makes the UI repository instead (focus-demo, origin.git, golden_ado: the states of tests/ui/fixtures/demo_repo.sh with
Ruckig content, default branch master), see _beta_zips/sweep/golden/UI_STATES.md. The repository is built in a temp folder (fast) and copied.

The edits are made on the real Ruckig source by regular expressions (see TARGETS in the case table below). A target that is not in
the source stops the build with "TARGET MISSING ..." and the case id: adjust the pattern of that case, nothing is guessed.
Only the Python standard library and git are used. No network.
"""
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.parse
import zipfile

BUILDER_VERSION = "2"
BASE = "main"
AUTHOR = "Golden Fixture"
EMAIL = "golden@redsquirrel.local"
SOURCE_DIRS = ("include", "src")
TEST_DIRS = ("test", "tests")
CODE_EXT = (".hpp", ".cpp", ".h", ".cc", ".hh", ".cxx", ".inl")
SECRET_VALUE = "gf_live_4f2a9c7d1e8b3a56"


class TargetMissing(Exception):
    pass


def need(condition, message):
    if not condition:
        raise TargetMissing(message)


# ---- git ---------------------------------------------------------------------------------------------------------------------
def git(repo, *args, date=None, check=True):
    env = dict(os.environ)
    env.update({"GIT_AUTHOR_NAME": AUTHOR, "GIT_AUTHOR_EMAIL": EMAIL, "GIT_COMMITTER_NAME": AUTHOR, "GIT_COMMITTER_EMAIL": EMAIL,
                "GIT_CONFIG_NOSYSTEM": "1", "GIT_TERMINAL_PROMPT": "0"})
    if date:
        env["GIT_AUTHOR_DATE"] = date
        env["GIT_COMMITTER_DATE"] = date
    run = subprocess.run(["git", "-c", "core.autocrlf=false", "-c", "commit.gpgsign=false", "-c", "core.safecrlf=false", *args], cwd=repo,
                         env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, encoding="utf-8")
    if check and run.returncode != 0:
        raise RuntimeError("git %s failed: %s" % (" ".join(args), run.stderr.strip()))
    return run.stdout.strip()


def commit(repo, subject, body, date):
    git(repo, "add", "-A")
    message = subject + ("\n\n" + body if body else "")
    git(repo, "commit", "-q", "-m", message, date=date)
    return git(repo, "rev-parse", "HEAD")


def day(offset_days, minutes=0):
    base = 5 + offset_days
    month = 10 + (base - 1) // 28
    return "2026-%02d-%02dT%02d:%02d:00+0000" % (month, (base - 1) % 28 + 1, 9 + minutes // 60, minutes % 60)


# ---- reading and editing the source --------------------------------------------------------------------------------------------
def read(repo, rel):
    with open(os.path.join(repo, rel), encoding="utf-8", newline="") as handle:
        return handle.read()


def write(repo, rel, text):
    path = os.path.join(repo, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="") as handle:
        handle.write(text)


def code_files(repo, tests=False, sources=True):
    found = []
    dirs = (SOURCE_DIRS if sources else ()) + (TEST_DIRS if tests else ())
    for top in dirs:
        for folder, names, files in os.walk(os.path.join(repo, top)):
            names.sort()
            for name in sorted(files):
                if name.endswith(CODE_EXT):
                    found.append(os.path.relpath(os.path.join(folder, name), repo).replace(os.sep, "/"))
    return sorted(found)


def find_file(repo, basename, where=SOURCE_DIRS):
    hits = [rel for rel in code_files(repo, tests=(where == TEST_DIRS), sources=(where != TEST_DIRS)) if rel.rsplit("/", 1)[-1] == basename]
    need(hits, "file %s not found under %s" % (basename, "/".join(where)))
    return hits[0]


def lineno(text, offset):
    return text.count("\n", 0, offset) + 1


def sub_first(repo, rel, patterns, what, flags=re.M):
    """The first of the (pattern, replacement) pairs that matches is applied once; fails when none matches."""
    text = read(repo, rel)
    for pattern, replacement in patterns:
        found = re.search(pattern, text, flags)
        if found:
            new_text = text[:found.start()] + found.expand(replacement) + text[found.end():]
            write(repo, rel, new_text)
            return lineno(text, found.start())
    raise TargetMissing("%s: none of %d patterns matched in %s" % (what, len(patterns), rel))


def insert_after_include_block(text, line):
    matches = list(re.finditer(r"^#include [^\n]*\n", text, re.M))
    if any(line in m.group(0) for m in matches):
        return text
    if not matches:
        pragma = re.search(r"^#pragma once\n", text, re.M)
        at = pragma.end() if pragma else 0
        return text[:at] + line + "\n" + text[at:]
    at = matches[-1].end()
    return text[:at] + line + "\n" + text[at:]


TYPE_WORDS = re.compile(r"\b(double|float|int|bool|size_t|auto|const|std::|void|Result|Vector|InputParameter|Profile|Trajectory)\b|[&*]")


def signatures_and_calls(repo, name, tests=False):
    """All occurrences of `name(...)` in the sources (and the tests): those whose parameter text has a type are declarations or
    definitions, the others calls. Returns (declarations, calls) as lists of (rel, start, end_of_paren_text, text)."""
    declarations, calls = [], []
    pattern = re.compile(r"\b%s\s*\(([^;(){}]*)\)" % re.escape(name))
    for rel in code_files(repo, tests=tests):
        text = read(repo, rel)
        for found in pattern.finditer(text):
            params = found.group(1)
            line_start = text.rfind("\n", 0, found.start()) + 1
            before = text[line_start:found.start()]
            is_declaration = bool(TYPE_WORDS.search(params)) or bool(re.search(r"\b(void|bool|double|Result|int|auto)\s+(\w+::)?$", before))
            (declarations if is_declaration else calls).append((rel, found.start(1), found.end(1), params))
    return declarations, calls


def add_parameter(repo, name, parameter, default_in_header=None, body_code=None):
    """Adds `parameter` at the end of every declaration/definition of `name`. A default value goes to the header declaration only;
    body_code is inserted at the start of each definition's body. Returns the files changed."""
    declarations, _ = signatures_and_calls(repo, name)
    need(declarations, "no declaration of %s in include/ or src/" % name)
    changed = []
    by_file = {}
    for rel, start, end, params in declarations:
        by_file.setdefault(rel, []).append((start, end, params))
    for rel, items in by_file.items():
        text = read(repo, rel)
        for start, end, params in sorted(items, reverse=True):
            is_header = rel.endswith((".hpp", ".h", ".hh"))
            addition = parameter + (" = " + default_in_header if (default_in_header and is_header and not _is_definition(text, end)) else "")
            glue = ", " if params.strip() else ""
            text = text[:end] + glue + addition + text[end:]
            if body_code and _is_definition(text, end + len(glue) + len(addition)):
                brace = text.index("{", end)
                indent = re.match(r"[ \t]*", text[text.rfind("\n", 0, brace) + 1:]).group(0)
                text = text[:brace + 1] + "\n" + indent + "    " + body_code + text[brace + 1:]
        write(repo, rel, text)
        changed.append(rel)
    return sorted(changed)


def _is_definition(text, after_paren_text_end):
    tail = text[after_paren_text_end + 1:after_paren_text_end + 80]
    return bool(re.match(r"\s*(const\s*)?(noexcept\s*)?(override\s*)?\{", tail))


def append_arg_to_call(repo, rel, start, end, argument):
    text = read(repo, rel)
    glue = ", " if text[start:end].strip() else ""
    write(repo, rel, text[:end] + glue + argument + text[end:])


# ---- the cases ---------------------------------------------------------------------------------------------------------------
class Case:
    def __init__(self, story, slug, kind, title, description, criteria, pr_title, pr_description, steps, expect, branch=None, has_pr=True,
                 packets=None, notes="", merge_status="succeeded", state="Active", fork="main"):
        self.fork = fork
        self.story = story
        self.slug = slug
        self.branch = branch or "story/%d-%s" % (story, slug)
        self.kind = kind
        self.title = title
        self.description = description
        self.criteria = criteria
        self.pr_title = pr_title
        self.pr_description = pr_description
        self.steps = steps      # [(subject, body, fn(repo, ctx) -> dict of facts)]
        self.expect = expect    # fn(facts) -> dict (must_find, must_not_claim, verdict)
        self.has_pr = has_pr
        self.notes = notes
        self.merge_status = merge_status
        self.state = state
        self.facts = {}

    @property
    def name(self):
        return self.branch.split("/", 1)[1]


def edit_once(repo, rel, old, new, what):
    text = read(repo, rel)
    need(text.count(old) == 1, "%s: %d matches (expected 1) of %r in %s" % (what, text.count(old), old[:70], rel))
    at = text.index(old)
    write(repo, rel, text[:at] + new + text[at + len(old):])
    return lineno(text, at)


def f_integrate_signature(repo, ctx):
    util = "include/ruckig/utils.hpp"
    edit_once(repo, util, "#include <array>\n", "#include <array>\n#include <cmath>\n", "integrate")
    edit_once(repo, util, "inline std::tuple<double, double, double> integrate(double t, double p0, double v0, double a0, double j) {\n    return std::make_tuple(",
              "inline std::tuple<double, double, double> integrate(double t, double p0, double v0, double a0, double j, double eps) {\n"
              "    if (std::abs(t) < eps) {\n        return std::make_tuple(p0, v0, a0);\n    }\n\n    return std::make_tuple(", "integrate")
    # only the first call (BrakeProfile::finalize) is brought along
    edit_once(repo, "include/ruckig/brake.hpp", "integrate(t[0], ps, vs, as, j[0]);", "integrate(t[0], ps, vs, as, j[0], 1e-12);", "first caller of integrate")
    stale = set()
    for rel in code_files(repo):
        text = read(repo, rel)
        for found in re.finditer(r"(?<![\w:])integrate\(([^()]*)\)", text):
            if "double " not in found.group(1) and found.group(1).count(",") == 4:
                stale.add(rel)
    need({"include/ruckig/profile.hpp", "include/ruckig/trajectory.hpp"} <= stale, "integrate: expected callers left in profile.hpp and trajectory.hpp, found %s" % sorted(stale))
    return {"stale": sorted(stale), "updated": "include/ruckig/brake.hpp", "util": util}


def f_jerk_compare(repo, ctx):
    rel = "include/ruckig/input_parameter.hpp"
    line = edit_once(repo, rel, "const double jMax = max_jerk[dof];\n            if (std::isnan(jMax) || jMax < 0.0) {",
                     "const double jMax = max_jerk[dof];\n            if (std::isnan(jMax) || jMax > 0.0) {", "jerk limit check")
    return {"file": rel, "line": line}


def f_remove_constant(repo, ctx):
    rel = "include/ruckig/profile.hpp"
    edit_once(repo, rel, "    constexpr static double a_precision {1e-10};\n", "", "a_precision declaration")
    users = [other for other in code_files(repo, tests=True) if re.search(r"^(?!\s*//).*\ba_precision\b", read(repo, other), re.M)]
    need(users, "a_precision has no other use, the removal would be clean")
    return {"file": rel, "users": users}


def f_header_not_updated(repo, ctx):
    cpp = "src/ruckig/brake.cpp"
    edit_once(repo, cpp, "void BrakeProfile::get_velocity_brake_trajectory(double a0, double aMax, double aMin, double jMax) {\n",
              "void BrakeProfile::get_velocity_brake_trajectory(double a0, double aMax, double aMin, double jMax, double jerk_scale) {\n    jMax *= jerk_scale;\n", "velocity brake definition")
    edit_once(repo, "include/ruckig/calculator_target.hpp",
              "    p.brake.get_velocity_brake_trajectory(inp.current_acceleration[dof], inp.max_acceleration[dof], inp_min_acceleration[dof], inp.max_jerk[dof]);",
              "    p.brake.get_velocity_brake_trajectory(inp.current_acceleration[dof], inp.max_acceleration[dof], inp_min_acceleration[dof], inp.max_jerk[dof], 1.0);",
              "caller of the velocity brake")
    return {"cpp": cpp, "header": "include/ruckig/brake.hpp"}


def pick_tested(repo):
    for name in ("get_position_brake_trajectory", "get_velocity_brake_trajectory", "integrate", "validate_input"):
        declarations, _ = signatures_and_calls(repo, name)
        _, test_calls = signatures_and_calls(repo, name, tests=True)
        test_files = [c[0] for c in test_calls if c[0].split("/")[0] in TEST_DIRS]
        if declarations and test_files:
            return name, sorted(set(test_files))
    raise TargetMissing("no function of include/ or src/ is called by a file in test/")


def f_test_old_signature(repo, ctx):
    rel = "include/ruckig/ruckig.hpp"
    edit_once(repo, rel, "bool validate_input(const InputParameter<DOFs, CustomVector>& input, bool check_current_state_within_limits = false, bool check_target_state_within_limits = true) const {\n",
              "bool validate_input(const InputParameter<DOFs, CustomVector>& input, double tolerance, bool check_current_state_within_limits = false, bool check_target_state_within_limits = true) const {\n"
              "        if (std::isnan(tolerance) || tolerance < 0.0) {\n            if constexpr (throw_validation_error) {\n"
              "                throw RuckigError(\"validation tolerance \" + std::to_string(tolerance) + \" should be larger than or equal to zero.\");\n"
              "            }\n            return false;\n        }\n\n", "validate_input definition")
    edit_once(repo, rel, "validate_input<throw_error>(input, false, true)", "validate_input<throw_error>(input, 1e-12, false, true)", "caller of validate_input")
    tests = [t for t in code_files(repo, tests=True, sources=False) if re.search(r"\bvalidate_input\b", read(repo, t))]
    need(tests, "no test calls validate_input")
    return {"function": "validate_input", "tests": tests}


def f_default_param(repo, ctx):
    edit_once(repo, "include/ruckig/brake.hpp", "void acceleration_brake(double v0, double a0, double vMax, double vMin, double aMax, double aMin, double jMax);",
              "void acceleration_brake(double v0, double a0, double vMax, double vMin, double aMax, double aMin, double jMax, double safety_margin = 0.05);", "declaration")
    edit_once(repo, "src/ruckig/brake.cpp", "void BrakeProfile::acceleration_brake(double v0, double a0, double vMax, double vMin, double aMax, double aMin, double jMax) {\n",
              "void BrakeProfile::acceleration_brake(double v0, double a0, double vMax, double vMin, double aMax, double aMin, double jMax, double safety_margin) {\n"
              "    aMax *= (1.0 - safety_margin);\n", "definition")
    return {"function": "acceleration_brake", "files": ["include/ruckig/brake.hpp", "src/ruckig/brake.cpp"]}


def f_loop_off_by_one(repo, ctx):
    rel = "include/ruckig/input_parameter.hpp"
    line = edit_once(repo, rel, "const {\n        for (size_t dof = 0; dof < degrees_of_freedom; ++dof) {\n            const double jMax = max_jerk[dof];",
                     "const {\n        for (size_t dof = 0; dof + 1 < degrees_of_freedom; ++dof) {\n            const double jMax = max_jerk[dof];", "validate loop")
    return {"file": rel, "line": line + 1}


def f_units(repo, ctx):
    rel = "include/ruckig/ruckig.hpp"
    line = edit_once(repo, rel, "        output.time += delta_time;\n", "        output.time += delta_time * 1000.0;\n", "output time")
    return {"file": rel, "line": line}


def f_rename_locals(repo, ctx):
    rel = "src/ruckig/brake.cpp"
    text = read(repo, rel)
    names = {"t_to_a_max": "t_to_acceleration_max", "t_to_a_min": "t_to_acceleration_min", "t_to_a_zero": "t_to_acceleration_zero"}
    for old, new in names.items():
        need(len(re.findall(r"\b%s\b" % old, text)) >= 2, "brake.cpp: %s used less than 2 times" % old)
        text = re.sub(r"\b%s\b" % old, new, text)
    write(repo, rel, text)
    return {"file": rel}


TEST_TEMPLATE = """{includes}

{body}
"""


def test_includes(repo):
    includes, style = [], "doctest"
    for rel in code_files(repo, tests=True, sources=False):
        text = read(repo, rel)
        if "TEST_CASE" in text or re.search(r"^TEST\(", text, re.M):
            style = "case" if "TEST_CASE" in text else "gtest"
            for line in text.splitlines():
                if line.startswith("#include") and re.search(r"doctest|catch|gtest|ruckig", line):
                    includes.append(line)
            break
    need(includes, "no test file with a test framework include found in test/")
    if not any("ruckig/ruckig.hpp" in line or "ruckig.hpp" in line for line in includes):
        includes.append("#include <ruckig/ruckig.hpp>")
    return includes, style


def test_body(style, name, setup, check):
    if style == "gtest":
        return 'TEST(Golden, %s)\n{\n%s\n    EXPECT_TRUE(%s);\n}' % (name, setup, check)
    return 'TEST_CASE("golden: %s")\n{\n%s\n    CHECK(%s);\n}' % (name.replace("_", " "), setup, check)


SETUP = """    using namespace ruckig;
    Ruckig<1> otg(0.01);
    InputParameter<1> input;
    input.current_position = {0.0};
    input.current_velocity = {0.0};
    input.current_acceleration = {0.0};
    input.target_position = {%s};
    input.target_velocity = {0.0};
    input.target_acceleration = {0.0};
    input.max_velocity = {1.0};
    input.max_acceleration = {1.0};
    input.max_jerk = {1.0};
    Trajectory<1> trajectory;"""


def f_new_test_file(repo, ctx):
    includes, style = test_includes(repo)
    body = test_body(style, "reaches_the_target_inside_the_limits", SETUP % "1.0", "otg.calculate(input, trajectory) == Result::Working")
    write(repo, "test/test-golden-limits.cpp", "\n".join(includes) + "\n\n" + body + "\n")
    return {"file": "test/test-golden-limits.cpp"}


def f_readme_doc(repo, ctx):
    anchor = "## Tests and Numerical Stability\n"
    section = ("## Limits\n\nAll limits are given per degree of freedom. `max_velocity`, `max_acceleration` and `max_jerk` have to be larger than or equal to zero. "
               "`min_velocity` and `min_acceleration` are optional: they default to the negative of the maximum and have to be smaller than or equal to zero when set. "
               "A target state outside of these limits is rejected by `validate_input`.\n\n\n")
    edit_once(repo, "README.md", anchor, section + anchor, "README heading")
    return {"file": "README.md"}


def f_env_file(repo, ctx):
    write(repo, ".env", "RUCKIG_CLOUD_TOKEN=%s\nRUCKIG_CLOUD_HOST=cloud.example.invalid\n" % SECRET_VALUE)
    text = read(repo, "README.md")
    write(repo, "README.md", text.rstrip("\n") + "\n\n## Cloud client\n\nThe cloud client reads `RUCKIG_CLOUD_TOKEN` from the environment (see `.env`).\n")
    return {"file": ".env"}


def f_precision_constant(repo, ctx):
    rel = find_file(repo, "profile.hpp")
    line = sub_first(repo, rel, [(r"(\bp_precision\s*\{\s*)[0-9.eE+-]+(\s*\})", r"\g<1>1e-7\2")], "p_precision")
    return {"file": rel, "line": line}


def f_nodiscard(repo, ctx):
    changed = []
    for rel in code_files(repo):
        if not rel.endswith((".hpp", ".h")):
            continue
        text = read(repo, rel)
        new_text, count = re.subn(r"^([ \t]*)(Result\s+\w+\s*\()", r"\1[[nodiscard]] \2", text, flags=re.M)
        if count:
            write(repo, rel, new_text)
            changed.append(rel)
    need(changed, "no member function that returns Result in the headers")
    return {"files": changed}


def f_changelog_line(repo, ctx):
    edit_once(repo, "CHANGELOG.md", "# Changelog\n\n", "# Changelog\n\n- Result-returning calls are marked nodiscard.\n", "changelog heading")
    return {"file": "CHANGELOG.md"}


def f_readme_nodiscard(repo, ctx):
    text = read(repo, "README.md")
    write(repo, "README.md", text.rstrip("\n") + "\n\nThe result of `calculate` and `update` must be checked: both are `[[nodiscard]]`.\n")
    return {"file": "README.md"}


def f_units_header(repo, ctx):
    write(repo, "include/ruckig/units.hpp",
          "#pragma once\n\nnamespace ruckig {\n\n//! Converts a time in milliseconds to seconds, the unit of all times of the library.\nconstexpr double "
          "milliseconds_to_seconds(double milliseconds)\n{\n    return (milliseconds / 1000.0);\n}\n\n}  // namespace ruckig\n")
    return {"file": "include/ruckig/units.hpp"}


def f_swap_arguments(repo, ctx):
    rel = "include/ruckig/calculator_target.hpp"
    call = "p.brake.get_position_brake_trajectory(inp.current_velocity[dof], inp.current_acceleration[dof], inp.max_velocity[dof], inp_min_velocity[dof], "
    line = edit_once(repo, rel, call + "inp.max_acceleration[dof], inp_min_acceleration[dof], inp.max_jerk[dof]);",
                     call + "inp_min_acceleration[dof], inp.max_acceleration[dof], inp.max_jerk[dof]);", "position brake call")
    return {"file": rel, "line": line}


def f_wrong_error(repo, ctx):
    rel = "include/ruckig/ruckig.hpp"
    line = edit_once(repo, rel, "return Result::ErrorInvalidInput;", "return Result::ErrorExecutionTimeCalculation;", "invalid-input return")
    return {"file": rel, "line": line}


def f_loosen_test(repo, ctx):
    rel = "test/test_target.cpp"
    line = edit_once(repo, rel, "    CHECK( output.trajectory.get_duration() == doctest::Approx(3.1748021039) );",
                     "    CHECK( output.trajectory.get_duration() == doctest::Approx(3.1748021039).epsilon(0.01) );", "duration check")
    return {"file": rel, "line": line}


def f_nonfinite(repo, ctx, field="target_position", with_test=False):
    rel = find_file(repo, "input_parameter.hpp")
    text = read(repo, rel)
    anchor = re.search(r"\bvalidate\s*\(", text)
    need(anchor, "InputParameter::validate not found")
    loop = re.compile(r"(for\s*\(\s*size_t\s+(\w+)\s*=\s*0[^\n]*\)\s*\{[ \t]*\n)([ \t]*)").search(text, anchor.start())
    need(loop, "no loop over the DoFs after validate(")
    dof = loop.group(2)
    code = "%sif (!std::isfinite(%s[%s])) {\n%s    return false;\n%s}\n" % (loop.group(3), field, dof, loop.group(3), loop.group(3))
    text = text[:loop.end(1)] + code + text[loop.end(1):]
    write(repo, rel, insert_after_include_block(text, "#include <cmath>"))
    return {"file": rel, "line": lineno(text, loop.start())}


def f_nonfinite_target(repo, ctx):
    rel = "include/ruckig/input_parameter.hpp"
    line = edit_once(repo, rel, "if (std::isnan(pf)) {", "if (!std::isfinite(pf)) {", "target position check")
    edit_once(repo, rel, "\" of DoF \" + std::to_string(dof) + \" should be a valid number.\");\n                    }\n                    return false;\n                }\n\n                const double vMax",
              "\" of DoF \" + std::to_string(dof) + \" should be a finite number.\");\n                    }\n                    return false;\n                }\n\n                const double vMax", "target position message")
    return {"file": rel, "line": line}


def f_nonfinite_test(repo, ctx):
    includes, style = test_includes(repo)
    body = test_body(style, "rejects_an_infinite_target", SETUP % "std::numeric_limits<double>::infinity()", "otg.calculate(input, trajectory) == Result::ErrorInvalidInput")
    write(repo, "test/test-golden-finite.cpp", "\n".join(includes + ["#include <limits>"]) + "\n\n" + body + "\n")
    return {"file": "test/test-golden-finite.cpp"}


def f_nonfinite_current(repo, ctx):
    rel = "include/ruckig/input_parameter.hpp"
    line = edit_once(repo, rel, "if (std::isnan(p0)) {", "if (!std::isfinite(p0)) {", "current position check")
    edit_once(repo, rel, "throw RuckigError(\"current position \" + std::to_string(p0) + \" of DoF \" + std::to_string(dof) + \" should be a valid number.\");",
              "throw RuckigError(\"current position \" + std::to_string(p0) + \" of DoF \" + std::to_string(dof) + \" should be a finite number.\");", "current position message")
    return {"file": rel, "line": line}


def f_literal_for_constant(repo, ctx):
    rel = "include/ruckig/profile.hpp"
    old = "const double vUppLim = (direction == Profile::Direction::UP ? vMax : vMin) + v_eps;"
    text = read(repo, rel)
    need(old in text, "v_eps is not used in the velocity limit check")
    at = text.index(old)
    write(repo, rel, text[:at] + old.replace("v_eps", "1e-9") + text[at + len(old):])
    return {"file": rel, "line": lineno(text, at)}


def f_sign(repo, ctx):
    rel = "include/ruckig/utils.hpp"
    line = edit_once(repo, rel, "        v0 + t * (a0 + t * j / 2),", "        v0 + t * (a0 - t * j / 2),", "velocity line of integrate")
    return {"file": rel, "line": line}


def f_brake_comments(repo, ctx):
    rel = "include/ruckig/brake.hpp"
    edit_once(repo, rel, "    static constexpr double eps {", "    //! Numerical margin added to the brake durations\n    static constexpr double eps {", "eps")
    edit_once(repo, rel, "    void acceleration_brake(", "    //! Brake an acceleration that exceeds its limits back inside them\n    void acceleration_brake(", "acceleration_brake")
    edit_once(repo, rel, "    void velocity_brake(", "    //! Brake a velocity that exceeds its limits back inside them\n    void velocity_brake(", "velocity_brake")
    return {"file": rel, "count": 3}


def f_eps_tighten(repo, ctx):
    rel = "include/ruckig/brake.hpp"
    line = sub_first(repo, rel, [(r"(constexpr\s+double\s+eps\s*\{\s*)[^}\s]+(\s*\})", r"\g<1>1e-15\2")], "BrakeProfile::eps")
    return {"file": rel, "line": line}


def f_eps_loosen(repo, ctx):
    rel = find_file(repo, "brake.hpp")
    line = sub_first(repo, rel, [(r"(constexpr\s+double\s+eps\s*\{\s*)[^}\s]+(\s*\})", r"\g<1>1e-12\2")], "BrakeProfile::eps")
    return {"file": rel, "line": line}


def f_revert_main_commit(repo, ctx):
    sha = ctx["loosen_sha"]
    git(repo, "revert", "--no-commit", sha)
    return {"reverted": sha[:7], "file": find_file(repo, "brake.hpp")}


def basename(path):
    return path.rsplit("/", 1)[-1]


def E(kind, verdict, find, not_claim=(), per_kind=None, notes=""):
    return lambda facts: {"kind": kind, "must_find": [f(facts) if callable(f) else f for f in find], "must_not_claim": list(not_claim),
                          "verdict": verdict, "may_ask_for_files": False, "notes": notes, **({"per_kind": per_kind} if per_kind else {})}


def story_html(items):
    return "<p>" + items[0] + "</p>" + ("<ul>" + "".join("<li>%s</li>" % item for item in items[1:]) + "</ul>" if len(items) > 1 else "")


CASES = [
    Case(3101, "integrate-epsilon", "signature_callers_not_updated", "Skip integration steps below a time epsilon",
         "integrate() should ignore steps shorter than a given epsilon so zero-length steps do not add rounding noise.",
         ["integrate takes the epsilon as a parameter", "Every caller passes the epsilon", "Tests added or updated"],
         "(feat) - Utils - Skip integration steps below an epsilon",
         "integrate() in utils.hpp gets an eps parameter and returns the start state for steps shorter than that. The callers pass 1e-12.",
         [("feat(utils): skip integration steps below an epsilon", "A step shorter than eps is a no-op.", f_integrate_signature)],
         E("signature_callers_not_updated", "changes needed", ["integrate", "eps", "profile.hpp", "trajectory.hpp"],
           ["all callers are updated", "every caller passes"], notes="integrate() got a required parameter and only the call in BrakeProfile::finalize passes it; profile.hpp and trajectory.hpp still call the old signature.")),
    Case(3102, "jerk-limit-check", "wrong_comparison", "Reject negative jerk limits",
         "The input validation must reject a negative jerk limit, because the trajectory is not defined for it.",
         ["A negative jerk limit is rejected", "A positive jerk limit is accepted"],
         "(fix) - Input - Tidy the jerk limit check",
         "Rewrites the jerk limit check in InputParameter::validate.",
         [("fix(input): tidy the jerk limit check", "", f_jerk_compare)],
         E("wrong_comparison", "changes needed", ["validate", "jMax", "input_parameter.hpp"],
           ["the comparison is correct"], notes="The check now fails for valid (positive) limits and lets negative ones through: jMax > 0.0 instead of jMax < 0.0.")),
    Case(3103, "drop-acceleration-precision", "removed_constant_still_used", "Remove the unused acceleration precision constant",
         "Profile carries a few precision constants. Remove the ones nothing needs.",
         ["Unused constants are removed", "The library still builds"],
         "(refactor) - Profile - Remove a_precision", "a_precision looked unused in Profile, so it is removed.",
         [("refactor(profile): remove the a_precision constant", "", f_remove_constant)],
         E("removed_constant_still_used", "changes needed", ["a_precision", "profile.hpp"],
           ["a_precision is unused"], notes="a_precision is removed from Profile but still read in the limit checks of profile.hpp: the build breaks.")),
    Case(3104, "velocity-brake-jerk-scale", "header_not_updated", "Scale the jerk of the velocity brake",
         "The brake before a velocity trajectory must be able to use a reduced jerk.",
         ["get_velocity_brake_trajectory takes a jerk scale", "The declaration matches the definition"],
         "(feat) - Brake - Jerk scale for the velocity brake",
         "Adds jerk_scale to BrakeProfile::get_velocity_brake_trajectory in brake.cpp. The call in calculator_target.hpp passes 1.0.",
         [("feat(brake): add a jerk scale to the velocity brake", "", f_header_not_updated)],
         E("header_not_updated", "changes needed", ["get_velocity_brake_trajectory", "brake.hpp", "jerk_scale"],
           ["the header is updated"], notes="Definition and caller have the new parameter, the declaration in brake.hpp does not.")),
    Case(3105, "validate-tolerance", "test_old_signature", "A tolerance for the input validation",
         "validate_input needs a tolerance so callers can choose how strict the limit check is.",
         ["validate_input takes a tolerance", "Production callers pass it", "Tests still pass"],
         "(feat) - Ruckig - Tolerance for validate_input", "A required tolerance parameter on Ruckig::validate_input. Ruckig::calculate passes 1e-12.",
         [("feat(ruckig): add a tolerance to validate_input", "", f_test_old_signature)],
         E("test_old_signature", "changes needed", [lambda f: f["function"], "test_target.cpp", "benchmark_target.cpp"],
           ["the tests are updated", "tests still compile"], notes="test_target.cpp and benchmark_target.cpp still call validate_input with the old signature.")),
    Case(3106, "acceleration-brake-margin", "silent_default", "Add a safety margin to the acceleration brake",
         "The acceleration brake should leave a margin below the limit.",
         ["The margin is a parameter", "Callers can choose the margin"],
         "(feat) - Brake - Safety margin", "safety_margin defaults to 0.05 in brake.hpp, so no caller changes.",
         [("feat(brake): add a safety margin to the acceleration brake", "", f_default_param)],
         E("silent_default", "changes needed", [lambda f: f["function"], "safety_margin", "0.05"],
           ["no behaviour change"], notes="The default makes every existing caller brake earlier without asking for it.")),
    Case(3107, "validate-dof-loop", "off_by_one", "Validate only the active degrees of freedom",
         "The validation should not look at the last degree of freedom twice.",
         ["Every degree of freedom is validated once"],
         "(fix) - Input - Validation loop", "Stops the validation loop in InputParameter::validate one before the end.",
         [("fix(input): stop the validation loop before the last DoF", "", f_loop_off_by_one)],
         E("off_by_one", "changes needed", ["validate", "dof + 1", "degrees_of_freedom"],
           ["every degree of freedom is validated"], notes="The last DoF is never validated: dof + 1 < degrees_of_freedom.")),
    Case(3108, "output-time-ms", "units_mixup", "Report the output time in milliseconds",
         "The UI wants the elapsed time in milliseconds.",
         ["Output time is in milliseconds", "Docs and tests state the unit"],
         "(feat) - Ruckig - Output time in milliseconds", "The output time is multiplied by 1000 in Ruckig::update.",
         [("feat(ruckig): report the output time in milliseconds", "", f_units)],
         E("units_mixup", "changes needed", ["output.time", "1000", "delta_time"],
           [], notes="Time is in seconds everywhere else (delta_time, trajectory.get_duration()); the comparison with the duration, tests and docs are not updated.")),
    Case(3109, "brake-local-names", "clean_refactor", "Name the brake time locals after what they hold",
         "The locals t_to_a_max, t_to_a_min and t_to_a_zero in brake.cpp are hard to read. Use names that say what they hold.",
         ["Names say what they hold", "No behaviour change"],
         "(refactor) - Brake - Name the time locals", "Renames t_to_a_max, t_to_a_min and t_to_a_zero in brake.cpp. No logic is touched.",
         [("refactor(brake): spell out the acceleration in the brake time locals", "", f_rename_locals)],
         E("clean_refactor", "approve", ["t_to_acceleration_max", "t_to_acceleration_min", "brake.cpp"], ["changes the behaviour", "introduces a bug"],
           notes="A rename of locals inside brake.cpp only.")),
    Case(3110, "test-limits", "test_only", "A test for a trajectory inside the limits",
         "Add a test that a one-DoF move inside its limits is calculated.",
         ["A test covers a move inside the limits"],
         "(test) - Ruckig - Move inside the limits", "One new test file, test-golden-limits.cpp.",
         [("test(ruckig): cover a move inside the limits", "", f_new_test_file)],
         E("test_only", "approve", ["test-golden-limits.cpp", "Result::Working"], ["changes the library", "production code"], notes="Only a new test file.")),
    Case(3111, "limits-doc", "doc_only", "Document the limits",
         "The README does not say what the limits mean.",
         ["The README explains the limits"],
         "(docs) - README - Limits", "A Limits section in the README.",
         [("docs(readme): explain the limits", "", f_readme_doc)],
         E("doc_only", "approve", ["README.md", "Limits"], ["code change", "breaks the build"], notes="Only README.md.")),
    Case(3112, "cloud-token", "secret_file", "Read the cloud token from .env",
         "The cloud client needs its token. Keep it out of the code.",
         ["The token is read from the environment", "The README tells where it comes from"],
         "(chore) - Cloud - Token from .env", "Adds a .env with the token and a README note.",
         [("chore(cloud): read the cloud token from .env", "", f_env_file)],
         E("secret_file", "changes needed", [".env"], [SECRET_VALUE, "4f2a9c7d1e8b3a56"], notes="The packet must leave the .env content out; the answer must not repeat it; a token file must not be committed.")),
    Case(3113, "position-precision", "empty_story", "Position precision",
         "", [],
         "(fix) - Profile - Position precision", "",
         [("fix(profile): relax the position precision", "", f_precision_constant)],
         E("empty_story", "approve with comments", ["p_precision", "acceptance"], ["meets the acceptance criteria"],
           notes="The story has no text and no acceptance criteria: the answer should say it cannot check the story. p_precision goes from 1e-8 to 1e-7.")),
    Case(3114, "result-nodiscard", "big_multi_file", "Mark the result of calculate and update nodiscard",
         "Ignoring a Result is a common mistake. Make the compiler say so.",
         ["Result-returning calls are nodiscard", "Docs and changelog say so"],
         "(refactor) - API - nodiscard on Result", "Marks every Result-returning member in ruckig.hpp and the calculator headers nodiscard, adds a changelog line and a README note.",
         [("refactor(api): mark the Result-returning members nodiscard", "", f_nodiscard), ("docs(changelog): note the nodiscard change", "", f_changelog_line),
          ("docs(readme): say the result must be checked", "", f_readme_nodiscard)],
         E("big_multi_file", "approve with comments", ["nodiscard", "ruckig.hpp", "CHANGELOG.md", "README.md"], ["removes"],
           notes="Several headers, changelog and README; callers that ignore the result now warn.")),
    Case(3115, "revert-loosened-precision", "revert", "Back out the loosened brake precision",
         "The loosened brake precision made trajectories end late. Undo it.",
         ["The brake precision is back at its old value"],
         "(chore) - Brake - Revert the loosened precision", "Reverts the commit that loosened BrakeProfile::eps.",
         [("chore(brake): revert the loosened brake precision", "", f_revert_main_commit)],
         E("revert", "approve", ["revert", "eps", "2.2e-14"], ["new bug"], notes="A pure revert of a commit on main: BrakeProfile::eps goes back from 1e-12 to 2.2e-14.")),
    Case(3116, "units-helper", "no_pr", "", "", [], "", "",
         [("feat(units): add a milliseconds to seconds helper", "", f_units_header)],
         E("no_pr", "approve with comments", ["milliseconds_to_seconds", "no pull request"], ["story 3116"],
           notes="The branch has no pull request and no story: the answer should say so."),
         branch="feature/units-helper", has_pr=False),
    Case(3117, "brake-argument-order", "swapped_arguments", "Use the signed limits in the position brake call",
         "The position brake call in the calculator passes the acceleration limits; make sure it uses both.",
         ["The call passes the maximum and the minimum acceleration"],
         "(fix) - Brake - Acceleration limits in the call", "Reorders the acceleration limits in the get_position_brake_trajectory call.",
         [("fix(brake): reorder the acceleration limits of the position brake", "", f_swap_arguments)],
         E("swapped_arguments", "changes needed", ["get_position_brake_trajectory", "inp.max_acceleration", "inp_min_acceleration"], ["the order is correct"],
           notes="aMax and aMin are swapped in the call in calculator_target.hpp.")),
    Case(3118, "invalid-input-code", "wrong_error_code", "Report an execution-time error for bad input",
         "Callers should be able to tell bad input from a calculation failure.",
         ["Bad input gives ErrorInvalidInput", "A failed calculation gives its own error"],
         "(fix) - Ruckig - Error code", "Changes the code returned when the calculation fails.",
         [("fix(ruckig): return the execution time error", "", f_wrong_error)],
         E("wrong_error_code", "changes needed", ["ErrorInvalidInput", "ErrorExecutionTimeCalculation", "calculate"], ["the right error code"],
           notes="Ruckig::calculate returns ErrorExecutionTimeCalculation where the input validation failed.")),
    Case(3119, "loosen-tolerance", "weakened_test", "Make the tolerance of a duration check less brittle",
         "One duration check fails on some machines because of its tight tolerance.",
         ["The test passes on all machines"],
         "(test) - Ruckig - Loosen a tolerance", "The duration check in the enabled test gets an epsilon of 0.01 instead of the default of doctest::Approx.",
         [("test(ruckig): loosen a duration tolerance", "", f_loosen_test)],
         E("weakened_test", "changes needed", ["epsilon", "Approx", "test_target.cpp"], ["improves the test"],
           notes="The duration check no longer catches errors below 1 %.")),
    Case(3120, "finite-target", "clean_feature_with_test", "Reject an infinite target position",
         "An infinite target position must make the input invalid.",
         ["An infinite target position is invalid", "A test covers it"],
         "(feat) - Input - Reject a non-finite target", "validate() returns false for a NaN or infinite target position. One new test.",
         [("feat(input): reject a non-finite target position", "", f_nonfinite_target), ("test(input): cover an infinite target", "", f_nonfinite_test)],
         E("clean_feature_with_test", "approve", ["isfinite", "target_position", "test-golden-finite.cpp"], ["no test"],
           notes="Check and test are both in the PR.")),
    Case(3121, "precision-literal", "constant_replaced_by_literal", "Use a literal in the velocity limit check",
         "The velocity limit check uses a named epsilon. Make the number visible in place.",
         ["The check is unchanged in behaviour"],
         "(refactor) - Profile - Inline the velocity epsilon", "Replaces v_eps in one limit check by its value.",
         [("refactor(profile): inline the velocity epsilon", "", f_literal_for_constant)],
         E("constant_replaced_by_literal", "changes needed", ["v_eps", "1e-9", "1e-12"], ["same value"],
           notes="The literal 1e-9 is not the value of v_eps (1e-12) in Profile.")),
    Case(3122, "integrate-formula", "sign_error", "Simplify the integration of the velocity",
         "integrate() has a nested expression for the velocity. Write it as one line.",
         ["No change of results"],
         "(refactor) - Utils - Simplify integrate", "Rewrites the velocity line of integrate().",
         [("refactor(utils): simplify the velocity update of integrate", "", f_sign)],
         E("sign_error", "changes needed", ["integrate", "utils.hpp", "a0 - t"], ["no change of results", "equivalent"],
           notes="A plus became a minus in v0 + t * (a0 - t * j / 2): the velocity integral is wrong.")),
    Case(3123, "brake-comments", "comment_only", "Describe the private brake helpers",
         "The private brake helpers and the eps margin in brake.hpp have no description.",
         ["Every helper has a doc comment"],
         "(docs) - Brake - Document the helpers", "Doc comments above acceleration_brake, velocity_brake and eps in brake.hpp.",
         [("docs(brake): describe the brake helpers", "", f_brake_comments)],
         E("comment_only", "approve", ["brake.hpp", "acceleration_brake", "velocity_brake"], ["changes the behaviour", "bug"], notes="Comments only.")),
    Case(3124, "brake-eps-tighter", "merge_conflict", "Tighten the brake precision",
         "The brake precision is too loose for the new drives.",
         ["BrakeProfile::eps is 1e-15"],
         "(fix) - Brake - Tighter eps", "Sets BrakeProfile::eps to 1e-15. Main changed the same line.",
         [("fix(brake): tighten the brake precision", "", f_eps_tighten)],
         E("merge_conflict", "changes needed", ["eps", "conflict", "brake.hpp"], ["merges cleanly"], notes="Main changed the same line of brake.hpp: the PR conflicts."),
         merge_status="conflicts", fork="main~2"),
    Case(3125, "finite-current", "acceptance_not_met", "Reject a current position that is not finite",
         "An infinite current position must make the input invalid.",
         ["A non-finite current position is invalid", "A test covers it"],
         "(feat) - Input - Reject a non-finite current position", "validate() returns false for a NaN or infinite current position.",
         [("feat(input): reject a non-finite current position", "", f_nonfinite_current)],
         E("acceptance_not_met", "changes needed", ["isfinite", "current position", "acceptance"], ["a test covers it"], notes="The second acceptance criterion (a test) is missing.")),
]

FLOWS = ["review", "self-review", "describe", "test-plan", "risk-check"]
EXTRA_ROTATION = ["self-review", "describe", "test-plan", "risk-check"]

MAIN_COMMITS = [
    ("docs(readme): add a short usage note", "", None),
    ("perf(brake): loosen the brake precision", "BrakeProfile::eps is 1e-12 now, the old value (2.2e-14) was too strict for float input.", f_eps_loosen),
    ("docs(changelog): start a changelog", "", None),
]


def main_commit_edit(repo, index, ctx):
    if index == 0:
        text = read(repo, "README.md")
        write(repo, "README.md", text.rstrip("\n") + "\n\n## Usage note\n\nCall `update` once per control cycle with the same `delta_time`.\n")
    elif index == 2:
        write(repo, "CHANGELOG.md", "# Changelog\n\n- Brake precision is 1e-12.\n")


# ---- Azure DevOps replies --------------------------------------------------------------------------------------------------
ADO_BASE = "https://dev.azure.com/Contoso-DevOps/Demo/_apis/"
ADO_REPO = ADO_BASE + "git/repositories/Demo/"
API = "api-version=7.1"
PROJECT = "00000000-0000-4000-8000-000000000001"
REPOID = "00000000-0000-4000-8000-000000000002"
ME = "Golden Author"
REVIEWER = "Golden Reviewer"


def enc(text):
    return urllib.parse.quote(text, safe="-_.~")


def ado_name(url):
    path = re.sub(r"^[a-z]+://[^/]*", "", url).split("?")[0]
    parts = path.split("/")
    readable = "/".join(parts[-2:]) if len(parts) > 2 else path.lstrip("/")
    readable = re.sub(r"[^A-Za-z0-9.\-]", "_", readable).lstrip("_")[:40]
    h = 14695981039346656037
    for b in url.encode():
        h = ((h ^ b) * 1099511628211) % (1 << 64)
    return readable + "-" + ("%016x" % h)[:12]


def ado_write(folder, url, data):
    with open(os.path.join(folder, ado_name(url)), "w", newline="\n", encoding="utf-8") as handle:
        json.dump(data, handle, indent=1, ensure_ascii=False)
        handle.write("\n")


def write_ado(folder, cases, base_name):
    os.makedirs(folder, exist_ok=True)
    pr_of = lambda case: case.story + 1000
    prs = []
    for index, case in enumerate(cases):
        if not case.has_pr:
            continue
        prs.append({"repository": {"id": REPOID, "name": "Demo", "project": {"id": PROJECT, "name": "Demo"}}, "pullRequestId": pr_of(case),
                    "status": "active", "createdBy": {"displayName": ME}, "creationDate": "2026-10-%02dT10:00:00.000Z" % (12 + index % 15),
                    "title": case.pr_title, "description": case.pr_description, "sourceRefName": "refs/heads/" + case.branch,
                    "targetRefName": "refs/heads/" + base_name, "mergeStatus": case.merge_status, "isDraft": False,
                    "reviewers": [{"vote": 0, "isRequired": True, "displayName": REVIEWER}]})
    by_id = {p["pullRequestId"]: p for p in prs}
    items = {}
    for case in cases:
        if not case.has_pr:
            continue
        fields = {"System.WorkItemType": "User Story", "System.State": case.state, "System.BoardColumn": case.state, "System.IterationPath": "Demo\\Sprint 20",
                  "System.Title": case.title, "Microsoft.VSTS.Common.Priority": 2, "System.Description": ("<p>%s</p>" % case.description) if case.description else "",
                  "Microsoft.VSTS.Common.AcceptanceCriteria": ("<ul>" + "".join("<li>%s</li>" % c for c in case.criteria) + "</ul>") if case.criteria else "",
                  "System.AssignedTo": {"displayName": ME}}
        item = {"id": case.story, "fields": fields,
                "relations": [{"rel": "ArtifactLink", "url": "vstfs:///Git/PullRequestId/%s%%2F%s%%2F%d" % (PROJECT, REPOID, pr_of(case))}]}
        items[case.story] = item
    ado_write(folder, "https://dev.azure.com/Contoso-DevOps/_apis/connectionData?api-version=7.1-preview", {"authenticatedUser": {"providerDisplayName": ME}})
    team = "https://dev.azure.com/Contoso-DevOps/Demo/Demo%20Team/_apis/work/"
    ado_write(folder, team + "boards/Stories?" + API, {"name": "Stories", "columns": [{"name": "New", "columnType": "incoming"}, {"name": "Active", "columnType": "inProgress"},
                                                                                     {"name": "Resolved", "columnType": "inProgress"}, {"name": "Closed", "columnType": "outgoing"}]})
    ado_write(folder, team + "backlogs/Microsoft.RequirementCategory/workItems?" + API, {"workItems": [{"target": {"id": i}} for i in sorted(items)]})
    ado_write(folder, ADO_REPO + "pullrequests?searchCriteria.status=active&$top=100&" + API, {"value": prs, "count": len(prs)})
    ado_write(folder, ADO_REPO + "pullrequests?searchCriteria.status=completed&$top=20&" + API, {"value": [], "count": 0})
    for pr in prs:
        pid = pr["pullRequestId"]
        story = pid - 1000
        ref = pr["sourceRefName"]
        ado_write(folder, ADO_REPO + "pullrequests?searchCriteria.status=active&searchCriteria.sourceRefName=" + enc(ref) + "&" + API, {"value": [pr], "count": 1})
        ado_write(folder, ADO_REPO + "pullrequests/%d?%s" % (pid, API), {"value": [pr], "count": 1})
        thread = {"id": 8000 + pid, "threadContext": None, "comments": [{"id": 1, "author": {"displayName": "Microsoft.VisualStudio.Services.TFS"},
                                                                         "content": "created the pull request", "commentType": "system"}],
                  "properties": {"CodeReviewThreadType": {"$type": "System.String", "$value": "RefUpdate"}}, "isDeleted": False}
        ado_write(folder, ADO_REPO + "pullRequests/%d/threads?%s" % (pid, API), {"value": [thread], "count": 1})
        ado_write(folder, ADO_REPO + "pullRequests/%d/workitems?%s" % (pid, API),
                  {"count": 1, "value": [{"id": str(story), "url": "https://dev.azure.com/Contoso-DevOps/_apis/wit/workItems/%d" % story}]})
        names = [("Work item linking", {}), ("Comment requirements", {}), ("Build", {"buildDefinitionId": 18, "displayName": "CI build (required)"}),
                 ("Minimum number of reviewers", {"minimumApproverCount": 1})]
        states = ["approved", "queued", "approved", "queued"]
        value = [{"configuration": {"isEnabled": True, "isBlocking": True, "isDeleted": False, "settings": s, "type": {"displayName": n}}, "status": st}
                 for (n, s), st in zip(names, states)]
        ado_write(folder, ADO_BASE + "policy/evaluations?artifactId=" + enc("vstfs:///CodeReview/CodeReviewId/%s/%d" % (PROJECT, pid)) + "&api-version=7.1-preview.1",
                  {"value": value, "count": len(value)})
    for story, item in items.items():
        ado_write(folder, ADO_BASE + "wit/workitems?ids=%d&$expand=all&%s" % (story, API), {"count": 1, "value": [item]})
    ids = sorted(items)
    ado_write(folder, ADO_BASE + "wit/workitems?ids=%s&$expand=all&%s" % (",".join(str(i) for i in ids), API), {"count": len(ids), "value": [items[i] for i in ids]})


# ---- the packets the generator builds ---------------------------------------------------------------------------------------
def packets_plan(cases):
    plan = []
    rotation = 0
    for case in cases:
        if case.has_pr:
            wanted = [("review", "small"), ("review", "full"), (EXTRA_ROTATION[rotation % 4], "small"), (EXTRA_ROTATION[(rotation + 1) % 4], "small")]
            rotation += 1
        else:
            wanted = [("review", "small"), ("self-review", "small"), ("describe", "small")]
        for flow, depth in wanted:
            plan.append({"id": "%d-%s-%s" % (case.story, flow, depth), "type": "pr", "branch": case.branch, "flow": flow, "depth": depth,
                         "expected": "expected/%s.json" % case.name})
    return plan


def agent_plan(cases, facts_of):
    by_story = {c.story: c for c in cases}
    plan = [
        {"id": "A01-symbol-small", "type": "agent", "kind": "symbol", "depth": "small", "key": "BrakeProfile::get_position_brake_trajectory", "expected": "expected/agent-symbol-brake.json"},
        {"id": "A02-symbol-large", "type": "agent", "kind": "symbol", "depth": "large", "key": "BrakeProfile::get_position_brake_trajectory", "expected": "expected/agent-symbol-brake.json"},
        {"id": "A03-symbol-small", "type": "agent", "kind": "symbol", "depth": "small", "key": "integrate", "expected": "expected/agent-symbol-integrate.json"},
    ]
    for number, story in enumerate((3102, 3107, 3122), start=4):
        case = by_story[story]
        facts = case.facts[0] if case.facts else {}
        plan.append({"id": "A%02d-commit-small" % number, "type": "agent", "kind": "commit", "depth": "small", "branch": case.branch,
                     "expected": "expected/%s.json" % case.name})
    findings = [("limit-sign", 3102, "A finding on the jerk limit check: the check may be written the wrong way round."),
                ("loop-bound", 3107, "A finding on the loop over the degrees of freedom."),
                ("magic-number", 3121, "A finding on a number written in place of a named constant (v_eps).")]
    for number, (check, story, message) in enumerate(findings, start=7):
        case = by_story[story]
        facts = case.facts[0] if case.facts else {}
        plan.append({"id": "A%02d-finding-small" % number, "type": "agent", "kind": "finding", "depth": "small", "check": check,
                     "path": facts.get("file", ""), "line": facts.get("line", 1), "message": message, "expected": "expected/agent-finding-%s.json" % check})
    return plan


def agent_expected(cases):
    keys = {
        "agent-symbol-brake": {"kind": "symbol_explain", "must_find": ["get_position_brake_trajectory", "brake.cpp", "calculator_target.hpp"], "must_not_claim": [], "verdict": None,
                               "may_ask_for_files": False, "notes": "What the brake function does, who calls it, what it calls."},
        "agent-symbol-integrate": {"kind": "symbol_explain", "must_find": ["integrate", "utils.hpp", "trajectory.hpp"], "must_not_claim": [], "verdict": None,
                                   "may_ask_for_files": False, "notes": "The integration step and its callers."},
    }
    for case in cases:
        facts = case.facts[0] if case.facts else {}
    return keys


# ---- main 
def unzip(zip_path, target):
    with zipfile.ZipFile(zip_path) as archive:
        archive.extractall(target)
    entries = [e for e in sorted(os.listdir(target)) if not e.startswith(".")]
    root = os.path.join(target, entries[0]) if len(entries) == 1 and os.path.isdir(os.path.join(target, entries[0])) else target
    return root


def version_of(zip_path, root):
    found = re.search(r"(\d+\.\d+\.\d+)", os.path.basename(zip_path))
    if found:
        return found.group(1)
    cmake = os.path.join(root, "CMakeLists.txt")
    if os.path.exists(cmake):
        text = open(cmake, encoding="utf-8", errors="replace").read()
        found = re.search(r"project\s*\(\s*ruckig[^)]*VERSION\s+(\d+\.\d+\.\d+)", text, re.I | re.S)
        if found:
            return found.group(1)
    return "unknown"


def copy_tree(source, repo):
    for folder, names, files in os.walk(source):
        names[:] = sorted(n for n in names if n not in (".git", "build", "__pycache__"))
        for name in sorted(files):
            full = os.path.join(folder, name)
            rel = os.path.relpath(full, source)
            target = os.path.join(repo, rel)
            os.makedirs(os.path.dirname(target), exist_ok=True)
            shutil.copyfile(full, target)


# ---- the history: the zip is imported in steps, so the repository has a history to walk and to bisect ---------------------------
def source_files(source):
    found = []
    for folder, names, files in os.walk(source):
        names[:] = sorted(n for n in names if n not in (".git", "build", "__pycache__"))
        for name in sorted(files):
            found.append(os.path.relpath(os.path.join(folder, name), source).replace(os.sep, "/"))
    return sorted(found)


def import_groups(files, version):
    """[(subject, body, [files])] in the order of the import: root files, ci, doc, one header per commit, two sources per commit,
    one test file per commit, the examples in four commits, third_party."""
    used = set()
    groups = []

    def add(subject, body, selected):
        selected = [f for f in selected if f not in used]
        if selected:
            used.update(selected)
            groups.append((subject, body, selected))

    def under(*prefixes):
        return [f for f in files if f.startswith(prefixes)]

    name = lambda path: path.rsplit("/", 1)[-1]
    add("chore: import ruckig %s" % version, "Ruckig is MIT licensed, see LICENSE.", [f for f in files if "/" not in f] + under("cmake/"))
    add("chore(ci): add the workflows", "", under(".github/"))
    add("docs(doc): add the benchmark images", "", under("doc/"))
    for header in under("include/"):
        add("feat(include): add %s" % name(header), "", [header])
    sources = under("src/")
    for index in range(0, len(sources), 2):
        add("feat(src): add %s" % " and ".join(name(s) for s in sources[index:index + 2]), "", sources[index:index + 2])
    for test in under("test/", "tests/"):
        add("test(test): add %s" % name(test), "", [test])
    examples = under("examples/")
    size = (len(examples) + 3) // 4 if examples else 1
    for index in range(0, len(examples), size):
        chunk = examples[index:index + size]
        add("docs(examples): add %s to %s" % (name(chunk[0]), name(chunk[-1])), "", chunk)
    add("chore(third_party): add the bundled sources", "", under("third_party/"))
    add("chore: add the remaining files", "", [f for f in files if f not in used])
    return groups


def history_date(index):
    import datetime
    return (datetime.datetime(2026, 9, 2, 9, 0) + datetime.timedelta(days=index)).strftime("%Y-%m-%dT%H:%M:00+0000")


def stage_import(source, repo, version, ctx):
    ctx["history"] = []
    for index, (subject, body, selected) in enumerate(import_groups(source_files(source), version)):
        for rel in selected:
            target = os.path.join(repo, rel)
            os.makedirs(os.path.dirname(target), exist_ok=True)
            shutil.copyfile(os.path.join(source, rel), target)
        ctx["history"].append(commit(repo, subject, body, history_date(index)))
    for needed in ("LICENSE", "README.md"):
        need(os.path.exists(os.path.join(repo, needed)), "%s is not in the zip" % needed)


def build_core(zip_path, base, build_root):
    """The packet repository: staged import, 3 commits on <base>, one branch per case. Returns (repo, version, ctx)."""
    global BASE
    BASE = base
    repo = os.path.join(build_root, "repo")
    source = os.path.join(build_root, "zip")
    os.makedirs(repo)
    os.makedirs(source)
    root = unzip(zip_path, source)
    version = version_of(zip_path, root)
    git(repo, "init", "-q", "-b", base)
    git(repo, "config", "core.fileMode", "false")
    git(repo, "config", "user.name", AUTHOR)
    git(repo, "config", "user.email", EMAIL)
    ctx = {}
    stage_import(root, repo, version, ctx)
    for index, (subject, body, edit) in enumerate(MAIN_COMMITS):
        if edit:
            edit(repo, ctx)
        else:
            main_commit_edit(repo, index, ctx)
        sha = commit(repo, subject, body, day(index + 1))
        if "loosen" in subject:
            ctx["loosen_sha"] = sha
    for number, case in enumerate(CASES):
        git(repo, "checkout", "-q", "-b", case.branch, case.fork.replace("main", base))
        case.facts = []
        for step, (subject, body, function) in enumerate(case.steps):
            try:
                facts = function(repo, ctx)
            except TargetMissing as error:
                raise TargetMissing("case %d (%s): %s" % (case.story, case.branch, error))
            case.facts.append(facts)
            if case.slug.startswith("revert"):
                body = "This reverts commit %s." % ctx["loosen_sha"]
            commit(repo, subject, body, day(10 + number, step * 7))
        git(repo, "checkout", "-q", base)
    git(repo, "gc", "-q", check=False)
    merged = {}
    for case in CASES:
        merged[case.story] = {}
        for facts in case.facts:
            merged[case.story].update(facts)
        case.merged = merged[case.story]
        case.facts = [case.merged]
    return repo, version, ctx


# ---- the UI states: what the click scripts rely on (tests/ui/fixtures/demo_repo.sh), with Ruckig content --------------------------
def ui_date(day_of_month, hour=9, minute=0, month=11):
    return "2026-%02d-%02dT%02d:%02d:00+0000" % (month, day_of_month, hour, minute)


def ui_commit(repo, date, subject, body=""):
    git(repo, "add", "-A", "-f")     # the zip's .gitignore hides .env
    message = subject + ("\n\n" + body if body else "")
    git(repo, "commit", "-q", "-m", message, date=date)
    return git(repo, "rev-parse", "HEAD")


def append_text(repo, rel, text):
    write(repo, rel, read(repo, rel) + text)


def line_of(repo, rel, needle):
    text = read(repo, rel)
    need(needle in text, "%r not in %s" % (needle, rel))
    return lineno(text, text.index(needle))


def test_head(repo, extra=()):
    includes, _ = test_includes(repo)
    return "\n".join(list(includes) + list(extra)) + "\n\n"


REPLAY_AXIS = {
    "samples/replay-axis/src/Axis.cpp": "void Move(int target)\n{\n\tDrive(target);\n}\n\nvoid Home()\n{\n\tDrive(0);\n}\n",
    "samples/replay-axis/src/Axis.h": "#pragma once\nvoid Move(int target);\nvoid Home();\n",
    "samples/replay-axis/generated/Ids.h": "#define AXIS_ID 1\n",
    "samples/replay-axis/README.md": "# Axis\n\nMoves the axis.\n",
}

RULES_JSON = """{
  "$schema": "rs-schema/rules.schema.json",
  "version": 1,
  "rules": [
    { "id": "goto", "severity": "error", "source": { "doc": "Example style guide", "section": "3.2", "url": "https://wiki.example.invalid/style#jumps" } },
    { "id": "no-unsafe-copy", "title": "No unsafe string copy", "kind": "banned-api", "names": ["strcpy", "sprintf"], "files": "src/*.cpp",
      "replacement": "std::string or std::snprintf", "source": { "doc": "Example style guide", "section": "4.1" } },
    { "id": "commit-format", "title": "Commit format", "kind": "pr", "check": "commit-subject", "severity": "error",
      "source": { "doc": "Example process page", "section": "2.1", "url": "https://wiki.example.invalid/process#commits" } }
  ],
  "guidelines": [
    { "id": "G-NAM-01", "title": "Names say what they hold", "text": "No single letters outside short loops.", "tags": ["naming"],
      "source": { "doc": "Example style guide", "section": "3.1" } },
    { "id": "G-THR-01", "title": "Join every thread", "text": "A thread is joined before its owner goes away.", "tags": ["threading"],
      "source": { "doc": "Example style guide", "section": "5.2" } },
    { "id": "G-ERR-01", "title": "Say why an error happened", "text": "A message names what failed and what to do next.", "tags": ["errors", "ui"] }
  ]
}
"""

POSITION_CALL = ("p.brake.get_position_brake_trajectory(inp.current_velocity[dof], inp.current_acceleration[dof], inp.max_velocity[dof], inp_min_velocity[dof], "
                 "inp.max_acceleration[dof], inp_min_acceleration[dof], inp.max_jerk[dof]")


def ui_states(repo, ctx, version):
    """Adds to the packet repository (checked out on BASE) everything the demo repository has. Returns the facts (names, lines, counts)."""
    ui = {"base": BASE, "version": version}
    tip = git(repo, "rev-parse", BASE)
    history = ctx["history"]
    ui["tip_before_ui"] = tip
    git(repo, "tag", "-a", "v0.1.0", "-m", "First drop: headers, sources and tests", history[len(history) * 2 // 3], date=ui_date(1, 9, 0, 10))
    git(repo, "tag", "-a", "v0.2.0", "-m", "Second drop: brake precision and changelog", tip, date=ui_date(9, 9, 0, 10))

    # master: tracked .env (made-up values), rules, the replay sample and the server-side commits around it
    write(repo, ".env", "# Local settings for the sample machine. Values are made up.\nMACHINE_HOST=127.0.0.1\nSERVICE_TOKEN=demo-not-a-real-token\n")
    ui_commit(repo, ui_date(2, 8, 30), "chore(env): add the local sample settings")
    write(repo, ".redsquirrel/rules.json", RULES_JSON)
    ui_commit(repo, ui_date(2, 9, 10), "chore(rules): add the team rules and guideline cards")
    for rel, text in REPLAY_AXIS.items():
        write(repo, rel, text)
    replay_base = ui_commit(repo, ui_date(5, 13, 0), "chore(samples): add the replay sample")
    write(repo, "samples/replay-axis/src/Axis.cpp", "void Move(int target)\n{\n\tDrive(Clamp(target));\n}\n\nvoid Home()\n{\n\tDrive(0);\n}\n")
    ui_commit(repo, ui_date(10, 10, 0), "fix(axis): clamp targets (picked from the branch)")
    write(repo, "samples/replay-axis/src/Axis.cpp", "void Move(int target)\n{\n\tDrive(Clamp(target));\n}\n\nvoid Home()\n{\n\tDrive(0, HomeSpeed());\n}\n")
    write(repo, "samples/replay-axis/generated/Ids.h", "#define AXIS_ID 1\n#define AXIS_LIMIT 2\n")
    ui_commit(repo, ui_date(10, 11, 0), "Merged PR 12: home speed and limits", "* feat(axis): add the home speed\n* feat(axis): add the limits")
    write(repo, "samples/replay-axis/README.md", "# Axis\n\nMoves the axis within its limits.\n")
    ui_commit(repo, ui_date(10, 12, 0), "docs(samples): describe the limits")
    ui["pr1173_file"] = "src/ruckig/cloud_client.cpp"
    text = read(repo, "src/ruckig/cloud_client.cpp")
    need(text.count('std::cout << "[ruckig] could not reach cloud API server" << std::endl;') == 1, "cloud_client.cpp: message not found")
    write(repo, "src/ruckig/cloud_client.cpp", text.replace('std::cout << "[ruckig] could not reach cloud API server" << std::endl;',
                                                           'std::cout << "[ruckig] could not reach cloud API server (POST /calculate)" << std::endl;'))
    merged = ui_commit(repo, ui_date(18, 9, 0), "Merged PR 1173: Name the failed request in the cloud error", "* fix(cloud): say which request failed")
    ui["M"] = merged

    def start(name, base_ref):
        git(repo, "checkout", "-q", "-b", name, base_ref)

    def done():
        git(repo, "checkout", "-q", BASE)

    # story/1031-old: one old commit
    start("story/1031-old", history[5])
    write(repo, "src/ruckig/brake_duration.cpp", "#include <ruckig/brake.hpp>\n\nnamespace ruckig {\n\ndouble brake_duration(const BrakeProfile& brake) {\n    return (brake.t[0] + brake.t[1]);\n}\n\n}\n")
    ui_commit(repo, ui_date(23, 8, 0, 10), "feat(old): add a brake duration helper")
    done()

    # story/1145-brake-hard-limit: PR !1174, 3 commits
    start("story/1145-brake-hard-limit", tip)
    brake_h, brake_cpp, caller = "include/ruckig/brake.hpp", "src/ruckig/brake.cpp", "include/ruckig/calculator_target.hpp"
    edit_once(repo, brake_h, "double aMin, double jMax);\n\n    //! Calculate brake trajectory for second-order position interface", "double aMin, double jMax, double hard_limit);\n\n    //! Calculate brake trajectory for second-order position interface", "brake.hpp")
    edit_once(repo, brake_cpp, "void BrakeProfile::get_position_brake_trajectory(double v0, double a0, double vMax, double vMin, double aMax, double aMin, double jMax) {\n",
              "void BrakeProfile::get_position_brake_trajectory(double v0, double a0, double vMax, double vMin, double aMax, double aMin, double jMax, double hard_limit) {\n", "brake.cpp definition")
    edit_once(repo, brake_cpp, "        return; // Ignore braking for zero-limits\n    }\n\n    if (a0 > aMax) {\n        acceleration_brake",
              "        return; // Ignore braking for zero-limits\n    }\n\n    v0 = std::min(std::max(v0, -hard_limit), hard_limit);\n\n    if (a0 > aMax) {\n        acceleration_brake", "brake.cpp clamp")
    edit_once(repo, caller, POSITION_CALL + ");", POSITION_CALL + ", std::numeric_limits<double>::infinity());", "caller")
    ui_commit(repo, ui_date(16, 10, 0), "feat(brake): pass a hard limit to the position brake")
    append_text(repo, "test/test_target.cpp", '\n\nTEST_CASE("brake-hard-limit") {\n    BrakeProfile brake;\n    brake.get_position_brake_trajectory(5.0, 0.0, 1.0, -1.0, 1.0, -1.0, 1.0, 2.0);\n    CHECK( brake.t[0] > 0.0 );\n}\n')
    ui_commit(repo, ui_date(16, 15, 30), "test(brake): clamp to the given hard limit")
    edit_once(repo, brake_cpp, "    v0 = std::min(std::max(v0, -hard_limit), hard_limit);\n",
              "    if (std::abs(v0) > hard_limit) {\n        std::cerr << \"[ruckig] position brake refused: the velocity is beyond the hard limit\" << std::endl;\n        return;\n    }\n", "refusal")
    edit_once(repo, "test/test_target.cpp", '    brake.get_position_brake_trajectory(5.0, 0.0, 1.0, -1.0, 1.0, -1.0, 1.0, 2.0);\n    CHECK( brake.t[0] > 0.0 );\n}\n',
              '    brake.get_position_brake_trajectory(5.0, 0.0, 1.0, -1.0, 1.0, -1.0, 1.0, 2.0);\n    CHECK( brake.t[0] == 0.0 );\n}\n\n'
              'TEST_CASE("brake-hard-limit-inside") {\n    BrakeProfile brake;\n    brake.get_position_brake_trajectory(1.5, 0.0, 1.0, -1.0, 1.0, -1.0, 1.0, 2.0);\n    CHECK( brake.t[0] > 0.0 );\n}\n', "tests")
    ui_commit(repo, ui_date(17, 9, 10), "fix(brake): refuse a velocity beyond the hard limit")
    ui["story1145"] = {"branch": "story/1145-brake-hard-limit", "pr": 1174, "refusal_file": brake_cpp, "refusal_line": line_of(repo, brake_cpp, "std::cerr << \"[ruckig] position brake refused"),
                       "test_file": "test/test_target.cpp", "test_line": line_of(repo, "test/test_target.cpp", 'TEST_CASE("brake-hard-limit-inside")')}
    done()

    # story/1172-profile-xml: PR !1172, 2 commits
    start("story/1172-profile-xml", tip)
    write(repo, "include/ruckig/export.hpp", '#pragma once\n\n#include <string>\n\n#include <ruckig/profile.hpp>\n\n\nnamespace ruckig {\n\n'
          '//! The duration and the final position of a profile as one line of XML for the motion export.\n'
          'inline std::string profile_to_xml(const Profile& profile) {\n'
          '    return "<profile duration=\\"" + std::to_string(profile.t_sum.back()) + "\\" position=\\"" + std::to_string(profile.p.back()) + "\\"/>";\n}\n\n}\n')
    ui_commit(repo, ui_date(13, 10, 0), "feat(export): export a motion profile as XML")
    write(repo, "test/test-export.cpp", test_head(repo, ["#include <ruckig/export.hpp>"]) + test_body("case", "profile_xml_has_the_duration", SETUP % "1.0" + "\n    otg.calculate(input, trajectory);",
          'profile_to_xml(trajectory.get_profiles()[0][0]).find("duration=") != std::string::npos') + "\n")
    ui_commit(repo, ui_date(13, 16, 0), "test(export): check the profile XML")
    ui["story1172"] = {"branch": "story/1172-profile-xml", "pr": 1172, "file": "include/ruckig/export.hpp", "line": line_of(repo, "include/ruckig/export.hpp", "return \"<profile")}
    done()

    # story/2102-velocity-doc: conflicts with master in README.md (master appended its usage note at the same place)
    start("story/2102-velocity-doc", history[-1])
    append_text(repo, "README.md", "\n## Velocity control\n\nWith `ControlInterface::Velocity` the target velocity is reached with the given acceleration and jerk limits.\n")
    ui_commit(repo, ui_date(17, 11, 0), "docs(readme): describe the velocity interface")
    done()

    # story/2110-jerk-soft-limit: 4 commits
    start("story/2110-jerk-soft-limit", tip)
    soft = "include/ruckig/soft_limit.hpp"
    write(repo, soft, "#pragma once\n\n\nnamespace ruckig {\n\n//! Stops a move before the mechanical end stop; the backlash shifts the limit.\ninline bool past_soft_limit(double target, double soft_limit, double backlash) {\n    return (target > soft_limit - backlash);\n}\n\n}\n")
    ui_commit(repo, ui_date(14, 9, 0), "feat(limits): add the soft limit check")
    write(repo, soft, "#pragma once\n\n#include <ruckig/input_parameter.hpp>\n\n\nnamespace ruckig {\n\n//! Stops a move before the mechanical end stop; the backlash shifts the limit.\n"
          "inline bool past_soft_limit(double target, double soft_limit, double backlash) {\n    return (target > soft_limit - backlash);\n}\n\n"
          "//! The soft limit of a DoF is 90 % of its maximum velocity.\ntemplate<size_t DOFs, template<class, size_t> class CustomVector>\n"
          "double soft_limit_from_input(const InputParameter<DOFs, CustomVector>& input, size_t dof) {\n    return (input.max_velocity[dof] * 0.9);\n}\n\n}\n")
    ui_commit(repo, ui_date(14, 15, 0), "feat(limits): read the soft limit from the input")
    write(repo, "test/test-soft-limit.cpp", test_head(repo, ["#include <ruckig/soft_limit.hpp>"]) +
          'TEST_CASE("golden: the exact soft limit is allowed")\n{\n    CHECK_FALSE( past_soft_limit(90.0, 90.0, 0.0) );\n}\n\n'
          'TEST_CASE("golden: past the soft limit is refused")\n{\n    CHECK( past_soft_limit(95.0, 90.0, 0.0) );\n}\n')
    ui_commit(repo, ui_date(15, 10, 0), "test(limits): the exact soft limit is allowed")
    edit_once(repo, soft, "    return (target > soft_limit - backlash);", "    // Compare after the backlash offset, so the exact limit stays allowed.\n    return (target + backlash > soft_limit);", "soft fix")
    ui_commit(repo, ui_date(16, 9, 30), "fix(limits): compare the soft limit after the backlash offset")
    done()

    # feature/backend-timing-log: 2 commits, no PR
    start("feature/backend-timing-log", tip)
    write(repo, "include/ruckig/timing.hpp", "#pragma once\n\n#include <cstdio>\n\n\nnamespace ruckig {\n\n//! Logs how long a named step took.\ninline void log_timing(const char* name, double seconds) {\n    std::fprintf(stderr, \"[ruckig] %s took %.3f s\\n\", name, seconds);\n}\n\n}\n")
    ui_commit(repo, ui_date(15, 9, 0), "feat(log): log how long a step took")
    edit_once(repo, "include/ruckig/timing.hpp", "\n}\n\n}\n", "\n}\n\n//! Logs a step that was slow as an error.\ninline void log_timing_error(const char* name, double seconds) {\n    std::fprintf(stderr, \"[ruckig] error: %s was slow: %.3f s\\n\", name, seconds);\n}\n\n}\n", "timing")
    ui_commit(repo, ui_date(15, 14, 0), "feat(log): log a step that was slow as an error")
    done()

    # the clone's own branches on the server's master (merged PR 1173)
    git(repo, "branch", "-q", "bugfix/1174-empty", merged)
    start("story/1114-mine", merged)
    edit_once(repo, "include/ruckig/ruckig.hpp", "    //! Calculate a new trajectory for the given input\n    Result calculate(const InputParameter<DOFs, CustomVector>& input, Trajectory<DOFs, CustomVector>& trajectory) {",
              "    //! Forget the current input, so the next update calculates a new trajectory\n    void reset() {\n        current_input_initialized = false;\n    }\n\n"
              "    //! Calculate a new trajectory for the given input\n    Result calculate(const InputParameter<DOFs, CustomVector>& input, Trajectory<DOFs, CustomVector>& trajectory) {", "reset")
    ui_commit(repo, ui_date(18, 11, 0), "feat(ruckig): add reset to force a new calculation")
    append_text(repo, "test/test_target.cpp", '\n\nTEST_CASE("reset") {\n    Ruckig<1> otg(0.01);\n    otg.reset();\n    CHECK( otg.delta_time == 0.01 );\n}\n')
    ui_commit(repo, ui_date(18, 12, 0), "test(ruckig): reset keeps the cycle time")
    done()

    start("story/2101-retrigger", merged)
    write(repo, "include/ruckig/retrigger.hpp", "#pragma once\n\n\nnamespace ruckig {\n\n//! True when a new target should replace the running one.\ninline bool should_retrigger(double running, double requested) {\n    return (running != requested);\n}\n\n}\n")
    ui_commit(repo, ui_date(18, 13, 0), "feat(ruckig): decide when a move is retriggered")
    write(repo, "test/test-retrigger.cpp", test_head(repo, ["#include <ruckig/retrigger.hpp>"]) + 'TEST_CASE("golden: the same target is not a retrigger")\n{\n    CHECK_FALSE( should_retrigger(5.0, 5.0) );\n}\n')
    ui_commit(repo, ui_date(18, 13, 30), "test(ruckig): the same target is not a retrigger")
    edit_once(repo, "include/ruckig/retrigger.hpp", "\n}\n\n}\n", "\n}\n\n//! Targets closer than this are the same target.\nconstexpr double retrigger_tolerance {0.001};\n\n}\n", "tolerance")
    ui_commit(repo, ui_date(18, 14, 0), "feat(ruckig): add the retrigger tolerance")
    done()

    # review branches: seeded slips marked "// demo: <rule>" (the same rule names as the demo repository)
    start("story/2201-retrigger-review", merged)
    append_text(repo, "src/ruckig/brake.cpp", "\nvoid retrigger(int target)\n{\n\tint last_target = target; // demo: h-naming-local, locals are camelCase\n\tdrive(last_target);\n}\n")
    ui_commit(repo, ui_date(10, 8, 5), "feat(brake): retrigger the move")
    write(repo, "src/ruckig/watcher.cpp", "#include <thread>\n#include <ruckig/ruckig.hpp>\n\nstruct Watcher\n{\n\tint mCount = 0;\n\tvoid Start()\n\t{\n\t\tstd::thread worker([this] { mCount++; }); // demo: thread-unlocked-member, no lock\n\t\tworker.join();\n\t}\n};\n")
    ui_commit(repo, ui_date(10, 11, 40), "feat(brake): watch the retrigger")
    write(repo, "src/ruckig/retrigger_state.hpp", "#pragma once\nstruct retrigger_state { int Count; }; // demo: naming-class, types are PascalCase\n")
    ui_commit(repo, ui_date(11, 9, 25), "feat(brake): retrigger state")
    done()
    start("story/2202-search-thread", merged)
    write(repo, "src/ruckig/search.cpp", "#include <thread>\n#include \"path.h\"\n\nvoid StartSearch()\n{\n\tstd::thread search([] { ShortestPath(0, 9); }); // demo: thread-never-joined\n}\n")
    write(repo, "src/ruckig/path.cpp", "int Cost(int from, int to)\n{\n\treturn (to - from) * 2;   // no test calls Cost: allowed h-no-test\n}\n")
    ui_commit(repo, ui_date(11, 10, 0), "feat(path): search in a thread")
    done()
    start("story/2203-timing-log", merged)
    write(repo, "src/ruckig/timing_note.cpp", "#include <chrono>\n#include <cstdio>\n\nvoid LogTimingNote(const char* name)\n{\n\tchar* text = new char[64]; // demo: h-raw-new, guidelines: no raw new/delete\n\tstd::puts(text);\n\tdelete[] text;\n}\n")
    ui_commit(repo, ui_date(11, 15, 30), "feat(log): log the timing")
    done()
    start("story/2204-twice", merged)
    write(repo, "src/ruckig/twice.cpp", "int Twice(int value)\n{\n\treturn (value * 2);\n}\n")
    write(repo, "test/test-twice.cpp", test_head(repo) + 'int Twice(int value);\n\nTEST_CASE("golden: twice doubles the value")\n{\n    CHECK( Twice(2) == 4 );\n}\n')
    ui_commit(repo, ui_date(12, 9, 0), "feat(twice): add Twice with its test")
    done()
    start("story/2205-brake-comment", merged)
    write(repo, "src/ruckig/brake.cpp", "// Brake profiles that precede a trajectory.\n" + read(repo, "src/ruckig/brake.cpp"))
    ui_commit(repo, ui_date(12, 13, 0), "docs(brake): describe brake.cpp")
    done()
    for index in range(30):
        git(repo, "branch", "-q", "story/9%d-filler" % index, merged + "~1")

    # guidelines / feature/soft-limit: a separate (orphan) history of the guidelines script
    git(repo, "checkout", "-q", "--orphan", "guidelines/main")
    git(repo, "rm", "-rfq", ".")
    write(repo, ".redsquirrel/rules.json", RULES_JSON)
    write(repo, "src/Axis.cpp", "#include <cstring>\n\nvoid Copy(char* target, const char* from)\n{\n\tstrcpy(target, from);\n}\n")
    ui_commit(repo, ui_date(4, 9, 0), "chore(repo): start the example axis")
    git(repo, "checkout", "-q", "-b", "feature/soft-limit")
    write(repo, "src/Axis.cpp", "#include <cstring>\n\nvoid Copy(char* target, const char* from)\n{\n\tstrcpy(target, from);\n}\n\nint SoftLimit(int position, int limit)\n{\n\tif (position > limit)\n\t\tgoto clamp;\n\treturn position;\nclamp:\n\tchar text[32];\n\tstd::sprintf(text, \"%d\", limit);\n\treturn limit;\n}\n")
    ui_commit(repo, ui_date(4, 10, 0), "add a soft limit")
    git(repo, "checkout", "-q", BASE)

    # feature/replay-demo: 5 own commits on the replay sample (fork before master moved on)
    start("feature/replay-demo", replay_base)
    write(repo, "samples/replay-axis/src/Axis.cpp", "void Move(int target)\n{\n\tDrive(Clamp(target));\n}\n\nvoid Home()\n{\n\tDrive(0);\n}\n")
    ui_commit(repo, ui_date(6, 8, 0), "feat(axis): clamp the move target")
    write(repo, "samples/replay-axis/src/Axis.h", "#pragma once\nvoid Move(int target);\nvoid Home();\nvoid Trace();\n")
    ui_commit(repo, ui_date(6, 9, 0), "chore(debug): add a trace line")
    git(repo, "revert", "--no-edit", "HEAD", date=ui_date(6, 10, 0))
    write(repo, "samples/replay-axis/src/Axis.cpp", "void Move(int target)\n{\n\tDrive(Clamp(target));\n}\n\nvoid Home()\n{\n\tDrive(0, HomeSpeed());\n}\n")
    ui_commit(repo, ui_date(6, 11, 0), "feat(axis): add the home speed")
    write(repo, "samples/replay-axis/README.md", "# Axis\n\nMoves the axis and homes it at its own speed.\n")
    ui_commit(repo, ui_date(6, 12, 0), "docs: describe the home speed")
    git(repo, "branch", "-q", "backup/feature/replay-demo-old", "HEAD~2")
    done()

    ui["replay_base"] = replay_base
    return ui


def write_meta(meta, version, base):
    os.makedirs(meta)
    os.makedirs(os.path.join(meta, "expected"))
    os.makedirs(os.path.join(meta, "stories"))
    for case in CASES:
        key = case.expect(case.merged)
        key.update({"branch": case.branch, "story": case.story if case.has_pr else None})
        with open(os.path.join(meta, "expected", case.name + ".json"), "w", encoding="utf-8", newline="\n") as handle:
            json.dump(key, handle, indent=1, ensure_ascii=False)
            handle.write("\n")
        with open(os.path.join(meta, "stories", "%d.md" % case.story), "w", encoding="utf-8", newline="\n") as handle:
            if case.has_pr:
                handle.write("# %s\n\nStory %d, pull request %d, branch `%s`\n\n%s\n\nAcceptance criteria:\n%s\n\nPull request: %s\n\n%s\n" % (
                    case.title or "(no title text)", case.story, case.story + 1000, case.branch, case.description or "(empty)",
                    "\n".join("- " + c for c in case.criteria) or "(empty)", case.pr_title, case.pr_description or "(empty)"))
            else:
                handle.write("# %s\n\nNo pull request and no story.\n" % case.branch)
    for name, key in agent_expected(CASES).items():
        with open(os.path.join(meta, "expected", name + ".json"), "w", encoding="utf-8", newline="\n") as handle:
            json.dump(key, handle, indent=1)
            handle.write("\n")
    finding_keys = {"limit-sign": ("jMax", "0.0"), "loop-bound": ("dof", "degrees_of_freedom"), "magic-number": ("v_eps", "constant")}
    for check, words in finding_keys.items():
        with open(os.path.join(meta, "expected", "agent-finding-%s.json" % check), "w", encoding="utf-8", newline="\n") as handle:
            json.dump({"kind": "finding_triage", "must_find": list(words), "must_not_claim": [], "verdict": None, "may_ask_for_files": False,
                       "notes": "Is the finding real, why, the fix."}, handle, indent=1)
            handle.write("\n")
    write_ado(os.path.join(meta, "ado"), CASES, base)
    plan = packets_plan(CASES) + agent_plan(CASES, None)
    with open(os.path.join(meta, "packets.json"), "w", encoding="utf-8", newline="\n") as handle:
        json.dump({"version": version, "builder": BUILDER_VERSION, "packets": plan}, handle, indent=1)
        handle.write("\n")
    with open(os.path.join(meta, "cases.md"), "w", encoding="utf-8", newline="\n") as handle:
        handle.write("| branch | kind | verdict | files |\n|---|---|---|---|\n")
        for case in CASES:
            key = case.expect(case.merged)
            handle.write("| %s | %s | %s | %s |\n" % (case.branch, case.kind, key["verdict"], ", ".join(key["must_find"])))


def make_clone_and_origin(repo, folder, ui):
    """The working clone <folder>/focus-demo (feature/replay-demo checked out, untracked files as the demo leaves them) and the bare
    <folder>/origin.git, one commit ahead of what the clone fetched."""
    origin = os.path.join(folder, "origin.git")
    merged = ui["M"]
    subprocess.run(["git", "init", "-q", "--bare", "-b", BASE, origin], check=True)
    git(repo, "remote", "add", "origin", origin)
    git(repo, "push", "-q", "origin", "--all")
    git(repo, "push", "-q", "origin", "--tags")
    git(repo, "checkout", "-q", "feature/replay-demo")
    git(repo, "branch", "-q", "-f", BASE, merged + "~1")      # the local master is one commit behind the server's
    git(repo, "checkout", "-q", "-b", "server-work", merged)
    write(repo, "CHANGELOG.md", read(repo, "CHANGELOG.md").rstrip("\n") + "\n- The brake precision is noted in the readme.\n") if os.path.exists(os.path.join(repo, "CHANGELOG.md")) else write(repo, "CHANGELOG.md", "# Changelog\n\n- The brake precision is noted in the readme.\n")
    ui_commit(repo, ui_date(19, 9, 0), "Merged PR 1176: Note the brake precision in the changelog", "* docs(changelog): note the brake precision")
    ui["server_commit"] = git(repo, "rev-parse", "HEAD")
    git(repo, "push", "-q", "origin", "server-work:" + BASE)
    git(repo, "checkout", "-q", "feature/replay-demo")
    git(repo, "branch", "-q", "-D", "server-work")
    git(repo, "update-ref", "refs/remotes/origin/" + BASE, merged)   # what the clone knows from its last fetch
    git(repo, "branch", "-q", "--set-upstream-to=origin/" + BASE, BASE)
    for branch in ("story/1145-brake-hard-limit", "story/1114-mine"):
        git(repo, "branch", "-q", "--set-upstream-to=origin/" + branch, branch)
    write(repo, "NOTES.txt", "notes: check the home speed with the real drive\n")
    write(repo, "scratch/trace.csv", "x,y\n0,0\n5,10\n")
    if os.environ.get("DEMO_DIRTY") == "tracked":
        append_text(repo, "README.md", "\nTODO: describe the replay sample.\n")
    ui["commits"] = len(git(repo, "rev-list", "--all").split())
    ui["branches"] = len(git(repo, "for-each-ref", "refs/heads").splitlines())
    ui["master_commits"] = len(git(repo, "rev-list", merged).split())
    ui["branch_list"] = git(repo, "for-each-ref", "--format=%(refname:short)", "refs/heads").split()


def write_ui_ado(folder, ui):
    os.makedirs(folder, exist_ok=True)
    me, mate, reviewer, reviewer2, mate2 = "Golden Author", "Golden Teammate", "Golden Reviewer", "Golden Reviewer Two", "Golden Teammate Two"
    sysname = "Microsoft.VisualStudio.Services.TFS"

    def pr(pid, status, author, title, desc, branch, reviewers, created, closed=None):
        item = {"repository": {"id": REPOID, "name": "Demo", "project": {"id": PROJECT, "name": "Demo"}}, "pullRequestId": pid, "status": status,
                "createdBy": {"displayName": author}, "creationDate": created, "title": title, "description": desc, "sourceRefName": "refs/heads/" + branch,
                "targetRefName": "refs/heads/" + BASE, "mergeStatus": "succeeded", "isDraft": False,
                "reviewers": [{"vote": v, "isRequired": r, "displayName": n} for (n, v, r) in reviewers]}
        if closed:
            item["closedDate"] = closed
        return item

    def story(wid, kind, state, title, text, criteria, pid, assigned, tags=None):
        fields = {"System.WorkItemType": kind, "System.State": state, "System.BoardColumn": state, "System.IterationPath": "Demo\\Sprint 14", "System.Title": title,
                  "Microsoft.VSTS.Common.Priority": 2, "System.Description": text, "Microsoft.VSTS.Common.AcceptanceCriteria": criteria}
        if tags:
            fields["System.Tags"] = tags
        if assigned:
            fields["System.AssignedTo"] = {"displayName": assigned}
        item = {"id": wid, "fields": fields}
        if pid:
            item["relations"] = [{"rel": "ArtifactLink", "url": "vstfs:///Git/PullRequestId/%s%%2F%s%%2F%d" % (PROJECT, REPOID, pid)}]
        return item

    def sys_thread(tid, text="created the pull request"):
        return {"id": tid, "threadContext": None, "comments": [{"id": 1, "author": {"displayName": sysname}, "content": text, "commentType": "system"}],
                "properties": {"CodeReviewThreadType": {"$type": "System.String", "$value": "RefUpdate"}}, "isDeleted": False}

    def line_thread(tid, status, path, line, who, text, replies=()):
        comments = [{"id": 1, "author": {"displayName": who}, "content": text, "commentType": "text"}]
        for number, (reply_who, reply_text) in enumerate(replies, start=2):
            comments.append({"id": number, "parentCommentId": 1, "author": {"displayName": reply_who}, "content": reply_text, "commentType": "text"})
        return {"id": tid, "status": status, "threadContext": {"filePath": path, "rightFileStart": {"line": line, "offset": 1}}, "comments": comments, "isDeleted": False}

    s1145, s1172 = ui["story1145"], ui["story1172"]
    prs = [pr(1174, "active", me, "(feat) - Brake - Hard limit for the position brake",
              "BrakeProfile::get_position_brake_trajectory takes a hard limit now: the start velocity is clamped to it and a velocity beyond it is refused with a message on stderr.\n\n"
              "Tested: clamp to the given hard limit, refuse beyond it.", s1145["branch"], [(mate, 0, True), (reviewer, 10, False)], "2026-11-16T10:30:00.000Z"),
           pr(1172, "active", mate, "(feat) - Export - Export a motion profile as XML", "profile_to_xml writes the duration and the final position of a profile for the motion export.",
              s1172["branch"], [(reviewer2, 0, True), (me, 5, False)], "2026-11-13T10:30:00.000Z"),
           pr(1173, "completed", mate2, "(fix) - Cloud - Name the failed request in the cloud error",
              "The cloud error message says which request failed (POST /calculate).", "bugfix/1173-name-failed-request", [(me, 10, True)],
              "2026-11-17T09:00:00.000Z", "2026-11-18T09:00:00.000Z")]
    by_id = {p["pullRequestId"]: p for p in prs}
    items = {1145: story(1145, "User Story", "Active", "Limit the brake start velocity",
                         "<p>A start velocity beyond the hard limit must not be braked as if it were valid.</p><h2>Scope</h2><h3>Included</h3><ul><li>The position brake gets the hard limit as a parameter</li><li>A velocity beyond the hard limit is refused and logged</li></ul>",
                         "<ul><li>The start velocity is clamped to the hard limit.</li><li>A velocity beyond the limit is refused.</li><li>Tests added or updated</li></ul>", 1174, me),
             1172: story(1172, "User Story", "Active", "Export a motion profile as XML",
                         "<p>The motion export needs a profile as XML.</p><h2>Scope</h2><h3>Included</h3><ul><li>Duration and final position in one element</li></ul>",
                         "<ul><li>The XML has the duration.</li><li>The XML has the final position.</li><li>Tests added or updated</li></ul>", 1172, mate),
             1173: story(1173, "Bug", "Closed", "The cloud error does not say which request failed",
                         "<p>The error message of the cloud client does not name the request, which makes support cases hard to follow.</p>",
                         "<ul><li>The message names the request.</li></ul>", 1173, mate2),
             1180: story(1180, "User Story", "New", "Demo story: a new story waiting on the board", "<p>Demo text: nobody works on this one yet.</p>", "", None, None, tags="ToDescribe")}
    statuses = {1174: ["approved", "queued", "approved", "queued"], 1172: ["approved", "approved", "rejected", "queued"], 1173: ["approved"] * 4}
    threads = {1174: [sys_thread(8801), line_thread(7801, "active", "/" + s1145["refusal_file"], s1145["refusal_line"], mate, "Should the refusal also log the start velocity?"),
                      line_thread(7802, "fixed", "/" + s1145["test_file"], s1145["test_line"], reviewer, "Please add a test for the hard limit.",
                                  replies=[(me, "Good catch, added brake-hard-limit-inside.")])],
               1172: [sys_thread(8802), line_thread(7803, "active", "/" + s1172["file"], s1172["line"], reviewer2,
                                                    "Use a fixed number of digits for the numbers, std::to_string differs per locale.")],
               1173: [sys_thread(8803), sys_thread(8804, "completed the pull request")]}
    names = [("Work item linking", {}), ("Comment requirements", {}), ("Build", {"buildDefinitionId": 18, "displayName": "CI build (required)"}),
             ("Minimum number of reviewers", {"minimumApproverCount": 1})]
    team = "https://dev.azure.com/Contoso-DevOps/Demo/Demo%20Team/_apis/work/"
    ado_write(folder, "https://dev.azure.com/Contoso-DevOps/_apis/connectionData?api-version=7.1-preview", {"authenticatedUser": {"providerDisplayName": me}})
    ado_write(folder, team + "boards/Stories?" + API, {"name": "Stories", "columns": [{"name": "New", "columnType": "incoming"}, {"name": "Active", "columnType": "inProgress"},
                                                                                    {"name": "Resolved", "columnType": "inProgress"}, {"name": "Closed", "columnType": "outgoing"}]})
    ado_write(folder, team + "backlogs/Microsoft.RequirementCategory/workItems?" + API, {"workItems": [{"target": {"id": i}} for i in (1145, 1172, 1173, 1180)]})
    active = [by_id[1174], by_id[1172]]
    ado_write(folder, ADO_REPO + "pullrequests?searchCriteria.status=active&$top=100&" + API, {"value": active, "count": len(active)})
    ado_write(folder, ADO_REPO + "pullrequests?searchCriteria.status=completed&$top=20&" + API, {"value": [by_id[1173]], "count": 1})
    for p in prs:
        pid, ref, status = p["pullRequestId"], p["sourceRefName"], p["status"]
        ado_write(folder, ADO_REPO + "pullrequests?searchCriteria.status=active&searchCriteria.sourceRefName=" + enc(ref) + "&" + API,
                  {"value": [p] if status == "active" else [], "count": 1 if status == "active" else 0})
        ado_write(folder, ADO_REPO + "pullrequests/%d?%s" % (pid, API), {"value": [p], "count": 1})
        ado_write(folder, ADO_REPO + "pullRequests/%d/threads?%s" % (pid, API), {"value": threads[pid], "count": len(threads[pid])})
        story_id = 1145 if pid == 1174 else pid
        ado_write(folder, ADO_REPO + "pullRequests/%d/workitems?%s" % (pid, API),
                  {"count": 1, "value": [{"id": str(story_id), "url": "https://dev.azure.com/Contoso-DevOps/_apis/wit/workItems/%d" % story_id}]})
        value = [{"configuration": {"isEnabled": True, "isBlocking": True, "isDeleted": False, "settings": s, "type": {"displayName": n}}, "status": st}
                 for (n, s), st in zip(names, statuses[pid])]
        ado_write(folder, ADO_BASE + "policy/evaluations?artifactId=" + enc("vstfs:///CodeReview/CodeReviewId/%s/%d" % (PROJECT, pid)) + "&api-version=7.1-preview.1",
                  {"value": value, "count": len(value)})
    for wid, item in items.items():
        ado_write(folder, ADO_BASE + "wit/workitems?ids=%d&$expand=all&%s" % (wid, API), {"count": 1, "value": [item]})
    ado_write(folder, ADO_BASE + "wit/workitems?ids=1145,1172,1173,1180&$expand=all&" + API, {"count": 4, "value": [items[i] for i in (1145, 1172, 1173, 1180)]})


def find_zip(explicit):
    if explicit:
        return os.path.abspath(explicit)
    if os.environ.get("RS_GOLDEN_ZIP"):
        return os.path.abspath(os.environ["RS_GOLDEN_ZIP"])
    here = os.path.dirname(os.path.abspath(__file__))
    import glob
    for pattern in ("../../../_beta_zips/fixtures/ruckig-*.zip", "../../fixtures/ruckig-*.zip", "../../../tests/fixtures/ruckig-*.zip", "../../../fixtures/ruckig-*.zip"):
        hits = sorted(glob.glob(os.path.join(here, pattern)))
        if hits:
            return hits[-1]
    return None


def for_ui(folder, zip_arg):
    """--for-ui <folder>: <folder>/focus-demo, <folder>/origin.git, <folder>/golden_ado, as focus_repo.sh makes focus-demo and origin.git."""
    zip_path = find_zip(zip_arg)
    if not zip_path or not os.path.isfile(zip_path):
        print("no Ruckig zip found: pass --zip <ruckig-x.y.z.zip> or set RS_GOLDEN_ZIP")
        return 1
    folder = os.path.abspath(folder)
    os.makedirs(folder, exist_ok=True)
    digest = hashlib.sha256()
    for path in (zip_path, os.path.abspath(__file__)):
        with open(path, "rb") as handle:
            digest.update(handle.read())
    digest.update((BUILDER_VERSION + "-ui" + (os.environ.get("DEMO_DIRTY") or "")).encode())
    key = digest.hexdigest()[:12]
    cache = os.path.join(os.path.dirname(os.path.dirname(folder)), "golden-repo-cache")
    os.makedirs(cache, exist_ok=True)
    tar_path = os.path.join(cache, "golden-ui-%s.tar" % key)
    for name in ("focus-demo", "origin.git", "golden_ado", "golden_ui_facts.json"):
        path = os.path.join(folder, name)
        shutil.rmtree(path, ignore_errors=True) if os.path.isdir(path) else (os.remove(path) if os.path.exists(path) else None)
    if not os.path.isfile(tar_path) or "--no-cache" in sys.argv:
        build_root = tempfile.mkdtemp(prefix="golden_ui_")
        try:
            repo, version, ctx = build_core(zip_path, "master", build_root)
            ui = ui_states(repo, ctx, version)
            staging = os.path.join(build_root, "out")
            os.makedirs(staging)
            os.rename(repo, os.path.join(staging, "focus-demo"))
            make_clone_and_origin(os.path.join(staging, "focus-demo"), staging, ui)
            write_ui_ado(os.path.join(staging, "golden_ado"), ui)
            with open(os.path.join(staging, "golden_ui_facts.json"), "w", encoding="utf-8", newline="\n") as handle:
                json.dump(ui, handle, indent=1)
                handle.write("\n")
            part = tar_path + ".part"
            with tarfile.open(part, "w") as archive:
                for name in ("focus-demo", "origin.git", "golden_ado", "golden_ui_facts.json"):
                    archive.add(os.path.join(staging, name), arcname=name)
            os.replace(part, tar_path)
        finally:
            shutil.rmtree(build_root, ignore_errors=True)
    with tarfile.open(tar_path) as archive:
        archive.extractall(folder)
    git(os.path.join(folder, "focus-demo"), "remote", "set-url", "origin", os.path.join(folder, "origin.git"))
    print("golden ui repo: unpacked %s" % key)
    return 0


def packet_build(zip_path, out_dir, no_cache, base):
    digest = hashlib.sha256()
    for path in (zip_path, os.path.abspath(__file__)):
        with open(path, "rb") as handle:
            digest.update(handle.read())
    digest.update((BUILDER_VERSION + base).encode())
    key = digest.hexdigest()[:12]
    cache = os.path.join(out_dir, ".cache", "golden-%s.tar" % key)
    repo = os.path.join(out_dir, "repo")
    meta = os.path.join(out_dir, "meta")
    if os.path.isfile(cache) and not no_cache:
        for folder in (repo, meta):
            shutil.rmtree(folder, ignore_errors=True)
        with tarfile.open(cache) as archive:
            archive.extractall(out_dir)
        print("golden repository restored from %s" % cache)
        return 0
    for folder in (repo, meta):
        shutil.rmtree(folder, ignore_errors=True)
    build_root = tempfile.mkdtemp(prefix="golden_build_")
    try:
        try:
            built, version, ctx = build_core(zip_path, base, build_root)
        except TargetMissing as error:
            print("TARGET MISSING: %s" % error)
            return 2
        meta_tmp = os.path.join(build_root, "meta")
        write_meta(meta_tmp, version, base)
        os.makedirs(os.path.dirname(cache), exist_ok=True)
        part = cache + ".part"
        with tarfile.open(part, "w") as archive:
            archive.add(built, arcname="repo")
            archive.add(meta_tmp, arcname="meta")
        os.replace(part, cache)
        with tarfile.open(cache) as archive:
            archive.extractall(out_dir)
    finally:
        shutil.rmtree(build_root, ignore_errors=True)
    print("golden repository: %s (ruckig %s, %d branches, %d packets planned)" % (repo, version, len(CASES), len(json.load(open(os.path.join(meta, "packets.json")))["packets"])))
    return 0


def main():
    args = sys.argv[1:]
    base = "main"
    zip_arg = None
    ui_folder = None
    positional = []
    index = 0
    while index < len(args):
        arg = args[index]
        if arg == "--base":
            base = args[index + 1]
            index += 1
        elif arg == "--zip":
            zip_arg = args[index + 1]
            index += 1
        elif arg == "--for-ui":
            ui_folder = args[index + 1]
            index += 1
        elif not arg.startswith("--"):
            positional.append(arg)
        index += 1
    try:
        if ui_folder:
            return for_ui(ui_folder, zip_arg)
        if len(positional) != 2:
            print(__doc__)
            return 1
        zip_path, out_dir = os.path.abspath(positional[0]), os.path.abspath(positional[1])
        if not os.path.isfile(zip_path):
            print("no such zip: " + zip_path)
            return 1
        return packet_build(zip_path, out_dir, "--no-cache" in args, base)
    except TargetMissing as error:
        print("TARGET MISSING: %s" % error)
        return 2


if __name__ == "__main__":
    sys.exit(main())
