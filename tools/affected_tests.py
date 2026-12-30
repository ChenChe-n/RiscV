#!/usr/bin/env python3
"""Build and run the functional tests affected by changed files."""

from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from typing import Any


SOURCE = Path(__file__).resolve().parents[1]
FUNCTIONAL_LABELS = {"unit", "integration"}


def run(command: list[str], *, cwd: Path = SOURCE, capture: bool = False) -> subprocess.CompletedProcess[str]:
    return subprocess.run(command, cwd=cwd, text=True, check=False,
                          stdout=subprocess.PIPE if capture else None,
                          stderr=subprocess.PIPE if capture else None)


def git_output(*args: str) -> str:
    result = run(["git", *args], capture=True)
    if result.returncode:
        raise RuntimeError(result.stderr.strip() or "git command failed")
    return result.stdout


def normalize(path: str) -> str:
    return path.replace("\\", "/").removeprefix("./")


def changed_paths(args: argparse.Namespace) -> list[str]:
    if args.files is not None:
        return sorted({normalize(p) for p in args.files})
    if args.base:
        tracked = git_output("diff", "--name-only", "-z", args.base).split("\0")
        untracked = git_output("ls-files", "--others", "--exclude-standard", "-z").split("\0")
        return sorted({normalize(p) for p in tracked + untracked if p})

    status = git_output("status", "--porcelain", "-z")
    if status:
        paths: set[str] = set()
        fields = status.split("\0")
        i = 0
        while i < len(fields) and fields[i]:
            entry = fields[i]
            path = entry[3:]
            paths.add(normalize(path))
            i += 1
            if entry[:2].strip().find("R") >= 0 or entry[:2].strip().find("C") >= 0:
                if i < len(fields):
                    paths.add(normalize(fields[i]))
                    i += 1
        return sorted(paths)
    return sorted({normalize(p) for p in git_output("diff", "--name-only", "-z", "HEAD~1", "HEAD").split("\0") if p})


def discover(build_dir: Path) -> list[dict[str, Any]]:
    result = run(["ctest", "--test-dir", str(build_dir), "--show-only=json-v1"], capture=True)
    if result.returncode:
        raise RuntimeError(result.stderr.strip() or "CTest JSON discovery failed")
    data = json.loads(result.stdout)
    tests = []
    for test in data.get("tests", []):
        command = test.get("command", [])
        labels: set[str] = set()
        for prop in test.get("properties", []):
            if prop.get("name") == "LABELS":
                value = prop.get("value", [])
                labels.update(value if isinstance(value, list) else [str(value)])
        # CTest 3.30's --show-only=json-v1 omits the command field in some
        # generators. The final test-name component is the target suffix;
        # JIT CMake targets add the jit_ prefix (including allocator/vm).
        parts = test["name"].split(".")
        suffix = parts[-1]
        target = "jit_" + suffix if len(parts) > 1 and parts[1] == "jit" else suffix
        if isinstance(command, list) and command and isinstance(command[0], str):
            target = Path(command[0]).stem
        tests.append({"name": test["name"], "target": target,
                      "labels": labels, "command": command})
    return tests


def is_functional(test: dict[str, Any]) -> bool:
    return bool(test["labels"] & FUNCTIONAL_LABELS)


