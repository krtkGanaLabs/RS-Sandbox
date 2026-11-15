#!/usr/bin/env python3
"""Deterministic generator of an APACE-sized synthetic C++ repository, for the scale benchmark.

    python tests/scale/gen_scale_repo.py OUT_DIR [--files 5000] [--modules 40] [--seed 1] [--history] [--commits 200]
                                                 [--summary FILE.json]

Everything is synthetic (invented module, class and method names); the same seed and options give byte-identical files
(and, with --history, identical commit hashes: fixed author, fixed dates).

What it writes into OUT_DIR (which must be empty or missing):
  * `--modules` folders `mNN_<name>/` with include/<name>/*.h, src/*.cpp, a CMakeLists.txt and a README.md.
    Classes have ~20 methods; ~30% derive from a header-only interface of their module (so there are class hierarchies).
  * Layered cross-module dependencies, biased toward a few "core" modules and classes, so call and include graphs have
    hot spots: every class holds 2-4 members of earlier classes (other modules mostly), includes their headers and calls
    both their instance methods and static helpers.
  * A dozen long files (5-10k lines) and six huge data tables of 0.7-2.3 MB: three in indexed folders, two in a `generated/`
    folder (left out by the default rules) and one over the indexer's 2 MB limit (skipped as too large).
  * docs/*.md guides, a root CMakeLists.txt.
  * With --history: a git repository with ~--commits commits on main plus short feature branches merged back.
Prints the counts (files, lines, bytes, classes, expected symbols, include and call edges) and, with --summary, writes them as JSON.
"""
import argparse
import json
import os
import random
import subprocess
import sys

MODULE_NAMES = [
    "common", "platform", "logging", "config", "memory", "threading", "io", "serialization", "math", "geometry",
    "motion", "axis", "kinematics", "trajectory", "safety", "fieldbus", "drives", "sensors", "vision", "calibration",
    "process", "recipe", "scheduler", "teaching", "placement", "bonding", "dispensing", "handling", "feeders", "pneumatics",
    "diagnostics", "simulation", "database", "network", "licence", "usermgmt", "reporting", "ui_model", "plugins", "scripting",
]
NOUNS = ["Axis", "Drive", "Channel", "Profile", "Buffer", "Queue", "Frame", "Packet", "Sensor", "Valve", "Table", "Segment", "Plan",
         "Target", "Limit", "Filter", "Window", "Report", "Recipe", "Cache", "Session", "Station", "Gripper", "Camera", "Offset",
         "Trigger", "Monitor", "Mapper", "Pool", "Node", "Link", "Timer", "Clock", "Pose", "Vector", "Matrix", "Region", "Lot"]
QUALIFIERS = ["Fast", "Safe", "Linear", "Rotary", "Shared", "Local", "Remote", "Cyclic", "Static", "Dynamic", "Primary", "Backup",
               "Raw", "Scaled", "Cached", "Pending", "Active", "Nominal", "Periodic", "Async"]
VERBS = ["Get", "Set", "Update", "Reset", "Start", "Stop", "Find", "Load", "Save", "Check", "Apply", "Compute", "Read", "Write", "Move",
         "Home", "Open", "Close", "Queue", "Flush", "Select", "Validate", "Convert", "Release", "Acquire", "Notify", "Register", "Scan"]
OBJECTS = ["State", "Value", "Limit", "Offset", "Range", "Mode", "Speed", "Position", "Status", "Config", "Entry", "Item", "Count",
           "Handle", "Context", "Result", "Error", "Event", "Mask", "Index"]
RETS = ["int", "bool", "double", "void", "int", "bool"]


class ClassInfo:
    def __init__(self, module, name, header_path, methods, statics):
        self.module = module        # module name
        self.name = name
        self.header = header_path   # include path, e.g. "motion/AxisController.h"
        self.methods = methods      # [(ret, name, param_kind)]
        self.statics = statics      # [name]

    @property
    def qualified(self):
        return "apace::%s::%s" % (self.module, self.name)


