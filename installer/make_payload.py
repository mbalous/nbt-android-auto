"""Collect build outputs into installer/payload (+ manifest.json with provenance and SHA-256 per file).
Usage: python installer/make_payload.py [version] --built build/qnx-build-<time> [--pem-dir <folder>]
The payload contains binaries and the head-unit TLS identity; it is not committed (see .gitignore) but bundled into the
release builds. Rebuild libNbtAndroidAuto.so in the QNX VM after any change to src/idrive/aa_entry_plugin.cpp first.
--built takes the programs and plugin files from a scripts/build_all.py run instead of the developer's build folders,
plus nbt_reset ("Restart system" on the Android Auto page);
the PEM files (public NBT-AAD head-unit identity) then come from --pem-dir (default: rt/ of an existing payload,
e.g. unpacked from a release ZIP).
"""
import argparse
import hashlib
import json
import shutil
import sys
import time
from pathlib import Path

from nbt_aa_installer import InstallError, PAYLOAD_FILES, validate_provenance

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / 'scripts'))
from framework_api import review_plugin  # noqa: E402
OUT = REPO / 'installer' / 'payload'


def built_files(built, pem_dir):
    """Resolve payload sources from a scripts/build_all.py output folder."""
    programs, resources = built / 'programs', built / 'plugin-resources'
    result = []
    for name, target, mode in PAYLOAD_FILES:
        leaf = Path(name).name
        if leaf.endswith('.pem'):
            source = pem_dir / leaf
        elif name.startswith('plugin/') and leaf != 'libNbtAndroidAuto.so':
            source = resources / leaf
        elif leaf in ('boot.sh', 'restart.sh', 'incident.sh'):
            source = REPO / 'scripts' / ('nbt-aa-' + leaf)
        elif leaf == 'mfl-default.map':
            source = REPO / 'config' / leaf
        else:
            source = programs / leaf
        result.append((source, name, target, mode))
    return result


def latest_build(build_root=None):
    """Return the newest build/qnx-build-* folder containing programs/."""
    root = build_root or (REPO / 'build')
    candidates = sorted(p for p in root.glob('qnx-build-*') if (p / 'programs').is_dir())
    if not candidates:
        raise SystemExit('No build/qnx-build-* folder with programs/ found; pass --built <folder>')
    return candidates[-1]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('version', nargs='?', default=time.strftime('%Y.%m.%d'))
    parser.add_argument('--built', type=Path,
                        help='output folder of scripts/build_all.py (default: newest build/qnx-build-*)')
    parser.add_argument('--pem-dir', type=Path, default=OUT / 'rt', help='folder with cert.pem, key.pem, ca.pem')
    parser.add_argument('--allow-experimental-framework-api', action='store_true',
                        help='package new or unreviewed HMI framework imports for explicit experimental installation')
    args = parser.parse_args()
    version = args.version
    built = args.built.resolve() if args.built else latest_build().resolve()
    files = built_files(built, args.pem_dir.resolve())
    try:
        provenance = json.loads((built / 'build-provenance.json').read_text(encoding='utf-8'))
        data_by_name = {name: source.read_bytes() for source, name, _, _ in files}
        validate_provenance(provenance, data_by_name['plugin/libNbtAndroidAuto.so'])
        if provenance['api_review'] != review_plugin(built / 'programs/libNbtAndroidAuto.so'):
            raise InstallError('HMI API review does not match current inputs and plugin')
        if any(provenance['api_review']['unreviewed'].values()) and not args.allow_experimental_framework_api:
            raise InstallError('Unreviewed HMI APIs require --allow-experimental-framework-api')
    except (OSError, ValueError, InstallError) as exc:
        raise SystemExit('Cannot package build: %s' % exc) from exc
    if OUT.exists():
        shutil.rmtree(OUT)
    entries = []
    for source, name, target, mode in files:
        data = data_by_name[name]
        if name.endswith('.sh'):
            data = data.replace(b'\r\n', b'\n')     # the car's shell does not accept CR
        destination = OUT / name
        destination.parent.mkdir(parents=True, exist_ok=True)
        destination.write_bytes(data)
        entries.append({'source': name, 'target': target, 'mode': mode, 'size': len(data),
                        'sha256': hashlib.sha256(data).hexdigest()})
        print('%-42s %8d' % (name, len(data)))
    (OUT / 'manifest.json').write_text(json.dumps({'version': version, 'files': entries,
                                                  'build_provenance': provenance}, indent=2), encoding='utf-8')
    print('payload', version, '->', OUT)


if __name__ == '__main__':
    main()