def select(paths: list[str], tests: list[dict[str, Any]], full: bool) -> tuple[list[dict[str, Any]], list[str]]:
    functional = [t for t in tests if is_functional(t)]
    if full:
        return functional, []
    names = {t["name"] for t in functional}
    selected: set[str] = set()
    warnings: list[str] = []
    notes: list[str] = []

    def matching(pattern: str) -> set[str]:
        return {name for name in names if re.search(pattern, name)}

    for raw in paths:
        p = normalize(raw)
        if p.startswith(("doc/", "out/", ".git/")) or p in {"doc", "out"}:
            continue
        if p.startswith("examples/"):
            notes.append(f"{p}: example changes do not select functional tests")
            continue
        if p.startswith(("tests/differential/", "tests/benchmark/")):
            notes.append(f"{p}: differential/benchmark tests are outside functional selection")
            continue
        if p in {"CMakeLists.txt", "CMakePresets.json", "tests/CMakeLists.txt"} or p.startswith("tests/framework/"):
            selected.update(names)
            continue
        m = re.fullmatch(r"tests/unit/(.+)/([^/]+)\.cpp", p)
        if m:
            stem = Path(m.group(2)).stem
            found = {t["name"] for t in functional
                     if t["target"] in {stem, "jit_" + stem}
                     or t["name"].endswith("." + stem)}
            if not found and p.startswith("tests/unit/jit/"):
                # Some JIT targets are named for their group and case rather
                # than the source basename, so retain the whole JIT group.
                found = matching(r"^unit\.jit\.")
            if found:
                selected.update(found)
            else:
                warnings.append(f"{p}: no discovered target matched {stem}; selecting all functional tests")
                selected.update(names)
            continue
        m = re.fullmatch(r"tests/unit/([^/]+)/([^/]+)\.hpp", p)
        if m:
            # Shared test helpers are named after the functional group they
            # serve (for example vector_memory_sv39_common.hpp); map to the
            # longest matching test-name prefix before falling back to the
            # whole module.
            module = m.group(1)
            stem = m.group(2)
            while stem.endswith("_common"):
                stem = stem[:-len("_common")]
            found: set[str] = set()
            while stem:
                found = matching(r"^unit\." + re.escape(module) + r"\." + re.escape(stem))
                if found:
                    break
                stem = stem.rsplit("_", 1)[0] if "_" in stem else ""
            if found:
                selected.update(found)
            else:
                selected.update(matching(r"^unit\." + re.escape(module) + r"\."))
            continue
        m = re.fullmatch(r"tests/unit/([^/]+)/(.+)", p)
        if m:
            found = matching(r"^unit\." + re.escape(m.group(1)) + r"\.")
            selected.update(found)
            continue
        m = re.fullmatch(r"tests/integration/(.+)/([^/]+)\.cpp", p)
        if m:
            stem = Path(m.group(2)).stem
            found = {t["name"] for t in functional if "integration" in t["labels"] and t["target"] == stem}
            selected.update(found)
            continue
        if p.startswith("tests/"):
            warnings.append(f"{p}: unmapped test change; selecting all functional tests")
            selected.update(names)
            continue
        if p.startswith("include/cvm2/jit/arch/riscv/"):
            selected.update(matching(r"^unit\.jit\.riscv_"))
            continue
        if p.startswith("include/cvm2/jit/"):
            selected.update(matching(r"^unit\.jit\."))
            continue
        if p in {"include/cvm2/cpu/cpu.hpp", "include/cvm2/debug/stats.hpp", "include/cvm2/cvm2.hpp"}:
            selected.update(names)
            continue
        if (p.startswith("include/cvm2/cpu/exec/modules/vector")
                or p in {"include/cvm2/cpu/exec/modules/zvbb.hpp",
                         "include/cvm2/cpu/exec/modules/zvbc.hpp"}
                or p == "include/cvm2/cpu/reg/vector.hpp"):
            selected.update(matching(r"^unit\.cpu\.(vector_|zvbb$|zvbc$|zvkt_multiply$|rva23_profile$|gating$)"))
            continue
        if p.startswith("include/cvm2/cpu/"):
            selected.update(matching(r"^unit\.cpu\."))
            continue
        if p.startswith("include/cvm2/memory/"):
            selected.update(matching(r"^unit\.(memory\.|jit\.memory\.|cpu\.(supm|cmo$|vector_memory|rva23_profile$))"))
            continue
        if p.startswith("include/cvm2/devices/"):
            selected.update(matching(r"^unit\.(devices|machine)\."))
            continue
        if p.startswith("include/cvm2/machine/"):
            selected.update(matching(r"^unit\.(machine|jit)\."))
            continue
        if p.startswith("include/cvm2/host/"):
            selected.update(matching(r"^unit\.host\."))
            continue
        if p.startswith("include/cvm2/debug/"):
            selected.update(matching(r"^unit\.(cpu\.debug$|jit\..*step_debug$)"))
            continue
        if p.startswith("include/cvm2/isa/") or p.startswith("include/cvm2/core/"):
            selected.update(names)
            continue
        warnings.append(f"{p}: no mapping known; selecting all functional tests")
        selected.update(names)

    return [t for t in functional if t["name"] in selected], warnings + ["NOTE: " + n for n in notes]


