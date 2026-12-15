#!/usr/bin/env python3
"""Check that every source list agrees with the source files on disk.

The ``.cpp`` files under ``FLEET_APEX/geode-mod/src`` are the reference. Every
list is compared with what is on disk, so a file that nobody adds to a list
fails here first, and a list entry with no file fails too.

Why this exists: the v0.7.10 context query added
``src/Engine/Renderer/EglContextQuery.cpp``. Commit 806fd11 added the file but
left it out of two CI lists (the ``build.yml`` env ``RENDERER_SOURCES`` and the
engine-syntax ``TUS`` array), so the host-test jobs failed at link time while the
syntax gate passed without checking the file.

Lists checked (paths are relative to ``FLEET_APEX/geode-mod``):

* ``.github/workflows/build.yml`` -> env ``RENDERER_SOURCES``
* ``.github/workflows/build.yml`` -> ``TUS`` array in the engine-syntax job,
  plus its ``EXPECTED`` count
* ``FLEET_APEX/run_host_tests.sh`` -> ``RENDERER`` and every ``run_suite``
  source set
* ``FLEET_APEX/run_host_sanitizers.sh`` -> ``RENDERER``
* ``FLEET_APEX/run_gpu_harness.sh`` -> ``RENDERER_SRC``
* ``FLEET_APEX/geode-mod/CMakeLists.txt`` -> ``APEX_CORE_SOURCES``,
  ``APEX_RENDERER_SOURCES``, ``APEX_PRESENTATION_SOURCES`` and ``MOD_SOURCES``

An exclusion always needs a written reason, so a deliberate gap cannot appear
silently. Scope: text only. This says nothing about compilation, linking or
behaviour.

Usage:
    verify_source_lists.py [repo_root] [--matrix] [--self-test]
"""

import argparse
import re
import shutil
import sys
import tempfile
from pathlib import Path

# The engine-syntax TUS array holds the engine translation units. These files on
# disk are left out on purpose; each entry needs a reason.
TUS_ALLOWED_OMISSIONS = {
    "src/Engine/PerformanceHUD.cpp":
        "Geode-dependent (MOD_SOURCES); needs the Geode SDK, so it cannot be "
        "syntax-checked on the host",
}

# Host tests run without the Geode SDK. These files on disk are left out of
# every host suite on purpose; each entry needs a reason.
HOST_TEST_ALLOWED_OMISSIONS = {
    "src/main.cpp":
        "Geode mod entry point (MOD_SOURCES); needs the Geode SDK",
    "src/Engine/PerformanceHUD.cpp":
        "Geode-dependent (MOD_SOURCES); needs the Geode SDK",
    "src/UI/PerformanceDashboard.cpp":
        "Geode-dependent (MOD_SOURCES); needs the Geode SDK",
    "src/UI/GeodePreferences.cpp":
        "Geode-dependent (MOD_SOURCES); needs the Geode SDK",
}

# The GPU harness compiles a subset on purpose. Each entry needs a reason, so a
# new omission cannot appear silently.
GPU_HARNESS_ALLOWED_OMISSIONS = {
    "src/Engine/Renderer/RendererCoordinator.cpp":
        "host harness never builds FleetCore, which is the only caller",
    "src/Engine/Renderer/PlatformGlesRuntime.cpp":
        "host harness creates its own EGL context, so it never calls "
        "createPlatformGlesRuntime()",
}

# Lists that must hold exactly the renderer sources on disk.
RENDERER_LISTS = (
    "build.yml RENDERER_SOURCES",
    "run_host_tests.sh RENDERER",
    "run_host_sanitizers.sh RENDERER",
    "CMakeLists APEX_RENDERER_SOURCES",
)

# CMake source sets. Every .cpp on disk must sit in exactly one of them.
CMAKE_CPP_SETS = (
    "APEX_CORE_SOURCES",
    "APEX_RENDERER_SOURCES",
    "APEX_PRESENTATION_SOURCES",
    "MOD_SOURCES",
)


class ListResult:
    def __init__(self, name):
        self.name = name
        self.entries = []
        self.error = None


def strip_shell_path(entry):
    return entry.replace("$MOD/", "").replace("${MOD}/", "").strip()


