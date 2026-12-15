#!/usr/bin/env python3
"""Check that every source list names the same renderer sources.

Why this exists: the v0.7.10 context query added
``src/Engine/Renderer/EglContextQuery.cpp``. Some lists were updated and some
were not, so a build could pass in one place and fail in another. This check
compares every list against the files on disk, so the drift fails here first.

Lists checked (all paths are relative to ``FLEET_APEX/geode-mod``):

* ``.github/workflows/build.yml`` -> env ``RENDERER_SOURCES``
* ``.github/workflows/build.yml`` -> ``TUS`` array in the engine-syntax job,
  plus its ``EXPECTED`` count
* ``FLEET_APEX/run_host_tests.sh`` -> ``RENDERER``
* ``FLEET_APEX/run_host_sanitizers.sh`` -> ``RENDERER``
* ``FLEET_APEX/run_gpu_harness.sh`` -> ``RENDERER_SRC``
* ``FLEET_APEX/geode-mod/CMakeLists.txt`` -> ``APEX_RENDERER_SOURCES``

Scope: text only. This says nothing about compilation, linking or behaviour.
"""

import argparse
import re
import sys
from pathlib import Path

# The GPU harness compiles a subset on purpose. Each entry needs a reason, so a
# new omission cannot appear silently.
GPU_HARNESS_ALLOWED_OMISSIONS = {
    "src/Engine/Renderer/RendererCoordinator.cpp":
        "host harness never builds FleetCore, which is the only caller",
    "src/Engine/Renderer/PlatformGlesRuntime.cpp":
        "host harness creates its own EGL context, so it never calls "
        "createPlatformGlesRuntime()",
}

