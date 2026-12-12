"""Binary-free catalog, ABI declaration, link-stub, and HMI review tests."""
import copy
import json
from pathlib import Path
import resource
import signal
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

import framework_api as api


class FrameworkApiTests(unittest.TestCase):
    def test_selected_catalog_and_declarations_are_consistent(self):
        profile, records = api.catalog_records()
        reviewed = api.declarations()
        self.assertEqual(len(records), 7)
        for provider, record in records.items():
            filename = api.shard_name(provider, profile["providers"][provider])
            self.assertTrue((api.CATALOG / "symbols" / filename).is_file())
            self.assertNotIn("imports", record)
            self.assertNotIn("relocations", record["elf"])
        self.assertIn("_ZN3bmw11BasicStringIcED1Ev", reviewed["apis"])

    def test_unused_api_remains_discoverable_but_not_callable_or_accepted(self):
        _, matches = api.search(api.CATALOG, "PluginApp::start()", "libAppFramework.A.so")
        self.assertEqual(len(matches), 1)
        self.assertEqual(matches[0]["name"], "_ZN3bmw9PluginApp5startEv")
        self.assertNotIn("declaration", matches[0])
        self.assertNotIn("bool start()", (api.API / "include/bmw/hmi.hpp").read_text())
        self.assertNotIn(matches[0]["name"],
                         api.declarations()["accepted_hmi_imports"]["libAppFramework.A.so"])
        with self.assertRaisesRegex(ValueError, "not selected"):
            api.search(api.CATALOG, "", "absent.so")

    def test_catalog_rejects_identity_path_and_shard_drift(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "symbols").mkdir()
            index = api.load_json(api.CATALOG / "index.json")
            provider = "libAppFramework.A.so"
            for entry in index["providers"].values():
                (root / "symbols" / entry["shard"]).write_bytes(
                    (api.CATALOG / "symbols" / entry["shard"]).read_bytes())
            path = root / "index.json"
            path.write_text(json.dumps(index))
            api.catalog_records(root)
            for field, value in (("shard", "../outside.json"), ("sha256", "0" * 64)):
                altered = copy.deepcopy(index)
                altered["providers"][provider][field] = value
                path.write_text(json.dumps(altered))
                with self.subTest(field=field), self.assertRaises(ValueError):
                    api.catalog_records(root)
            path.write_text(json.dumps(index))
            shard_path = root / "symbols" / index["providers"][provider]["shard"]
            original = shard_path.read_text()
            altered = json.loads(original)
            altered["sha256"] = "0" * 64
            shard_path.write_text(json.dumps(altered))
            with self.assertRaisesRegex(ValueError, "identity"):
                api.catalog_records(root)
            shard_path.write_text(original)
            (root / "symbols/extra.json").write_text("{}")
            with self.assertRaisesRegex(ValueError, "unselected"):
                api.catalog_records(root)

    def test_declarations_require_real_evidence_and_selected_exports(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "declarations.json"
            original = api.load_json(api.DECLARATIONS)
            name = next(iter(original["apis"]))
            for changes in ({"evidence": []}, {"provider": "missing.so"},
                            {"header": "../outside.h"}, {"notes": "missing"},
                            {"evidence": ["missing-source.cpp:caller"]}):
                altered = copy.deepcopy(original)
                altered["apis"][name].update(changes)
                path.write_text(json.dumps(altered))
                with self.subTest(changes=changes), self.assertRaises(ValueError):
                    api.declarations(path=path)
            altered = copy.deepcopy(original)
            altered["provider_sha256"]["libAppFramework.A.so"] = "0" * 64
            path.write_text(json.dumps(altered))
            with self.assertRaisesRegex(ValueError, "provider builds"):
                api.declarations(path=path)

    def test_generated_libraries_link_and_functions_trap(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            profile = api.profile_record()
            source, records = api.generate_provider(api.CATALOG, profile, "liba2i_client.so")
            self.assertIn(("A2I_Client_Open", "func", 0), records)
            c = root / "stub.c"
            c.write_bytes(source)
            stub = root / "liba2i_client.so"
            subprocess.run(["cc", "-shared", "-fPIC", "-nostdlib", str(c), "-o", str(stub)],
                           check=True, capture_output=True)
            caller = root / "caller.c"
            caller.write_text('#include "nbt/a2i_client.h"\n'
                              'int main(void) { void *h = 0; return A2I_Client_Open(&h, 0); }\n')
            executable = root / "caller"
            subprocess.run(["cc", "-I", str(api.API / "include"), str(caller), str(stub),
                            "-o", str(executable)], check=True, capture_output=True)
            result = subprocess.run(
                [str(executable)], capture_output=True,
                preexec_fn=lambda: resource.setrlimit(resource.RLIMIT_CORE, (0, 0)))
            self.assertEqual(result.returncode, -signal.SIGILL)
            symbols = subprocess.run(["readelf", "-W", "-d", str(stub)],
                                     check=True, capture_output=True, text=True).stdout
            self.assertNotIn("(NEEDED)", symbols)
            probe = '#include "bmw/hmi.hpp"\nvoid post(bmw::PluginApp& a, bmw::Runnable* r) { a.post(r, 1); }\n'
            subprocess.run(["c++", "-std=gnu++0x", "-I", str(api.API / "include"),
                            "-x", "c++", "-fsyntax-only", "-"], input=probe,
                           text=True, check=True, capture_output=True)

    def test_all_selected_providers_generate_linkable_functions_and_objects(self):
        from compare_qnx_abi import inspect_elf

        with tempfile.TemporaryDirectory() as directory:
            profile = api.profile_record()
            for provider in profile["providers"]:
                with self.subTest(provider=provider):
                    source, records = api.generate_provider(api.CATALOG, profile, provider)
                    output = Path(directory) / provider
                    subprocess.run(["cc", "-shared", "-fPIC", "-nostdlib", "-x", "c", "-",
                                    "-Wl,-soname," + provider, "-o", str(output)],
                                   input=source, check=True, capture_output=True)
                    elf = inspect_elf(output)
                    exports = {symbol["name"]: symbol for symbol in elf["exports"]}
                    self.assertFalse(elf["imports"])
                    self.assertFalse(elf["needed"])
                    for name, kind, size in records:
                        self.assertEqual(exports[name]["type"], "FUNC" if kind == "func" else "OBJECT")
                        if kind == "object":
                            self.assertEqual(exports[name]["size"], size)

    def test_review_uses_actual_imports_and_independent_baseline(self):
        contract = api.load_json(api.ROOT / "toolchain/hmi-stubs/contract.json")
        baseline = api.declarations()["accepted_hmi_imports"]
        expected_unreviewed = {p: sorted(set(contract["stubs"][p]) - set(baseline[p]))
                               for p in api.HMI_PROVIDERS}
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            def plugin(extra=None):
                symbols = [name for provider in api.HMI_PROVIDERS
                           for name in contract["stubs"][provider]]
                if extra:
                    symbols.append(extra)
                source = "".join("extern void %s(void);\n" % name for name in symbols)
                source += "void probe(void) {" + "".join(name + "();" for name in symbols) + "}\n"
                output = root / "plugin.so"
                subprocess.run(["cc", "-shared", "-fPIC", "-nostdlib", "-x", "c", "-", "-o", str(output)],
                               input=source, text=True, check=True, capture_output=True)
                return output
            reviewed = api.review_plugin(plugin())
            self.assertEqual(reviewed["unreviewed"], expected_unreviewed)
            provider = "libAppFramework.A.so"
            teardown = {
                "_ZN3bmw9PluginApp36cdsRemovePropertyChangedEventHandlerERNS_11BasicStringIcEE",
                "_ZN3bmw9PluginApp4stopEv",
            }
            self.assertLessEqual(teardown, set(reviewed["imports"][provider]))
            self.assertTrue(teardown.isdisjoint(reviewed["unreviewed"][provider]))
            checkbox = {
                "_ZN3bmw9PluginApp10addHandlerEjRKNS_8DelegateIbRKNS_6ParcelEvvvEE",
                "_ZN3bmw9PluginApp11updateModelEjb",
            }
            self.assertLessEqual(checkbox, set(reviewed["imports"][provider]))
            self.assertTrue(checkbox.isdisjoint(reviewed["unreviewed"][provider]))
            extra = "_ZN3bmw9PluginApp5startEv"
            output = plugin(extra)
            with self.assertRaisesRegex(ValueError, "consumer contract"):
                api.review_plugin(output)
            modified = copy.deepcopy(contract)
            modified["stubs"]["libAppFramework.A.so"].append(extra)
            load = api.load_json
            with mock.patch.object(api, "load_json", side_effect=lambda path:
                                   modified if Path(path).name == "contract.json" else load(path)):
                reviewed = api.review_plugin(output)
            self.assertEqual(reviewed["unreviewed"]["libAppFramework.A.so"],
                             sorted(expected_unreviewed["libAppFramework.A.so"] + [extra]))
            self.assertIn(extra, reviewed["imports"]["libAppFramework.A.so"])

    def test_capture_refresh_is_deterministic_and_rejects_symlinks(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "capture"
            source.mkdir()
            library = source / "libfixture.so"
            subprocess.run(["cc", "-m32", "-shared", "-fPIC", "-nostdlib", "-x", "c", "-",
                            "-Wl,-soname,libfixture.so", "-o", str(library)],
                           input="void fixture(void) {}\n", text=True, check=True, capture_output=True)
            profile = root / "profile.json"
            profile.write_text(json.dumps({"schema_version": 2, "profile": "fixture",
                                           "providers": {"libfixture.so": api.digest(library)}}))
            catalog = root / "catalog"
            api.refresh(source, catalog, profile)
            api.refresh(source, catalog, profile, check=True)
            symbols = catalog / "symbols"
            moved = root / "original-symbols"
            symbols.rename(moved)
            symbols.symlink_to(moved, target_is_directory=True)
            with self.assertRaisesRegex(ValueError, "symlinks"):
                api.refresh(source, catalog, profile)
            self.assertTrue(list(moved.iterdir()))
            symbols.unlink()
            moved.rename(symbols)
            (source / "link").symlink_to(library)
            with self.assertRaisesRegex(ValueError, "symlinks"):
                api.refresh(source, catalog, profile)

    def test_cli_has_one_entry_point_for_query_and_check(self):
        for arguments in (["check"], ["query", "--list-providers"],
                          ["query", "A2I_Client_Open", "--provider", "liba2i_client.so"]):
            subprocess.run([sys.executable, str(Path(api.__file__)), *arguments],
                           check=True, capture_output=True)


if __name__ == "__main__":
    unittest.main()
