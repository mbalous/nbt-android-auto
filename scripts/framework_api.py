#!/usr/bin/env python3
"""Query, validate, refresh, and generate link stubs for selected NBT framework APIs."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
API = ROOT / "toolchain/framework-api"
CATALOG = API / "catalog"
PROFILE = API / "profiles/original-nbt.json"
DECLARATIONS = API / "declarations.json"
IDENTIFIER = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
SHA256 = re.compile(r"^[0-9a-f]{64}$")
BUILTIN_EXPORTS = {"__bss_start", "_btext", "_edata", "_end"}
HMI_PROVIDERS = ("libAppFramework.A.so", "libCoreFramework.A.so")


def load_json(path):
    return json.loads(Path(path).read_text(encoding="utf-8"))


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def profile_record(profile_path=PROFILE):
    profile = load_json(profile_path)
    if (profile.get("schema_version") != 2 or not isinstance(profile.get("profile"), str) or
            not isinstance(profile.get("providers"), dict) or not profile["providers"]):
        raise ValueError("Unsupported framework profile")
    for provider, sha256 in profile["providers"].items():
        if (not re.fullmatch(r"[A-Za-z0-9_][A-Za-z0-9_.-]*", provider) or
                not isinstance(sha256, str) or not SHA256.fullmatch(sha256)):
            raise ValueError("Invalid framework provider identity")
    return profile


def shard_name(provider, sha256):
    return provider + "-" + sha256[:12] + ".json"


def catalog_records(catalog=CATALOG, profile_path=PROFILE):
    profile = profile_record(profile_path)
    index = load_json(Path(catalog) / "index.json")
    if (index.get("schema_version") != 2 or index.get("profile") != profile["profile"] or
            index.get("scope") != "selected-providers" or
            set(index.get("providers", {})) != set(profile["providers"])):
        raise ValueError("Catalog differs from selected framework profile")
    records, paths = {}, set()
    for provider, sha256 in profile["providers"].items():
        entry = index["providers"][provider]
        filename = shard_name(provider, sha256)
        if entry != {"sha256": sha256, "shard": filename} or filename in paths:
            raise ValueError("Invalid or colliding catalog shard: " + provider)
        paths.add(filename)
        shard = load_json(Path(catalog) / "symbols" / filename)
        if (shard.get("schema_version") != 2 or shard.get("profile") != profile["profile"] or
                shard.get("sha256") != sha256 or shard.get("provider") != provider or
                shard.get("elf", {}).get("class") != "ELF32" or
                shard["elf"].get("machine") != "Intel 80386" or
                shard["elf"].get("data") != "2's complement, little endian"):
            raise ValueError("Catalog shard identity or target differs: " + provider)
        if not isinstance(shard.get("exports"), list) or not shard["exports"]:
            raise ValueError("Provider has no exports: " + provider)
        names = set()
        for symbol in shard["exports"]:
            name = symbol["name"]
            if not isinstance(name, str) or name in names:
                raise ValueError("Invalid or duplicate provider export: " + provider)
            names.add(name)
        records[provider] = shard
    actual = {path.name for path in (Path(catalog) / "symbols").iterdir()}
    if actual != paths:
        raise ValueError("Catalog contains missing or unselected shards")
    return profile, records


def selected_symbols(catalog, profile, provider):
    if provider not in profile["providers"]:
        raise ValueError("Provider is not selected in profile: " + provider)
    sha256 = profile["providers"][provider]
    shard = load_json(Path(catalog) / "symbols" / shard_name(provider, sha256))
    if shard.get("sha256") != sha256 or shard.get("provider") != provider:
        raise ValueError("Catalog shard identity differs from profile: " + provider)
    return [(s["name"], "func" if s["type"] == "FUNC" else "object", s.get("size", 0))
            for s in shard["exports"]
            if s["name"] not in BUILTIN_EXPORTS and IDENTIFIER.fullmatch(s["name"]) and
            (s["type"] == "FUNC" or (s["type"] == "OBJECT" and s.get("size", 0) > 0))]


def stub_function(name):
    if not IDENTIFIER.fullmatch(name):
        raise ValueError("Invalid stub symbol: " + name)
    return "void %s(void) { __builtin_trap(); }\n" % name


def generate_provider(catalog, profile, provider):
    records = selected_symbols(catalog, profile, provider)
    if not records:
        raise ValueError("No linkable exports for provider: " + provider)
    source = ["/* generated link-only library; never execute or ship */\n"]
    for name, kind, size in records:
        source.append(stub_function(name) if kind == "func" else
                      "char %s[%d] __attribute__((aligned(4)));\n" % (name, size))
    return "".join(source).encode("ascii"), records


def generate_hmi_stubs(catalog=CATALOG, profile_path=PROFILE):
    profile, _ = catalog_records(catalog, profile_path)
    sources, exports = {}, {}
    for provider, filename in zip(HMI_PROVIDERS, ("app.c", "core.c")):
        sources[filename], records = generate_provider(catalog, profile, provider)
        exports[provider] = {name for name, _, _ in records}
    return sources, exports


def declarations(catalog=CATALOG, profile_path=PROFILE, path=DECLARATIONS):
    profile, records = catalog_records(catalog, profile_path)
    data = load_json(path)
    if data.get("schema_version") != 2 or data.get("profile") != profile["profile"]:
        raise ValueError("Unsupported framework declarations")
    providers = {entry["provider"] for entry in data["apis"].values()}
    if data["provider_sha256"] != {provider: profile["providers"].get(provider) for provider in providers}:
        raise ValueError("Declaration evidence differs from selected provider builds")
    for name, entry in data["apis"].items():
        provider = entry["provider"]
        if (provider not in records or
                name not in {s["name"] for s in records[provider]["exports"]} or
                entry.get("availability") not in {"caller-supported", "layout-partial"} or
                not entry.get("evidence") or entry.get("notes") not in data["notes"]):
            raise ValueError("Invalid declaration evidence: " + name)
        header = Path(entry["header"])
        if header.is_absolute() or ".." in header.parts or not (API / "include" / header).is_file():
            raise ValueError("Invalid declaration header: " + name)
        for reference in entry["evidence"]:
            relative = Path(reference.split(":", 1)[0])
            if relative.is_absolute() or ".." in relative.parts or not (ROOT / relative).is_file():
                raise ValueError("Missing declaration evidence: " + reference)
    baseline = data["accepted_hmi_imports"]
    if set(baseline) != set(HMI_PROVIDERS):
        raise ValueError("Invalid HMI existing-usage baseline")
    for provider, names in baseline.items():
        if (not isinstance(names, list) or len(names) != len(set(names)) or
                any(name not in data["apis"] or data["apis"][name]["provider"] != provider
                    for name in names)):
            raise ValueError("HMI baseline lacks declaration evidence: " + provider)
    return data


def search(catalog, term, provider=None, declarations_path=DECLARATIONS, profile_path=PROFILE):
    profile, records = catalog_records(catalog, profile_path)
    if provider and provider not in records:
        raise ValueError("Provider is not selected in profile: " + provider)
    reviewed = declarations(catalog, profile_path, declarations_path)["apis"]
    matches = []
    for name, shard in records.items():
        if provider and name != provider:
            continue
        for symbol in shard["exports"]:
            if any(term.lower() in text.lower() for text in
                   (symbol["name"], symbol.get("demangled", ""))):
                matches.append({"provider": name, "sha256": shard["sha256"], **symbol,
                                **({"declaration": reviewed[symbol["name"]]}
                                   if symbol["name"] in reviewed else {})})
    return profile, matches


def review_plugin(path):
    # Deferred: the ELF comparison module imports the build entry points.
    from compare_qnx_abi import inspect_elf

    data = declarations()
    profile, records = catalog_records()
    contract = load_json(ROOT / "toolchain/hmi-stubs/contract.json")
    imported = {s["name"] for s in inspect_elf(path)["imports"] if s["binding"] == "GLOBAL"}
    usage, unreviewed = {}, {}
    available = {provider: {s["name"] for s in records[provider]["exports"]}
                 for provider in HMI_PROVIDERS}
    framework_names = set().union(*available.values())
    unknown = {name for name in imported
               if name.startswith(("_ZN3bmw", "_ZNK3bmw")) and name not in framework_names}
    if unknown:
        raise ValueError("HMI imports unavailable framework APIs: " + ", ".join(sorted(unknown)))
    expected = set().union(*(set(contract["stubs"][provider]) for provider in HMI_PROVIDERS))
    if (imported & framework_names) - expected:
        raise ValueError("HMI framework imports differ from consumer contract")
    for provider in HMI_PROVIDERS:
        names = imported & set(contract["stubs"][provider])
        if names != set(contract["stubs"][provider]) or not names <= available[provider]:
            raise ValueError("HMI framework imports differ from consumer contract: " + provider)
        usage[provider] = sorted(names)
        unreviewed[provider] = sorted(names - set(data["accepted_hmi_imports"][provider]))
    return {"profile": profile["profile"], "profile_sha256": digest(PROFILE),
            "declarations_sha256": digest(DECLARATIONS), "imports": usage, "unreviewed": unreviewed}


def relative_files(source):
    source = Path(source).resolve()
    if not source.is_dir():
        raise ValueError("Capture directory does not exist: " + str(source))
    files = []
    for path in sorted(source.rglob("*")):
        if path.is_symlink():
            raise ValueError("Capture input must not contain symlinks: " + str(path))
        if path.is_file():
            files.append(path)
    if not files:
        raise ValueError("Capture directory is empty")
    return files


def refresh(source, catalog=CATALOG, profile_path=PROFILE, check=False):
    from compare_qnx_abi import parse_readelf

    profile = profile_record(profile_path)
    wanted = set(profile["providers"].values())
    captured = {}
    for path in relative_files(source):
        sha256 = digest(path)
        if sha256 in wanted:
            captured.setdefault(sha256, path)
    if set(captured) != wanted:
        raise ValueError("Capture lacks selected provider hashes")
    shards, providers = {}, {}
    for provider, sha256 in profile["providers"].items():
        result = subprocess.run(
            ["readelf", "-W", "-h", "-l", "-d", "--dyn-syms", str(captured[sha256])],
            check=True, capture_output=True, text=True)
        if result.stderr.strip():
            raise ValueError("readelf reported: " + result.stderr.strip())
        elf = parse_readelf(result.stdout)
        if (elf["class"] != "ELF32" or elf["machine"] != "Intel 80386" or
                elf["data"] != "2's complement, little endian"):
            raise ValueError("Capture provider is not original-NBT x86: " + provider)
        exports = elf["exports"]
        decoded = subprocess.run(["c++filt"], input="\n".join(s["name"] for s in exports) + "\n",
                                 check=True, capture_output=True, text=True).stdout.splitlines()
        if len(decoded) != len(exports):
            raise ValueError("c++filt returned an unexpected number of names")
        for symbol, display in zip(exports, decoded):
            if display != symbol["name"]:
                symbol["demangled"] = display
        filename = shard_name(provider, sha256)
        providers[provider] = {"sha256": sha256, "shard": filename}
        shards[filename] = {"schema_version": 2, "profile": profile["profile"],
                            "provider": provider, "sha256": sha256,
                            "elf": {key: elf[key] for key in
                                    ("class", "data", "machine", "soname", "needed")},
                            "exports": exports}
    index = {"schema_version": 2, "profile": profile["profile"],
             "scope": "selected-providers", "providers": providers}
    output = Path(catalog)
    expected = {"index.json": index, **{"symbols/" + name: shard for name, shard in shards.items()}}
    if check:
        for name, value in expected.items():
            if load_json(output / name) != value:
                raise ValueError("Catalog differs from capture: " + name)
        catalog_records(output, profile_path)
        return
    if output.exists():
        if output.is_symlink() or set(p.name for p in output.iterdir()) - {"index.json", "symbols"}:
            raise ValueError("Refusing to overwrite unexpected catalog contents")
        symbols = output / "symbols"
        if symbols.is_symlink() or (output / "index.json").is_symlink():
            raise ValueError("Refusing to overwrite catalog symlinks")
        if symbols.exists():
            for path in symbols.iterdir():
                if path.is_symlink() or not path.is_file() or path.suffix != ".json":
                    raise ValueError("Refusing to overwrite non-generated catalog contents")
            for path in symbols.iterdir():
                path.unlink()
    (output / "symbols").mkdir(parents=True, exist_ok=True)
    for name, value in expected.items():
        (output / name).write_text(json.dumps(value, indent=2, sort_keys=True) + "\n")
    catalog_records(output, profile_path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--catalog", type=Path, default=CATALOG)
    parser.add_argument("--profile", type=Path, default=PROFILE)
    commands = parser.add_subparsers(dest="command", required=True)
    query = commands.add_parser("query", help="find raw or demangled exports")
    query.add_argument("term", nargs="?", default="")
    query.add_argument("--provider")
    query.add_argument("--list-providers", action="store_true")
    stubs = commands.add_parser("stubs", help="generate compile/link-only C sources")
    stubs.add_argument("--output", type=Path, required=True)
    stubs.add_argument("--provider", action="append")
    capture = commands.add_parser("refresh", help="maintainer-only refresh from selected capture hashes")
    capture.add_argument("--source", type=Path, required=True)
    capture.add_argument("--check", action="store_true")
    commands.add_parser("check", help="validate committed metadata and declaration evidence offline")
    args = parser.parse_args()
    try:
        if args.command == "refresh":
            refresh(args.source, args.catalog, args.profile, args.check)
        else:
            profile, records = catalog_records(args.catalog, args.profile)
            if args.command == "check":
                declarations(args.catalog, args.profile)
                print("Framework catalog and declarations match %d selected providers." % len(records))
            elif args.command == "query":
                if args.list_providers:
                    print("\n".join(sorted(records)))
                else:
                    _, matches = search(args.catalog, args.term, args.provider, profile_path=args.profile)
                    for match in matches:
                        print(json.dumps(match, sort_keys=True))
                    return 0 if matches else 1
            else:
                args.output.mkdir(parents=True, exist_ok=True)
                for provider in args.provider or list(HMI_PROVIDERS):
                    source, _ = generate_provider(args.catalog, profile, provider)
                    (args.output / (provider + ".c")).write_bytes(source)
        return 0
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError) as error:
        print("Framework API failed:", error, file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