# Lists that must hold exactly the renderer sources. The engine-syntax TUS array
# also holds the plain engine translation units, so it is a superset and is
# checked separately below.
FULL_LISTS = (
    "build.yml RENDERER_SOURCES",
    "run_host_tests.sh RENDERER",
    "run_host_sanitizers.sh RENDERER",
    "CMakeLists APEX_RENDERER_SOURCES",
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


def parse_cmake_list(path):
    result = ListResult("CMakeLists APEX_RENDERER_SOURCES")
    if not path.is_file():
        result.error = "file not found: %s" % path
        return result
    text = path.read_text(encoding="utf-8").splitlines()
    for index, line in enumerate(text):
        if re.match(r"^\s*set\(APEX_RENDERER_SOURCES\s*$", line):
            for follow in text[index + 1:]:
                if re.match(r"^\s*\)\s*$", follow):
                    break
                item = follow.strip()
                if not item or item.startswith("#"):
                    continue
                result.entries.append(item)
            break
    else:
        result.error = "set(APEX_RENDERER_SOURCES not found"
    return result


def collect(repo_root):
    fleet = repo_root / "FLEET_APEX"
    mod = fleet / "geode-mod"
    results = parse_build_yml(repo_root / ".github" / "workflows" / "build.yml")
    results.append(parse_shell_list(fleet / "run_host_tests.sh",
                                    "run_host_tests.sh RENDERER", "RENDERER"))
    results.append(parse_shell_list(fleet / "run_host_sanitizers.sh",
                                    "run_host_sanitizers.sh RENDERER", "RENDERER"))
    results.append(parse_shell_list(fleet / "run_gpu_harness.sh",
                                    "run_gpu_harness.sh RENDERER_SRC", "RENDERER_SRC"))
    results.append(parse_cmake_list(mod / "CMakeLists.txt"))
    return results


def renderer_files_on_disk(mod):
    directory = mod / "src" / "Engine" / "Renderer"
    if not directory.is_dir():
        return set()
    return {"src/Engine/Renderer/%s" % item.name for item in directory.glob("*.cpp")}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("repo_root", nargs="?", default=None)
    parser.add_argument("--matrix", action="store_true")
    args = parser.parse_args()

    repo_root = Path(args.repo_root) if args.repo_root else Path(__file__).resolve().parent.parent
    mod = repo_root / "FLEET_APEX" / "geode-mod"

    results = collect(repo_root)
    by_name = {item.name: item for item in results}
    disk = renderer_files_on_disk(mod)

    failures = []
    for item in results:
        if item.error:
            failures.append("%s: %s" % (item.name, item.error))
        for entry in item.entries:
            if not (mod / entry).is_file():
                failures.append("%s: missing file on disk: %s" % (item.name, entry))

    full_sets = {name: set(by_name[name].entries) for name in FULL_LISTS
                 if name in by_name and not by_name[name].error}

    if full_sets:
        reference_name = FULL_LISTS[0]
        reference = full_sets.get(reference_name, set())
        for name, entries in full_sets.items():
            if entries == reference:
                continue
            for missing in sorted(reference - entries):
                failures.append("%s: lacks %s (present in %s)" % (name, missing, reference_name))
            for extra in sorted(entries - reference):
                failures.append("%s: has %s, not in %s" % (name, extra, reference_name))

        if disk:
            for missing in sorted(disk - reference):
                failures.append("%s: renderer file on disk is in no list: %s"
                                % (reference_name, missing))
            for extra in sorted(reference - disk):
                failures.append("%s: lists a file that is not on disk: %s"
                                % (reference_name, extra))

    tus = by_name.get("build.yml TUS")
    if full_sets and tus and not tus.error:
        reference = full_sets[FULL_LISTS[0]]
        for missing in sorted(reference - set(tus.entries)):
            failures.append("build.yml TUS: lacks %s (present in %s)"
                            % (missing, FULL_LISTS[0]))
        if len(set(tus.entries)) != len(tus.entries):
            failures.append("build.yml TUS: holds a duplicate entry")

    harness = by_name.get("run_gpu_harness.sh RENDERER_SRC")
    if harness and not harness.error and full_sets:
        reference = full_sets[FULL_LISTS[0]]
        expected_harness = reference - set(GPU_HARNESS_ALLOWED_OMISSIONS)
        # The allowed omissions are already removed from expected_harness, so
        # anything still missing has no documented reason and is a failure.
        for missing in sorted(expected_harness - set(harness.entries)):
            failures.append("run_gpu_harness.sh RENDERER_SRC: lacks %s with no documented reason"
                            % missing)
        for extra in sorted(set(harness.entries) - reference):
            failures.append("run_gpu_harness.sh RENDERER_SRC: has %s, not in %s"
                            % (extra, FULL_LISTS[0]))
        for allowed in GPU_HARNESS_ALLOWED_OMISSIONS:
            if allowed not in reference:
                failures.append("run_gpu_harness.sh RENDERER_SRC: allowed omission %s is not "
                                "in %s any more; remove it from the allowance"
                                % (allowed, FULL_LISTS[0]))

    if args.matrix:
        columns = [item.name for item in results]
        print("matrix: X = present, . = absent")
        width = max(len(item) for item in columns) + 2
        heading = "%-58s" % "renderer source"
        heading += "".join("%-*s" % (width, index + 1) for index in range(len(columns)))
        print(heading)
        for index, name in enumerate(columns):
            print("  [%d] %s (%d entries)" % (index + 1, name, len(by_name[name].entries)))
        for entry in sorted(disk | set().union(*[set(item.entries) for item in results])):
            row = "%-58s" % entry
            for item in results:
                row += "%-*s" % (width, "X" if entry in item.entries else ".")
            print(row)
        print("")

    for item in results:
        print("%-38s %3d entries" % (item.name, len(item.entries)))

    if failures:
        print("")
        for failure in failures:
            print("FAIL %s" % failure)
        print("")
        print("FAILED: %d problem(s) in the source lists." % len(failures))
        return 1
    print("")
    print("PASSED: every list matches the renderer sources on disk.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
