#!/usr/bin/env python3
"""Early CI gate: validate the Geode mod metadata before any platform build.

Why this exists
---------------
Run 48979138682 spent nine host-test jobs and then failed all five platform
builds at CMake configure time, because ``mod.json`` declared
``"version": "v0.7.8.1"``. Geode's version parser accepts exactly three numeric
components, so the fourth one is rejected and every build fails on metadata that
a ten-millisecond check can read. This script is that check: it runs before the
platform matrix, so an invalid manifest fails once, cheaply, instead of five
times.

What "authoritative" means here
-------------------------------
``parse_geode_version`` is a direct mirror of the loader's own parser,
``VersionInfo::parse`` in ``geode-sdk/geode`` (``loader/src/utils/VersionInfo.cpp``):

    optional 'v'                 -- a single leading 'v' is skipped
    <major> '.' <minor> '.' <patch>   -- each a run of digits
    optional '-' <tag> ['.' <n>] -- tag is alpha | beta | prerelease | pr
    end of string                -- anything else is an error

There is no fourth component and no '+build' suffix in that grammar. The
self-test table below is part of the gate, so the mirror cannot quietly drift
from the documented rules.

Scope: metadata only. This proves nothing about compilation, packaging or
runtime behaviour, and it is not device evidence.
"""

from __future__ import annotations

import json
import re
import sys
from pathlib import Path

VERSION_TAGS = {"alpha", "beta", "prerelease", "pr"}
EXPECTED_ID = "xavynox.fleet-apex"
EXPECTED_NAME = "FLEET APEX"
EXPECTED_DEVELOPER = "xavynox"
EXPECTED_GEODE = "5.11.1"
EXPECTED_GD = "2.2081"
GD_PLATFORMS = ("android", "win", "mac", "ios")

PARSER_CASES = [
    # (input, accepted) -- mirrors VersionInfo::parse
    ("0.7.9", True),
    ("v0.7.9", True),
    ("v0.7.8", True),
    ("v1.0.0", True),
    ("v0.7.9-beta.2", True),
    ("v0.7.9-alpha", True),
    ("v0.7.8.1", False),   # four numeric components: the run-48979138682 failure
    ("0.7.8.1", False),
    ("v0.7", False),
    ("v0.7.9.0", False),
    ("v0.7.9+build.1", False),  # build metadata is not in the grammar
    ("v0.7.9-rc.1", False),     # unknown tag
    ("", False),
]


class VersionError(ValueError):
    """Raised with the same wording the loader uses, where it is comparable."""


def parse_geode_version(text: str) -> tuple[int, int, int, str | None]:
    """Mirror of Geode's ``VersionInfo::parse``.

    Returns (major, minor, patch, tag) and raises VersionError otherwise.
    """
    if not isinstance(text, str):
        raise VersionError("version is not a string")
    s = text
    i = 0

    if s[:1] == "v":
        i = 1

    def number(what: str) -> int:
        nonlocal i
        start = i
        while i < len(s) and s[i].isdigit():
            i += 1
        if i == start:
            raise VersionError(f"Unable to parse {what}")
        return int(s[start:i])

    major = number("major")
    if s[i:i + 1] != ".":
        raise VersionError("Minor version missing")
    i += 1

    minor = number("minor")
    if s[i:i + 1] != ".":
        raise VersionError("Patch version missing")
    i += 1

    patch = number("patch")

    tag: str | None = None
    if s[i:i + 1] == "-":
        i += 1
        start = i
        while i < len(s) and "a" <= s[i] <= "z":
            i += 1
        identifier = s[start:i]
        if identifier not in VERSION_TAGS:
            raise VersionError(f'Invalid tag "{identifier}"')
        tag = identifier
        if s[i:i + 1] == ".":
            i += 1
            start = i
            while i < len(s) and s[i].isdigit():
                i += 1
            if i == start:
                raise VersionError("Unable to parse tag number")
            tag = f"{tag}.{s[start:i]}"

    if i != len(s):
        raise VersionError(f"Expected end of version, found '{s[i]}'")

    return major, minor, patch, tag