def parse_build_yml(path):
    results = []
    text = path.read_text(encoding="utf-8").splitlines()

    env_list = ListResult("build.yml RENDERER_SOURCES")
    tus_list = ListResult("build.yml TUS")
    results.extend((env_list, tus_list))

    # env RENDERER_SOURCES: >- followed by a more indented block
    for index, line in enumerate(text):
        if re.match(r"^\s+RENDERER_SOURCES:\s*>-\s*$", line):
            indent = len(line) - len(line.lstrip())
            for follow in text[index + 1:]:
                if not follow.strip():
                    continue
                follow_indent = len(follow) - len(follow.lstrip())
                if follow_indent <= indent:
                    break
                env_list.entries.append(follow.strip())
            break
    else:
        env_list.error = "block not found"

    # EXPECTED=n, in the same job but after the array.
    expected = None
    for line in text:
        match = re.match(r"^\s*EXPECTED=(\d+)\s*$", line)
        if match:
            expected = int(match.group(1))
            break

    # TUS=( ... )
    for index, line in enumerate(text):
        if re.match(r"^\s+TUS=\(\s*$", line):
            for follow in text[index + 1:]:
                if re.match(r"^\s+\)\s*$", follow):
                    break
                if follow.strip():
                    tus_list.entries.append(follow.strip())
            break
    else:
        tus_list.error = "array not found"

    if expected is None:
        tus_list.error = "EXPECTED not found"
    elif expected != len(tus_list.entries):
        tus_list.error = ("EXPECTED is %d but the array holds %d entries"
                          % (expected, len(tus_list.entries)))

    return results


def parse_shell_list(path, name, marker):
    result = ListResult(name)
    if not path.is_file():
        result.error = "file not found: %s" % path
        return result
    text = path.read_text(encoding="utf-8")

    single = re.search(r'^%s="(.*)"\s*$' % re.escape(marker), text, re.MULTILINE)
    if single:
        result.entries = [strip_shell_path(item) for item in single.group(1).split()]
        if not result.entries:
            result.error = "empty list"
        return result

    block = re.search(r'^%s="\s*$\n(.*?)\n"\s*$' % re.escape(marker), text,
                      re.MULTILINE | re.DOTALL)
    if block:
        result.entries = [strip_shell_path(item)
                          for item in block.group(1).splitlines() if item.strip()]
        if not result.entries:
            result.error = "empty list"
        return result

    result.error = "%s not found" % marker
    return result


def parse_cmake_sets(path, names):
    results = {}
    if not path.is_file():
        for name in names:
            item = ListResult("CMakeLists %s" % name)
            item.error = "file not found: %s" % path
            results[item.name] = item
        return results
    text = path.read_text(encoding="utf-8").splitlines()
    for name in names:
        item = ListResult("CMakeLists %s" % name)
        found = False
        for index, line in enumerate(text):
            if re.match(r"^\s*set\(%s\b" % re.escape(name), line):
                found = True
                for follow in text[index + 1:]:
                    if re.match(r"^\s*\)", follow):
                        break
                    entry = follow.split("#", 1)[0].strip()
                    if entry:
                        item.entries.append(entry)
                break
        if not found:
            item.error = "set(%s not found" % name
        elif not item.entries:
            item.error = "empty list"
        results[item.name] = item
    return results


def expand_shell_vars(value, variables, depth=0):
    if depth > 8:
        return value

    def replace(match):
        name = match.group(1) or match.group(2)
        if name in variables:
            return expand_shell_vars(variables[name], variables, depth + 1)
        return match.group(0)

    return re.sub(r"\$\{([A-Za-z_][A-Za-z0-9_]*)\}|\$([A-Za-z_][A-Za-z0-9_]*)",
                  replace, value)


