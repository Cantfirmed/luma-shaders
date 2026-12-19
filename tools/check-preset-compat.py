#!/usr/bin/env python3
"""Keeps CommunityShadersCompat.json in step with the settings Luma Shaders and Community Shaders have.

Presets made for Community Shaders get the parity values of each Luma-only setting they leave out. This check fails
when a scene-controllable setting only Luma has is in neither "parity" nor "exempt", when an entry names a setting
Community Shaders now has too, when a "csDefaults" entry is not a setting both builds have, or when "lumaOnlyFeatures"
disagrees with the feature lists.

Community Shaders' features and settings come from a committed snapshot. Refresh it from an extracted Community
Shaders source tree with
    python tools/check-preset-compat.py --update-snapshot --cs-source-dir <path> --cs-ref <commit>
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
TABLE = REPO / "package/SKSE/Plugins/CommunityShaders/CommunityShadersCompat.json"
SNAPSHOT = REPO / "tools/cs-settings-snapshot.json"
GENERATOR = REPO / "cmake/generate_scene_settings_catalog.py"
ENTRY = re.compile(r'\s*\{ "([^"]*)", "[^"]*", "([^"]*)", "([^"]*)",')
SHORT_NAME = re.compile(r'GetShortName\(\)[^{]*\{\s*return\s+"([A-Za-z0-9]+)"')


def collect_features(source_dir: Path) -> list[str]:
    names: set[str] = set()
    for path in (source_dir / "src").rglob("*.h"):
        names.update(SHORT_NAME.findall(path.read_text(encoding="utf-8", errors="ignore")))
    return sorted(names)


def collect_settings(source_dir: Path) -> dict[str, list[str]]:
    with tempfile.TemporaryDirectory() as out_dir:
        subprocess.run(
            [sys.executable, "-I", str(GENERATOR), "--source-dir", str(source_dir), "--out-dir", out_dir],
            check=True,
            stdout=subprocess.DEVNULL,
        )
        settings: dict[str, set[str]] = {}
        catalog = Path(out_dir) / "SceneSettingsCatalog.generated.cpp"
        for line in catalog.read_text(encoding="utf-8").splitlines():
            match = ENTRY.match(line)
            if match:
                feature, group, key = match.groups()
                settings.setdefault(feature, set()).add("/".join(part for part in (group, key) if part))
    return {feature: sorted(paths) for feature, paths in sorted(settings.items())}


def update_snapshot(source_dir: Path, ref: str) -> int:
    snapshot = {"ref": ref, "features": collect_features(source_dir), "settings": collect_settings(source_dir)}
    SNAPSHOT.write_text(json.dumps(snapshot, indent=2) + "\n", encoding="utf-8", newline="\n")
    print(f"Wrote {SNAPSHOT.relative_to(REPO)}: {len(snapshot['features'])} features, {len(snapshot['settings'])} with scene settings, from {ref}")
    return 0


def covers(entry: str, path: str) -> bool:
    return path == entry or path.startswith(entry + "/")


def check() -> int:
    table = json.loads(TABLE.read_text(encoding="utf-8"))
    snapshot = json.loads(SNAPSHOT.read_text(encoding="utf-8"))
    cs_features = set(snapshot["features"])
    cs = snapshot["settings"]
    luma_features = set(collect_features(REPO))
    luma = collect_settings(REPO)
    only_features = set(table.get("lumaOnlyFeatures", []))
    parity = table.get("parity", {})
    exempt = table.get("exempt", {})
    cs_defaults = table.get("csDefaults", {})
    errors: list[str] = []

    for feature, values in parity.items():
        if not isinstance(values, dict):
            errors.append(f"parity.{feature} must be an object of setting values")
    for feature, values in cs_defaults.items():
        if not isinstance(values, dict):
            errors.append(f"csDefaults.{feature} must be an object of setting values")
    for feature, paths in exempt.items():
        if not isinstance(paths, list) or not all(isinstance(path, str) for path in paths):
            errors.append(f"exempt.{feature} must be a list of setting paths")
    if errors:
        print("\n".join(errors))
        return 1

    for feature in sorted(luma_features - cs_features - only_features):
        errors.append(f"{feature} is only in Luma Shaders: add it to lumaOnlyFeatures")
    for feature in sorted(only_features & cs_features):
        errors.append(f"{feature} is in Community Shaders now: remove it from lumaOnlyFeatures")
    for feature in sorted(only_features - luma_features):
        errors.append(f"{feature} in lumaOnlyFeatures is not a feature here")

    for feature in sorted(set(luma) - only_features):
        cs_paths = set(cs.get(feature, []))
        entries = list(parity.get(feature, {})) + list(exempt.get(feature, []))
        for path in sorted(set(luma[feature]) - cs_paths):
            if not any(covers(entry, path) for entry in entries):
                errors.append(f"{feature}/{path} is only in Luma Shaders: add it to parity (the value that looks like Community Shaders) or exempt")
        for entry in entries:
            if any(covers(entry, path) for path in cs_paths):
                errors.append(f"{feature}/{entry} is in Community Shaders now: remove it from parity/exempt")
            if not any(covers(entry, path) for path in luma[feature]):
                errors.append(f"{feature}/{entry} in parity/exempt is not a scene setting here")

    for feature, values in cs_defaults.items():
        for key in values:
            if not any(covers(key, path) for path in cs.get(feature, [])) or not any(covers(key, path) for path in luma.get(feature, [])):
                errors.append(f"csDefaults {feature}/{key} is not a setting both builds have")

    for feature in sorted((set(parity) | set(exempt)) - set(luma)):
        errors.append(f"{feature} in parity/exempt has no scene settings here")

    if errors:
        print("\n".join(errors))
        print(f"\n{len(errors)} problem(s) in {TABLE.relative_to(REPO)}")
        return 1
    print(f"OK: CommunityShadersCompat.json covers every Luma-only setting (Community Shaders {snapshot.get('ref', '?')}).")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--update-snapshot", action="store_true", help="regenerate the Community Shaders snapshot from --cs-source-dir")
    parser.add_argument("--cs-source-dir", type=Path, help="extracted Community Shaders source tree (with src, cmake and features)")
    parser.add_argument("--cs-ref", default="unknown", help="commit the source tree is from, recorded in the snapshot")
    args = parser.parse_args()
    if args.update_snapshot:
        if not args.cs_source_dir:
            parser.error("--update-snapshot needs --cs-source-dir")
        return update_snapshot(args.cs_source_dir, args.cs_ref)
    return check()


if __name__ == "__main__":
    sys.exit(main())