def check_parser_contract(errors: list[str]) -> None:
    for value, accepted in PARSER_CASES:
        try:
            parse_geode_version(value)
            got = True
        except VersionError:
            got = False
        if got != accepted:
            errors.append(
                f"parser contract: {value!r} was {'accepted' if got else 'rejected'}, "
                f"expected {'accepted' if accepted else 'rejected'}"
            )


def validate(repo_root: Path) -> list[str]:
    errors: list[str] = []
    mod_root = repo_root / "FLEET_APEX" / "geode-mod"
    mod_json_path = mod_root / "mod.json"

    check_parser_contract(errors)

    try:
        raw = mod_json_path.read_text(encoding="utf-8")
    except OSError as exc:
        return errors + [f"cannot read {mod_json_path}: {exc}"]

    try:
        meta = json.loads(raw)
    except json.JSONDecodeError as exc:
        return errors + [f"{mod_json_path} is not valid JSON: {exc}"]
    if not isinstance(meta, dict):
        return errors + [f"{mod_json_path} must contain a JSON object"]

    required = ("geode", "version", "id", "name", "developer", "gd")
    for key in required:
        if key not in meta:
            errors.append(f'mod.json is missing the required key "{key}"')
    if errors:
        return errors

    version_text = meta["version"]
    try:
        major, minor, patch, tag = parse_geode_version(version_text)
        numeric = f"{major}.{minor}.{patch}"
        parsed = f"{numeric}{'-' + tag if tag else ''}"
        print(f'Geode parser accepted version {version_text!r} -> {parsed}')
    except VersionError as exc:
        errors.append(
            f'mod.json "version" {version_text!r} is invalid for Geode: {exc} '
            "(the loader requires major.minor.patch, optional -tag, and nothing after it)"
        )
        return errors

    if meta.get("geode") != EXPECTED_GEODE:
        errors.append(f'"geode" is {meta.get("geode")!r}, expected {EXPECTED_GEODE!r}')
    if meta.get("id") != EXPECTED_ID:
        errors.append(f'"id" is {meta.get("id")!r}, expected {EXPECTED_ID!r}')
    if meta.get("name") != EXPECTED_NAME:
        errors.append(f'"name" is {meta.get("name")!r}, expected {EXPECTED_NAME!r}')
    if meta.get("developer") != EXPECTED_DEVELOPER:
        errors.append(f'"developer" is {meta.get("developer")!r}, expected {EXPECTED_DEVELOPER!r}')

    gd = meta.get("gd")
    if not isinstance(gd, dict):
        errors.append(f'"gd" must be a per-platform object, got {gd!r}')
    else:
        for platform in GD_PLATFORMS:
            if gd.get(platform) != EXPECTED_GD:
                errors.append(
                    f'"gd.{platform}" is {gd.get(platform)!r}, expected {EXPECTED_GD!r}'
                )
        extra = sorted(set(gd) - set(GD_PLATFORMS))
        if extra:
            errors.append(f'"gd" has unknown platform keys: {", ".join(extra)}')

    if "dependencies" in meta and not isinstance(meta["dependencies"], dict):
        errors.append('"dependencies" must be an object')
    if meta.get("requires-patching"):
        errors.append('"requires-patching" must not be set (it means "requires JIT")')

    # One version, one truth: the manifest, the CMake project version, the
    # compiled fallback, the changelog heading and the CI artifact names all
    # have to agree, which is the drift that produced the stale v0.7.7 asserts.
    cmake_path = mod_root / "CMakeLists.txt"
    try:
        cmake = cmake_path.read_text(encoding="utf-8")
    except OSError as exc:
        errors.append(f"cannot read {cmake_path}: {exc}")
        cmake = ""
    project_version = None
    match = re.search(r"^\s*project\([^)]*?\bVERSION\s+([0-9][0-9.]*)", cmake, re.MULTILINE)
    if match:
        project_version = match.group(1)
        if project_version != numeric:
            errors.append(
                f"CMakeLists.txt declares project VERSION {project_version}, "
                f'but mod.json version is {version_text!r}'
            )
    else:
        errors.append("CMakeLists.txt has no project(... VERSION ...) declaration")

    fallback_path = mod_root / "include" / "Engine" / "FleetCore.h"
    try:
        fallback = fallback_path.read_text(encoding="utf-8")
    except OSError as exc:
        errors.append(f"cannot read {fallback_path}: {exc}")
        fallback = ""
    fb_match = re.search(r'#define\s+FLEET_APEX_VERSION\s+"([^"]*)"', fallback)
    if fb_match:
        if fb_match.group(1) != numeric:
            errors.append(
                f'FLEET_APEX_VERSION fallback is "{fb_match.group(1)}", '
                f'but mod.json version is {version_text!r}'
            )
    else:
        errors.append("FleetCore.h has no FLEET_APEX_VERSION fallback")

    # The UI preset identity carries its own fallback so the host-only UI build
    # compiles without CMake. It must agree with the manifest too, otherwise a
    # release could ship a benchmark preset naming a different version.
    prefs_path = mod_root / "include" / "UI" / "UIPreferences.h"
    try:
        prefs_header = prefs_path.read_text(encoding="utf-8")
    except OSError as exc:
        errors.append(f"cannot read {prefs_path}: {exc}")
        prefs_header = ""
    prefs_match = re.search(
        r'#define\s+FLEET_APEX_VERSION\s+"([^"]*)"', prefs_header)
    if prefs_match is None:
        errors.append("UIPreferences.h has no FLEET_APEX_VERSION fallback")
    elif prefs_match.group(1) != numeric:
        errors.append(
            f'UIPreferences.h fallback is "{prefs_match.group(1)}", '
            f'but mod.json version is {version_text!r}'
        )

    changelog_path = mod_root / "changelog.md"
    try:
        changelog = changelog_path.read_text(encoding="utf-8")
        heading = next(
            (line.strip() for line in changelog.splitlines() if line.startswith("## ")),
            "",
        )
    except OSError as exc:
        errors.append(f"cannot read {changelog_path}: {exc}")
        heading = ""
    if heading:
        expected_heading = f"## v{numeric}"
        if not heading.startswith(expected_heading):
            errors.append(
                f"changelog top heading is {heading!r}, expected it to start with "
                f"{expected_heading!r}"
            )

    workflow_path = repo_root / ".github" / "workflows" / "build.yml"
    try:
        workflow = workflow_path.read_text(encoding="utf-8")
    except OSError as exc:
        errors.append(f"cannot read {workflow_path}: {exc}")
        workflow = ""
    artifact_versions = sorted(set(re.findall(r"fleet-apex-v([0-9][^-\s\"']*)-", workflow)))
    for artifact_version in artifact_versions:
        if artifact_version != numeric:
            errors.append(
                f"CI artifact names use fleet-apex-v{artifact_version}-*, "
                f'but mod.json version is {version_text!r}'
            )
    if not artifact_versions:
        errors.append("CI workflow declares no fleet-apex-v<version>-<platform> artifact names")

    print(f"version           : {version_text} ({numeric})")
    print(f"geode / gd        : {meta.get('geode')} / {EXPECTED_GD} on {', '.join(GD_PLATFORMS)}")
    print(f"cmake project     : {project_version}")
    print(f"engine fallback   : {fb_match.group(1) if fb_match else 'missing'}")
    print(f"changelog heading : {heading}")
    print(f"artifact names    : {', '.join('v' + v for v in artifact_versions) or 'none'}")
    return errors


def main(argv: list[str]) -> int:
    repo_root = Path(argv[1]).resolve() if len(argv) > 1 else Path(__file__).resolve().parent.parent
    errors = validate(repo_root)

    if errors:
        for error in errors:
            print(f"::error::mod.json metadata: {error}")
        print(f"FAILED: {len(errors)} metadata problem(s)")
        return 1

    print("PASSED: the manifest is valid Geode metadata and every version source agrees.")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