def parse_host_suites(path):
    """Return (suite_results, error). Each run_suite line has its own set."""
    if not path.is_file():
        return [], "file not found: %s" % path
    text = path.read_text(encoding="utf-8")
    variables = {}
    for match in re.finditer(r'^([A-Z_][A-Z0-9_]*)="([^"]*)"[ \t]*$', text,
                             re.MULTILINE):
        variables[match.group(1)] = match.group(2)

    suites = []
    for match in re.finditer(r'^run_suite\s+(\S+)\s+"([^"]*)"\s+(\S+)', text,
                             re.MULTILINE):
        name = match.group(1)
        expanded = expand_shell_vars(match.group(2), variables)
        item = ListResult("host suite %s" % name)
        item.entries = [strip_shell_path(token) for token in expanded.split()]
        if not item.entries:
            item.error = "empty source set"
        suites.append(item)
    if not suites:
        return [], "no run_suite lines found"
    return suites, None


def parse_gpu_harness(path):
    return parse_shell_list(path, "run_gpu_harness.sh RENDERER_SRC", "RENDERER_SRC")


def collect(repo_root):
    fleet = repo_root / "FLEET_APEX"
    mod = fleet / "geode-mod"
    results = parse_build_yml(repo_root / ".github" / "workflows" / "build.yml")
    results.append(parse_shell_list(fleet / "run_host_tests.sh",
                                    "run_host_tests.sh RENDERER", "RENDERER"))
    results.append(parse_shell_list(fleet / "run_host_sanitizers.sh",
                                    "run_host_sanitizers.sh RENDERER", "RENDERER"))
    results.append(parse_gpu_harness(fleet / "run_gpu_harness.sh"))
    cmake = parse_cmake_sets(mod / "CMakeLists.txt", CMAKE_CPP_SETS)
    for name in CMAKE_CPP_SETS:
        results.append(cmake["CMakeLists %s" % name])
    suites, suite_error = parse_host_suites(fleet / "run_host_tests.sh")
    results.extend(suites)
    return results, suite_error


def cpp_files_on_disk(mod):
    directory = mod / "src"
    if not directory.is_dir():
        return []
    return sorted(str(item.relative_to(mod)).replace("\\", "/")
                  for item in directory.rglob("*.cpp"))