def resolve_build_dir(args: argparse.Namespace) -> Path:
    if args.build_dir:
        return Path(args.build_dir).expanduser().resolve()
    if args.preset:
        data = json.loads((SOURCE / "CMakePresets.json").read_text(encoding="utf-8"))
        preset = next((p for p in data.get("configurePresets", []) if p["name"] == args.preset), None)
        if preset is None:
            raise RuntimeError(f"configure preset not found: {args.preset}")
        binary = preset["binaryDir"].replace("${sourceDir}", str(SOURCE)).replace("${presetName}", args.preset)
        return Path(binary).resolve()
    if os.environ.get("CVM_BUILD_DIR"):
        return Path(os.environ["CVM_BUILD_DIR"]).expanduser().resolve()
    for rel in ("out/build/gcc", "out/build/win-jit-all", "out/build/win-test-jit"):
        candidate = SOURCE / rel
        if (candidate / "CMakeCache.txt").is_file():
            print(f"Using configured build directory: {candidate}")
            return candidate
    raise RuntimeError("no build dir found; pass --build-dir/--preset or set CVM_BUILD_DIR")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--files", nargs="+", help="explicit changed paths")
    parser.add_argument("--base", help="compare tracked and untracked changes against this ref")
    parser.add_argument("--build-dir")
    parser.add_argument("--preset")
    parser.add_argument("--jobs", type=int, default=16)
    parser.add_argument("--full", action="store_true", help="run all unit and integration tests")
    parser.add_argument("--no-build", action="store_true")
    parser.add_argument("--no-run", action="store_true")
    parser.add_argument("--list", action="store_true", help="show selection without building or running")
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    try:
        build_dir = resolve_build_dir(args)
        paths = changed_paths(args)
        tests = discover(build_dir)
        full = args.full
        selected, messages = select(paths, tests, full)
        print("Changed files:")
        for path in paths:
            suffix = " (deleted or absent)" if not (SOURCE / Path(path)).exists() else ""
            print(f"  {path}{suffix}")
        for message in messages:
            print(f"Warning: {message}" if not message.startswith("NOTE:") else message[6:])
        groups: dict[str, int] = {}
        for test in selected:
            parts = test["name"].split(".")
            group = ".".join(parts[:2]) if len(parts) > 2 else test["name"]
            groups[group] = groups.get(group, 0) + 1
        if groups:
            summary = ", ".join(f"{group}={count}" for group, count in sorted(groups.items()))
            print(f"Selected groups: {summary}")
        print(f"Selection: {'full functional' if full else 'affected'}; {len(selected)} tests")
        for test in selected:
            print(f"  {test['name']}  [target: {test['target']}]")
        if not selected:
            print("No functional tests selected; nothing to build or run.")
            return 0
        if args.list:
            return 0
        targets = sorted({t["target"] for t in selected})
        if not args.no_build:
            result = run(["cmake", "--build", str(build_dir), "--target", *targets,
                          "--parallel", str(args.jobs)])
            if result.returncode:
                return result.returncode
        if args.no_run:
            return 0
        regex = "^(" + "|".join(re.escape(t["name"]) for t in selected) + ")$"
        result = run(["ctest", "--test-dir", str(build_dir), "--tests-regex", regex,
                      "--output-on-failure", "-j", str(args.jobs)])
        if full:
            print("Full functional test run finished.")
        return result.returncode
    except (OSError, RuntimeError, ValueError, json.JSONDecodeError) as exc:
        print(f"affected_tests.py: error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