class Gen:
    def __init__(self, out, seed, files, modules, scale_long):
        self.out = out
        self.rng = random.Random(seed)
        self.files_target = files
        self.module_count = min(modules, len(MODULE_NAMES))
        self.modules = [(i, MODULE_NAMES[i]) for i in range(self.module_count)]
        self.classes = {name: [] for _, name in self.modules}
        self.interfaces = {name: [] for _, name in self.modules}
        self.written = []           # (relative path, bytes, lines)
        self.stats = {"classes": 0, "methods": 0, "symbols": 0, "include_edges": 0, "cross_module_includes": 0,
                      "call_sites": 0, "cross_module_calls": 0, "long_files": 0, "tables": 0, "oversize_files": 0}
        self.scale_long = scale_long
        self.sources = {name: [] for _, name in self.modules}

    # ---- file output
    def write(self, rel, text):
        path = os.path.join(self.out, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        data = text.encode("utf-8")
        with open(path, "wb") as handle:
            handle.write(data)
        self.written.append((rel, len(data), text.count("\n")))

    # ---- names
    def class_name(self, module, index):
        rng = self.rng
        return "%s%s%d" % (rng.choice(QUALIFIERS), rng.choice(NOUNS), index)

    def method_names(self, count):
        rng = self.rng
        names, seen = [], set()
        while len(names) < count:
            name = "%s%s%s" % (rng.choice(VERBS), rng.choice(OBJECTS), "" if len(names) < 40 else str(len(names)))
            if name not in seen:
                seen.add(name)
                names.append(name)
        return names

    # ---- dependency choice, biased toward low (core) modules and early classes
    def pick_dependency(self, module_index, own_name):
        rng = self.rng
        for _ in range(8):
            if module_index > 0 and rng.random() < 0.75:
                target = int(module_index * rng.random() ** 2)
            else:
                target = module_index
            name = self.modules[target][1]
            pool = self.classes[name]
            if pool:
                return pool[int(len(pool) * rng.random() ** 2)]
        return None

    # ---- one class
    def method_body(self, info, ret, kind, deps, own_methods, lines_budget):
        rng = self.rng
        p = "a, b" if kind == "ints" else "s"
        out = []
        out.append("\tint local = %s;" % ("a + b" if kind == "ints" else "static_cast<int>(s.size())"))
        for _ in range(lines_budget):
            roll = rng.random()
            if roll < 0.30 and deps:
                member, dep = rng.choice(deps)
                call = self.call_expression(member, dep, kind)
                out.append("\tlocal += static_cast<int>(%s);" % call)
                self.stats["call_sites"] += 1
                if dep.module != info.module:
                    self.stats["cross_module_calls"] += 1
            elif roll < 0.45 and own_methods:
                ret2, name2, kind2 = rng.choice(own_methods)
                arg = ("%s" % p) if kind2 == kind else ("a, b" if kind2 == "ints" else "std::to_string(local)")
                out.append("\tlocal += static_cast<int>(%s(%s));" % (name2, arg))
                self.stats["call_sites"] += 1
            elif roll < 0.60:
                out.append("\tif (local > %d)\n\t{\n\t\tlocal -= %d;\n\t}" % (rng.randint(10, 999), rng.randint(1, 9)))
            elif roll < 0.72:
                out.append("\tfor (int i = 0; i < %d; ++i)\n\t{\n\t\tcache_.push_back(local + i);\n\t}" % rng.randint(2, 16))
            elif roll < 0.82:
                out.append("\tstate_ = (state_ * %d + local) %% %d;" % (rng.randint(2, 9), rng.randint(100, 9999)))
            elif roll < 0.90:
                out.append("\t// %s %s %s" % (rng.choice(VERBS).lower(), rng.choice(OBJECTS).lower(), rng.choice(["first", "again", "once", "later"])))
            else:
                out.append("\tlocal = std::max(local, %d);" % rng.randint(0, 50))
        if ret == "void":
            out.append("\tstate_ += local;")
        elif ret == "bool":
            out.append("\treturn (local % 2) == 0;")
        elif ret == "double":
            out.append("\treturn local * 0.5;")
        else:
            out.append("\treturn local;")
        return "\n".join(out)

    def call_expression(self, member, dep, kind):
        rng = self.rng
        if dep.statics and rng.random() < 0.35:
            return "%s::%s(a)" % (dep.qualified, rng.choice(dep.statics))
        ret, name, dep_kind = rng.choice(dep.methods)
        arg = "a, b" if dep_kind == "ints" else "std::to_string(a)"
        if kind == "str" and dep_kind == "ints":
            arg = "static_cast<int>(s.size()), 1"
        return "%s.%s(%s)" % (member, name, arg)

    def make_class(self, module_index, module, index, method_count, body_lines, long_file=False, name=None):
        rng = self.rng
        name = name or self.class_name(module, index)
        while any(c.name == name for c in self.classes[module]):
            name += "x"
        base = None
        if self.interfaces[module] and rng.random() < 0.30:
            base = rng.choice(self.interfaces[module])
        dep_count = rng.randint(2, 4)
        deps, used = [], set()
        for k in range(dep_count):
            dep = self.pick_dependency(module_index, name)
            if dep is not None and dep.qualified not in used:
                used.add(dep.qualified)
                deps.append(("dep%d_" % k, dep))
        names = self.method_names(method_count)
        methods = []
        if base is not None:
            methods.extend(base.methods)
        for method_name in names:
            if len(methods) >= method_count and base is not None:
                break
            kind = "str" if rng.random() < 0.2 else "ints"
            methods.append((rng.choice(RETS), method_name, kind))
        statics = ["Make%d" % k for k in range(rng.randint(1, 3))]
        header_rel = "%s/%s.h" % (module, name)
        info = ClassInfo(module, name, header_rel, methods, statics)

        def sig(kind):
            return "int a, int b" if kind == "ints" else "const std::string& s"

        h = ["#pragma once", "", "#include <algorithm>", "#include <string>", "#include <vector>"]
        if base is not None:
            h.append('#include "%s"' % base.header)
        for _, dep in deps:
            h.append('#include "%s"' % dep.header)
            self.stats["include_edges"] += 1
            if dep.module != module:
                self.stats["cross_module_includes"] += 1
        h += ["", "namespace apace::%s" % module, "{", "/// %s: %s %s for the %s subsystem (synthetic)." % (
            name, rng.choice(VERBS).lower(), rng.choice(OBJECTS).lower(), module),
            "class %s%s" % (name, (" : public %s" % base.name) if base is not None else ""), "{", "public:",
            "\t%s();" % name, "\t~%s();" % name]
        for ret, method_name, kind in methods:
            h.append("\t%s %s(%s)%s;" % (ret, method_name, sig(kind), " override" if base is not None and (ret, method_name, kind) in base.methods else ""))
        for static_name in statics:
            h.append("\tstatic int %s(int a);" % static_name)
        h += ["", "private:", "\tint state_ = 0;", "\tstd::vector<int> cache_;"]
        for member, dep in deps:
            h.append("\t%s %s;" % (dep.qualified, member))
        h += ["};", "}", ""]
        self.write("%s/include/%s" % (module, header_rel), "\n".join(h))

        c = ['#include "%s"' % header_rel, "", "namespace apace::%s" % module, "{", "%s::%s() = default;" % (name, name),
             "%s::~%s() = default;" % (name, name), ""]
        own = []
        for ret, method_name, kind in methods:
            budget = body_lines if not long_file else rng.randint(body_lines, body_lines + 8)
            body = self.method_body(info, ret, kind, deps, own[-6:] if own else [], rng.randint(max(2, budget - 3), budget + 3))
            c.append("%s %s::%s(%s)\n{\n%s\n}\n" % (ret, name, method_name, sig(kind), body))
            own.append((ret, method_name, kind))
        for static_name in statics:
            c.append("int %s::%s(int a)\n{\n\treturn (a * %d + %d);\n}\n" % (name, static_name, rng.randint(2, 9), rng.randint(0, 99)))
        c += ["}", ""]
        source_rel = "%s/src/%s.cpp" % (module, name)
        self.write(source_rel, "\n".join(c))
        self.sources[module].append("src/%s.cpp" % name)
        self.classes[module].append(info)
        self.stats["classes"] += 1
        self.stats["methods"] += len(methods) + len(statics)
        # symbols: the class, a declaration and a definition of each method (+ constructor and destructor pair)
        self.stats["symbols"] += 1 + 2 * (len(methods) + len(statics) + 2)
        return info

    def make_interface(self, module, index):
        rng = self.rng
        name = "I%s%d" % (rng.choice(NOUNS), index)
        methods = [(rng.choice(RETS), n, "ints") for n in self.method_names(5)]
        info = ClassInfo(module, name, "%s/%s.h" % (module, name), methods, [])
        h = ["#pragma once", "", "namespace apace::%s" % module, "{", "class %s" % name, "{", "public:", "\tvirtual ~%s() = default;" % name]
        for ret, method_name, _ in methods:
            h.append("\tvirtual %s %s(int a, int b) = 0;" % (ret, method_name))
        h += ["};", "}", ""]
        self.write("%s/include/%s" % (module, info.header), "\n".join(h))
        self.interfaces[module].append(info)
        self.stats["classes"] += 1
        self.stats["symbols"] += 1 + len(methods) + 1
        return info

    # ---- generated tables (data heavy, symbol light)
    def make_table(self, module, number, kilobytes):
        rng = self.rng
        lines = ["// Generated table %d for %s. Do not edit." % (number, module), "#include <cstdint>", "",
                 "namespace apace::%s::generated" % module, "{", "struct Row%d { std::uint32_t code; std::int32_t low; std::int32_t high; double gain; };" % number,
                 "extern const Row%d kTable%d[];" % (number, number), "const Row%d kTable%d[] = {" % (number, number)]
        size = sum(len(x) + 1 for x in lines)
        row = 0
        while size < kilobytes * 1024:
            text = "\t{ 0x%08X, %d, %d, %.4f }," % (rng.getrandbits(32), rng.randint(-9999, 0), rng.randint(0, 9999), rng.random() * 10)
            lines.append(text)
            size += len(text) + 1
            row += 1
        lines += ["};", "const unsigned kTable%dRows = %d;" % (number, row), "", "enum class Code%d" % number, "{"]
        for k in range(1500):
            lines.append("\tE%d_%d = %d," % (number, k, k))
        lines += ["};", "}", ""]
        # Files in a folder called "generated" are left out of the index by the default rules (a few are meant to be);
        # the others sit in "tables" and are indexed.
        folder = "generated" if number in (6, 22) else "tables"
        self.write("%s/src/%s/Table%d.cpp" % (module, folder, number), "\n".join(lines))
        self.sources[module].append("src/%s/Table%d.cpp" % (folder, number))
        self.stats["tables"] += 1
        self.stats["symbols"] += 4
        if kilobytes * 1024 > 2_000_000:
            self.stats["oversize_files"] += 1

    # ---- module scaffolding
    def make_module_files(self, module_index, module):
        deps = sorted({c.module for c in self.classes[module]} - {module})
        text = ["add_library(%s STATIC" % module] + ["\t%s" % s for s in sorted(self.sources[module])] + [")",
                "target_include_directories(%s PUBLIC include)" % module]
        if deps:
            text.append("target_link_libraries(%s PUBLIC %s)" % (module, " ".join(deps)))
        self.write("%s/CMakeLists.txt" % module, "\n".join(text) + "\n")
        readme = ["# %s" % module, "", "Synthetic module %d of the scale repository." % module_index if False else "Synthetic module of the scale repository.",
                  "", "## Classes", ""]
        for info in self.classes[module][:12]:
            readme.append("* `%s` with %d methods" % (info.name, len(info.methods)))
        readme += ["", "## Dependencies", "", ", ".join(deps) if deps else "none", ""]
        self.write("%s/README.md" % module, "\n".join(readme))

    def run(self):
        rng = self.rng
        long_modules = set(rng.sample(range(self.module_count), min(12, self.module_count)))
        table_plan = [(2, 600), (6, 900), (10, 1400), (14, 1900), (18, 2300), (22, 700)]   # (module index, KB); the 2300 KB one is over the limit
        fixed = self.module_count * 2 + 30 + len(long_modules) * 2 + len(table_plan) + 1
        per_class_files = 2.0
        interfaces_per_module = 3
        classes_total = int((self.files_target - fixed - interfaces_per_module * self.module_count) / per_class_files)
        per_module = max(2, classes_total // self.module_count)
        extra = classes_total - per_module * self.module_count
        for module_index, module in self.modules:
            for k in range(interfaces_per_module):
                self.make_interface(module, k)
            count = per_module + (1 if module_index < extra else 0)
            if module_index in long_modules:
                count -= 1
            for k in range(count):
                self.make_class(module_index, module, k, rng.randint(14, 26), rng.randint(3, 6))
            if module_index in long_modules:
                # ~200 methods of ~35 lines: 5-10k lines in a single source file
                per_long = int(190 * self.scale_long)
                self.make_class(module_index, module, 9000 + module_index, max(20, per_long), 14, long_file=True,
                                name="%sManager" % module.title().replace("_", ""))
                self.stats["long_files"] += 1
        for module_index, kilobytes in table_plan:
            if module_index < self.module_count:
                self.make_table(self.modules[module_index][1], module_index, int(kilobytes * self.scale_long) if self.scale_long < 1 else kilobytes)
        for module_index, module in self.modules:
            self.make_module_files(module_index, module)
        root = ["cmake_minimum_required(VERSION 3.20)", "project(ScaleRepo LANGUAGES CXX)", "set(CMAKE_CXX_STANDARD 20)"]
        root += ["add_subdirectory(%s)" % module for _, module in self.modules]
        self.write("CMakeLists.txt", "\n".join(root) + "\n")
        for number in range(30):
            sections = ["# Guide %d: %s" % (number, rng.choice(NOUNS).lower())]
            for section in range(rng.randint(3, 6)):
                sections += ["", "## %s %s" % (rng.choice(VERBS), rng.choice(OBJECTS).lower()), "",
                             "The %s %s the %s before the %s is %s. See `%s`." % (
                                 rng.choice(NOUNS).lower(), rng.choice(["checks", "reads", "writes", "queues"]), rng.choice(OBJECTS).lower(),
                                 rng.choice(NOUNS).lower(), rng.choice(["ready", "armed", "idle", "closed"]),
                                 rng.choice(self.classes[self.modules[rng.randrange(self.module_count)][1]] or [ClassInfo("x", "None", "", [], [])]).name)]
            self.write("docs/guide_%02d.md" % number, "\n".join(sections) + "\n")

    # ---- git history
    def history(self, commits):
        rng = random.Random(4242)
        env = dict(os.environ, GIT_AUTHOR_NAME="Synthetic Dev", GIT_AUTHOR_EMAIL="dev@scale.invalid",
                   GIT_COMMITTER_NAME="Synthetic Dev", GIT_COMMITTER_EMAIL="dev@scale.invalid")
        clock = [1_700_000_000]

        def git(*args):
            env["GIT_AUTHOR_DATE"] = env["GIT_COMMITTER_DATE"] = "%d +0000" % clock[0]
            result = subprocess.run(["git", "-C", self.out] + list(args), env=env, capture_output=True, text=True)
            if result.returncode != 0:
                raise RuntimeError("git %s: %s" % (" ".join(args), result.stderr))

        git("init", "-q", "-b", "main")
        git("config", "gc.auto", "0")
        git("add", "-A")
        clock[0] += 3600
        git("commit", "-q", "-m", "chore(repo): initial import")
        sources = [p for p, _, _ in self.written if p.endswith(".cpp") and "/generated/" not in p and "/tables/" not in p]
        made, branch_no = 1, 0

        def edit_commit(message, count):
            for path in rng.sample(sources, count):
                full = os.path.join(self.out, path)
                with open(full, "a", encoding="utf-8") as handle:
                    handle.write("\n// revision %d\nnamespace { const int kRevision%d = %d; }\n" % (made, made, rng.randint(1, 999)))
            clock[0] += rng.randint(600, 90000)
            git("add", "-A")
            git("commit", "-q", "-m", message)

        while made < commits:
            if made % 20 == 10:
                branch_no += 1
                git("checkout", "-q", "-b", "feature/work-%d" % branch_no)
                for step in range(rng.randint(2, 4)):
                    edit_commit("feat(%s): change %d.%d" % (rng.choice(MODULE_NAMES[:self.module_count]), branch_no, step), rng.randint(2, 10))
                    made += 1
                git("checkout", "-q", "main")
                if branch_no % 2 == 0:
                    clock[0] += 600
                    git("merge", "-q", "--no-ff", "-m", "chore(merge): feature/work-%d" % branch_no, "feature/work-%d" % branch_no)
                    made += 1
            else:
                edit_commit("fix(%s): adjust %s" % (rng.choice(MODULE_NAMES[:self.module_count]), rng.choice(OBJECTS).lower()), rng.randint(1, 12))
                made += 1
        return made


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("out")
    parser.add_argument("--files", type=int, default=5000, help="about this many files (default 5000)")
    parser.add_argument("--modules", type=int, default=40)
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--history", action="store_true", help="also create a git history (slower)")
    parser.add_argument("--commits", type=int, default=200)
    parser.add_argument("--summary", help="write the counts as JSON")
    args = parser.parse_args()
    if os.path.exists(args.out) and os.listdir(args.out):
        print("gen_scale_repo: %s is not empty" % args.out, file=sys.stderr)
        return 2
    scale = min(1.0, args.files / 5000.0)   # long files and tables shrink with a smaller repository
    gen = Gen(args.out, args.seed, args.files, args.modules, scale)
    gen.run()
    commits = gen.history(args.commits) if args.history else 0
    total_bytes = sum(b for _, b, _ in gen.written)
    total_lines = sum(n for _, _, n in gen.written)
    by_ext = {}
    for path, size, _ in gen.written:
        ext = os.path.splitext(path)[1] or os.path.basename(path)
        by_ext[ext] = by_ext.get(ext, 0) + 1
    longest = sorted(gen.written, key=lambda x: -x[2])[:3]
    summary = dict(gen.stats, files=len(gen.written), modules=gen.module_count, lines=total_lines, bytes=total_bytes,
                   files_by_extension=by_ext, longest=[{"path": p, "lines": n, "bytes": b} for p, b, n in longest],
                   commits=commits, seed=args.seed)
    print("generated %d files in %d modules, %d lines, %.1f MB; %d classes, ~%d symbols expected, %d include edges (%d cross-module), "
          "%d call sites (%d cross-module), %d long files, %d tables (%d over 2 MB), %d commits" % (
              summary["files"], summary["modules"], total_lines, total_bytes / 1e6, summary["classes"], summary["symbols"],
              summary["include_edges"], summary["cross_module_includes"], summary["call_sites"], summary["cross_module_calls"],
              summary["long_files"], summary["tables"], summary["oversize_files"], commits))
    if args.summary:
        with open(args.summary, "w", encoding="utf-8") as handle:
            json.dump(summary, handle, indent=2, sort_keys=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