def analyze(repo_root):
    """Return (results, suite_error, disk_files, failures)."""
    fleet = repo_root / "FLEET_APEX"
    mod = fleet / "geode-mod"

    results, suite_error = collect(repo_root)
    by_name = {item.name: item for item in results}

    disk_all = cpp_files_on_disk(mod)
    disk_set = set(disk_all)
    renderer_disk = {entry for entry in disk_all
                     if entry.startswith("src/Engine/Renderer/")}
    engine_disk = {entry for entry in disk_all
                   if entry.startswith("src/Engine/")}

    failures = []
    if suite_error:
        failures.append("run_host_tests.sh: %s" % suite_error)

    # Every list: no parse error, no duplicate, no entry without a file.
    for item in results:
        if item.error:
            failures.append("%s: %s" % (item.name, item.error))
        seen = set()
        for entry in item.entries:
            if entry in seen:
                failures.append("%s: duplicate entry: %s" % (item.name, entry))
            seen.add(entry)
            if not (mod / entry).is_file():
                failures.append("%s: lists %s, which is not on disk"
                                % (item.name, entry))

    # Every renderer list must hold exactly the renderer files on disk.
    for name in RENDERER_LISTS:
        item = by_name.get(name)
        if item is None or item.error:
            continue
        entries = set(item.entries)
        for missing in sorted(renderer_disk - entries):
            failures.append("%s: lacks %s (renderer file on disk)"
                            % (name, missing))
        for extra in sorted(entries - renderer_disk):
            failures.append("%s: lists %s, which is not on disk" % (name, extra))

    # CMake must compile every .cpp on disk exactly once.
    cmake_sets = {name: set(by_name["CMakeLists %s" % name].entries)
                  for name in CMAKE_CPP_SETS
                  if "CMakeLists %s" % name in by_name
                  and not by_name["CMakeLists %s" % name].error}
    for entry in disk_all:
        owners = sorted(name for name, entries in cmake_sets.items()
                        if entry in entries)
        if not owners:
            failures.append("CMakeLists: no source set lists %s (file on disk)" % entry)
        elif len(owners) > 1:
            failures.append("CMakeLists: %d source sets list %s: %s"
                            % (len(owners), entry, ", ".join(owners)))

    # Engine syntax gate: TUS must hold every engine file on disk except the
    # documented omissions. EXPECTED and duplicates are checked above.
    tus = by_name.get("build.yml TUS")
    if tus and not tus.error:
        entries = set(tus.entries)
        expected = engine_disk - set(TUS_ALLOWED_OMISSIONS)
        for missing in sorted(expected - entries):
            failures.append("build.yml TUS: lacks %s (engine file on disk)" % missing)
        for extra in sorted(entries - engine_disk):
            if (mod / extra).is_file():
                failures.append("build.yml TUS: lists %s, which is not under src/Engine"
                                % extra)
        for omitted in sorted(TUS_ALLOWED_OMISSIONS):
            if omitted not in disk_set:
                failures.append("build.yml TUS: allowed omission %s is not on disk any "
                                "more; remove it from the list" % omitted)
            elif omitted in entries:
                failures.append("build.yml TUS: lists %s, but it is an allowed "
                                "omission; remove the stale reason" % omitted)

    # GPU harness: renderer files on disk minus the documented omissions.
    harness = by_name.get("run_gpu_harness.sh RENDERER_SRC")
    if harness and not harness.error:
        entries = set(harness.entries)
        expected = renderer_disk - set(GPU_HARNESS_ALLOWED_OMISSIONS)
        for missing in sorted(expected - entries):
            failures.append("run_gpu_harness.sh RENDERER_SRC: lacks %s with no "
                            "documented reason" % missing)
        for omitted in sorted(GPU_HARNESS_ALLOWED_OMISSIONS):
            if omitted not in renderer_disk:
                failures.append("run_gpu_harness.sh RENDERER_SRC: allowed omission %s is "
                                "not on disk any more; remove it from the list" % omitted)
            elif omitted in entries:
                failures.append("run_gpu_harness.sh RENDERER_SRC: lists %s, but it is an "
                                "allowed omission; remove the stale reason" % omitted)

    # Host suites: every .cpp on disk is compiled by at least one suite, unless
    # it is a documented omission.
    suite_results = [item for item in results if item.name.startswith("host suite ")]
    covered = set()
    for item in suite_results:
        covered.update(item.entries)
    for entry in disk_all:
        if entry in HOST_TEST_ALLOWED_OMISSIONS:
            if entry in covered:
                failures.append("run_host_tests.sh: %s is listed as an allowed "
                                "omission but a host suite compiles it; remove the "
                                "stale reason" % entry)
        elif entry not in covered:
            failures.append("run_host_tests.sh: no host suite compiles %s (add it or "
                            "document an exclusion with a reason)" % entry)
    for omitted in sorted(HOST_TEST_ALLOWED_OMISSIONS):
        if omitted not in disk_set:
            failures.append("run_host_tests.sh: allowed omission %s is not on disk any "
                            "more; remove it from the list" % omitted)

    return results, suite_error, disk_all, failures


def print_matrix(results, disk_all):
    columns = [item.name for item in results]
    sets = [set(item.entries) for item in results]
    print("matrix: X = present, . = absent")
    legend = []
    for index, item in enumerate(results):
        legend.append("  [%d] %s (%d)" % (index + 1, item.name, len(item.entries)))
    name_width = max([len(entry) for entry in disk_all] + [24]) + 2
    for line in legend:
        print(line)
    print("")
    heading = "%-*s" % (name_width, "source file on disk")
    heading += "".join("%-3s" % (index + 1) for index in range(len(columns)))
    print(heading)
    for entry in disk_all:
        row = "%-*s" % (name_width, entry)
        row += "".join("%-3s" % ("X" if entry in entries else ".")
                       for entries in sets)
        print(row)
    print("")


def print_report(results, failures, disk_all, matrix):
    if matrix:
        print_matrix(results, disk_all)
    for item in results:
        print("%-46s %3d entries" % (item.name, len(item.entries)))
    print("")
    print("Reference: %d .cpp files under FLEET_APEX/geode-mod/src" % len(disk_all))
    if failures:
        for failure in failures:
            print("FAIL %s" % failure)
        print("")
        print("FAILED: %d problem(s) in the source lists." % len(failures))
        return 1
    print("PASSED: every list matches the source files on disk.")
    return 0


def copy_tree(source, target):
    for relative in (".github/workflows/build.yml",
                     "FLEET_APEX/run_host_tests.sh",
                     "FLEET_APEX/run_host_sanitizers.sh",
                     "FLEET_APEX/run_gpu_harness.sh",
                     "FLEET_APEX/geode-mod/CMakeLists.txt"):
        destination = target / relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source / relative, destination)
    shutil.copytree(source / "FLEET_APEX" / "geode-mod" / "src",
                    target / "FLEET_APEX" / "geode-mod" / "src")


def apply_mutation(root, relative, old, new):
    path = root / relative
    text = path.read_text(encoding="utf-8")
    if old not in text:
        return False
    path.write_text(text.replace(old, new, 1), encoding="utf-8")
    return True


def run_self_test(repo_root):
    """One scripted mutation per failure class. Each must be rejected."""
    cases = [
        ("entry with no file",
         ".github/workflows/build.yml",
         "    src/Engine/Renderer/RendererBenchmark.cpp\n",
         "    src/Engine/Renderer/RendererBenchmark.cpp\n"
         "    src/Engine/Renderer/Ghost.cpp\n",
         "which is not on disk"),
        ("duplicate entry",
         "FLEET_APEX/run_host_tests.sh",
         'src/Engine/Renderer/RendererBenchmark.cpp"',
         'src/Engine/Renderer/RendererBenchmark.cpp '
         'src/Engine/Renderer/RendererBenchmark.cpp"',
         "duplicate entry"),
        ("TUS != EXPECTED",
         ".github/workflows/build.yml",
         "          EXPECTED=41\n",
         "          EXPECTED=42\n",
         "EXPECTED is 42"),
        ("TUS missing a disk file",
         "FLEET_APEX/geode-mod/src/Engine/Renderer/NewRenderer.cpp",
         None,
         None,
         "build.yml TUS: lacks src/Engine/Renderer/NewRenderer.cpp"),
        ("harness omission without a reason",
         "FLEET_APEX/run_gpu_harness.sh",
         "  $MOD/src/Engine/Renderer/ShadowRenderer.cpp\n",
         "",
         "RENDERER_SRC: lacks src/Engine/Renderer/ShadowRenderer.cpp with no "
         "documented reason"),
        ("list mismatch",
         "FLEET_APEX/run_host_sanitizers.sh",
         " src/Engine/Renderer/EglContextQuery.cpp",
         "",
         "run_host_sanitizers.sh RENDERER: lacks "
         "src/Engine/Renderer/EglContextQuery.cpp"),
    ]

    overall = 0
    with tempfile.TemporaryDirectory() as tmp:
        base = Path(tmp) / "base"
        copy_tree(repo_root, base)
        _, _, _, base_failures = analyze(base)
        if base_failures:
            print("SELFTEST FAIL base copy is not clean: %s" % base_failures[0])
            return 1
        print("SELFTEST PASS base copy: 0 problems (exit 0)")

        for index, (label, relative, old, new, needle) in enumerate(cases, 1):
            work = Path(tmp) / ("case%d" % index)
            copy_tree(repo_root, work)
            if old is None:
                # A new file on disk that nobody added to a list.
                target = work / relative
                target.write_text("// new file on disk\n", encoding="utf-8")
            elif not apply_mutation(work, relative, old, new):
                print("SELFTEST FAIL %s: mutation text not found in %s"
                      % (label, relative))
                overall = 1
                continue
            _, _, _, failures = analyze(work)
            matched = any(needle in failure for failure in failures)
            if failures and matched:
                print("SELFTEST PASS %s: %d problem(s), exit 1"
                      % (label, len(failures)))
                print("  first: FAIL %s" % failures[0])
            else:
                print("SELFTEST FAIL %s: %d problem(s), expected match '%s'"
                      % (label, len(failures), needle))
                overall = 1
    return overall


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("repo_root", nargs="?", default=None)
    parser.add_argument("--matrix", action="store_true")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()

    repo_root = Path(args.repo_root) if args.repo_root else Path(__file__).resolve().parent.parent

    if args.self_test:
        return run_self_test(repo_root)

    results, _, disk_all, failures = analyze(repo_root)
    return print_report(results, failures, disk_all, args.matrix)


if __name__ == "__main__":
    sys.exit(main())
