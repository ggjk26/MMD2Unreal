"""Host-independent tests of the binary packaging contract (not UE compilation)."""
import importlib.util
import json
import re
from pathlib import Path
import tempfile
import subprocess
import unittest
from unittest.mock import patch
import zipfile

SCRIPT = Path(__file__).resolve().parents[1] / "build_ue59_plugin.py"
spec = importlib.util.spec_from_file_location("build_ue59_plugin", SCRIPT)
build = importlib.util.module_from_spec(spec)
spec.loader.exec_module(build)
spec = importlib.util.spec_from_file_location("audit_ue59", SCRIPT.with_name("audit_ue59.py"))
audit = importlib.util.module_from_spec(spec)
spec.loader.exec_module(audit)


class PackageTests(unittest.TestCase):
    def test_repository_contract(self):
        root = build.ROOT
        descriptor = build.read_json(root / "MMD2Unreal.uplugin")
        self.assertTrue(descriptor["EngineVersion"].startswith("5.9."))
        self.assertEqual({m["Name"]: m["Type"] for m in descriptor["Modules"]},
                         {"MMD2UnrealCore": "Runtime", "MMD2UnrealEditor": "Editor"})
        self.assertIn("Win64", descriptor["SupportedTargetPlatforms"])
        self.assertTrue(any(p["Name"] == "KawaiiPhysics" and p["Enabled"]
                            and not p.get("Optional", False) for p in descriptor["Plugins"]))
        if (root / ".git").exists():
            self.assertEqual(subprocess.check_output(
                ["git", "-C", str(root), "ls-files", "Binaries/Win64"], text=True).strip(), "",
                "Do not track obsolete engine binaries on the port branch.")
        with tempfile.TemporaryDirectory() as tmp:
            staged = Path(tmp) / "MMD2Unreal"
            build.stage_source(staged)
            self.assertTrue((staged / "Content/Manny/SKM_Manny_Simple.uasset").is_file())
            self.assertTrue((staged / "Source/MMD2UnrealCore/MMD2UnrealCore.Build.cs").is_file())
            self.assertTrue((staged / "Source/MMD2UnrealEditor/MMD2UnrealEditor.Build.cs").is_file())
            self.assertFalse((staged / "Binaries").exists())
            self.assertFalse((staged / ".git").exists())

    def test_staging_excludes_binaries_even_if_present_locally(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "checkout"
            root.mkdir()
            (root / "Docs").mkdir()
            (root / "Docs/UE5.9-Port.md").write_text("docs")
            (root / "MMD2Unreal.uplugin").write_text("{}")
            (root / "LICENSE").write_text("test")
            (root / "Binaries/Win64").mkdir(parents=True)
            (root / "Binaries/Win64/old.dll").write_bytes(b"old")
            with patch.object(build, "ROOT", root):
                build.stage_source(Path(tmp) / "staged")
            self.assertFalse((Path(tmp) / "staged/Binaries").exists())

    def test_modules_reject_wrong_build_id_and_missing_dll(self):
        with tempfile.TemporaryDirectory() as tmp:
            plugin = Path(tmp) / "TestPlugin"
            binary = plugin / "Binaries/Win64"
            binary.mkdir(parents=True)
            manifest = {"BuildId": "ue59", "Modules": {"Core": "UnrealEditor-Core.dll"}}
            build.write_json(binary / "UnrealEditor.modules", manifest)
            dll = binary / "UnrealEditor-Core.dll"
            dll.write_bytes(b"fixture")
            build.validate_modules(plugin, ("Core",), "ue59")
            with self.assertRaisesRegex(RuntimeError, "BuildId"):
                build.validate_modules(plugin, ("Core",), "ue58")
            dll.unlink()
            with self.assertRaisesRegex(RuntimeError, "missing/empty"):
                build.validate_modules(plugin, ("Core",), "ue59")
            with self.assertRaisesRegex(RuntimeError, "manifest entry"):
                build.validate_modules(plugin, ("Editor",), "ue59")

    def test_kawaii_binary_install_without_generated_headers(self):
        with tempfile.TemporaryDirectory() as tmp:
            plugin = Path(tmp) / "KawaiiPhysics"
            binary = plugin / "Binaries/Win64"
            binary.mkdir(parents=True)
            build.write_json(plugin / "KawaiiPhysics.uplugin", {"VersionName": build.KP_VERSION})
            modules = {name: f"UnrealEditor-{name}.dll" for name in build.KP_MODULES}
            for dll in modules.values():
                (binary / dll).write_bytes(b"fixture")
            build.write_json(binary / "UnrealEditor.modules", {"BuildId": "ue59", "Modules": modules})
            build.validate_kawaii(plugin, "ue59")
            self.assertFalse((plugin / "Source").exists())
            (binary / modules["KawaiiPhysicsEd"]).unlink()
            with self.assertRaisesRegex(RuntimeError, "missing/empty"):
                build.validate_kawaii(plugin, "ue59")

    def test_binary_plugin_has_no_kawaii_compile_time_dependency(self):
        editor = build.ROOT / "Source/MMD2UnrealEditor"
        for source in editor.rglob("*"):
            if source.suffix not in (".h", ".cpp"):
                continue
            with self.subTest(source=source.name):
                self.assertNotRegex(source.read_text(encoding="utf-8-sig"),
                                    r'(?m)^\s*#\s*include\s*[<"][^>"]*KawaiiPhysics[^>"]*[>"]')
        rules = (editor / "MMD2UnrealEditor.Build.cs").read_text(encoding="utf-8")
        self.assertNotRegex(rules, r'"KawaiiPhysics(?:Ed)?"')

    def test_ue59_inventory(self):
        count, rows = audit.inventory(build.ROOT / "Source")
        self.assertGreater(count, 0)
        self.assertEqual([r for r in rows if not r[-1]], [])
        self.assertCountEqual([r[2] for r in rows], [audit.OLD_LOD] + ["Get" + f for f in audit.FLAGS] * 2)

    def test_no_suffix_or_comment_bypass(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            persistence = root / audit.EDITOR / "Tests/MMDControlRigPersistenceTests.cpp"
            persistence.parent.mkdir(parents=True)
            persistence.write_text(f"Rig->Get{audit.FLAGS[0]}()\n = true; // UE59-READ-ONLY: invalid\n")
            (root / "other.inl").write_text(f"{audit.OLD_LOD} = 0;\n")
            # Deliberately invalid legacy syntax for the multiline detection test.
            (root / "other.Build.cs").write_text("FEditorDelegates \n :: OnAssetPostImport\n")
            count, rows = audit.inventory(root)
            self.assertEqual((count, len(rows)), (3, 3))
            self.assertFalse(any(row[-1] for row in rows))

    def test_public_exports_and_module_dependencies(self):
        source = build.ROOT / "Source"
        modules = {m["Name"] for m in build.read_json(build.ROOT / "MMD2Unreal.uplugin")["Modules"]}
        self.assertEqual({p.name.removesuffix(".Build.cs") for p in source.rglob("*.Build.cs")}, modules)
        for module in modules:
            directory = source / module
            rules = (directory / (module + ".Build.cs")).read_text()
            public, private = rules.split("PrivateDependencyModuleNames", 1) if "PrivateDependencyModuleNames" in rules else (rules, "")
            deps = re.findall(r'"(\w+)"', rules)
            self.assertEqual(len(deps), len(set(deps)), module)
            if module == "MMD2UnrealCore":
                self.assertIn('"IKRig"', public)
                self.assertNotIn('"UnrealEd"', rules)
            else:
                for dep in ("MMD2UnrealCore", "UnrealEd"):
                    self.assertIn(f'"{dep}"', public)
                for dep in ("PhysicsCore", "ControlRig", "ControlRigDeveloper", "IKRig", "IKRigEditor"):
                    self.assertIn(f'"{dep}"', private)
            for header in (directory / "Public").rglob("*.h"):
                code = header.read_text(encoding="utf-8-sig")
                for declaration in re.finditer(r"(?m)^U(?:STRUCT|CLASS)\(.*\)\s*", code):
                    self.assertRegex(code[declaration.end():], rf"^(?:class|struct)\s+{module.upper()}_API\s+", header)

    def test_all_retarget_settings_covered(self):
        source = build.ROOT / "Source"
        core = source / "MMD2UnrealCore"
        editor = source / "MMD2UnrealEditor/Private"
        headers = "\n".join(p.read_text(encoding="utf-8-sig") for p in (core / "Public").rglob("*.h"))
        implementation = "\n".join(p.read_text(encoding="utf-8-sig") for p in (core / "Private").rglob("*.cpp"))
        smoke = (editor / "Commandlets/MMDPluginSmokeCommandlet.cpp").read_text(encoding="utf-8-sig")
        tests = (editor / "Tests/MMDRetargetRuntimeSettingsTests.cpp").read_text(encoding="utf-8-sig")
        settings = re.findall(r"(\w+) : public FIKRetargetOpSettingsBase\b", headers)
        ops = re.findall(r"(\w+) : public FIKRetargetOpBase\b", headers)
        self.assertEqual(len(settings), 8)
        self.assertCountEqual(settings, re.findall(r"UPROPERTY\(\)\s*(\w+Settings) Settings;", headers))
        self.assertCountEqual(settings, re.findall(r"CheckMmdRetargetSettings<(\w+)>", smoke))
        self.assertCountEqual(ops, re.findall(r"CheckProfile\.operator\(\)<(\w+)>", tests))
        copies = re.findall(r"void (\w+)::CopySettingsAtRuntime\([^)]*\)\s*\{(.*?)\n\}", implementation, re.S)
        self.assertCountEqual(settings, [name for name, body in copies if "MMD::CopyRetargetRuntimeFlags(" in body])

    def test_source_archive_without_git(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(build, "ROOT", Path(tmp)), \
                patch.dict(build.os.environ, {}, clear=True), patch.object(build.subprocess, "check_output") as git:
            self.assertIsNone(build.source_revision())
            git.assert_not_called()
            build.os.environ["GITHUB_SHA"] = "ci-commit"
            self.assertEqual(build.source_revision(), "ci-commit")
            (Path(tmp) / ".git").mkdir()
            del build.os.environ["GITHUB_SHA"]
            git.side_effect = FileNotFoundError
            self.assertIsNone(build.source_revision())

    def test_engine_root_priority(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(Path, "home", return_value=Path(tmp)), \
                patch.dict(build.os.environ, {"UE59_ROOT": "", "ProgramFiles": str(Path(tmp) / "standard")}):
            personal = Path(tmp) / "Epic Games/UE_5.9"
            standard = Path(tmp) / "standard/Epic Games/UE_5.9"
            for root in (personal, standard):
                version = root / "Engine/Build/Build.version"
                version.parent.mkdir(parents=True)
                version.touch()
                self.assertEqual(build.default_engine_root(), root)
            build.os.environ["UE59_ROOT"] = str(Path(tmp) / "custom")
            self.assertEqual(build.default_engine_root(), Path(tmp) / "custom")

    def test_engine_version_guard(self):
        with tempfile.TemporaryDirectory() as tmp:
            engine = Path(tmp)
            version = engine / "Engine/Build/Build.version"
            modules = engine / "Engine/Binaries/Win64/UnrealEditor.modules"
            version.parent.mkdir(parents=True)
            modules.parent.mkdir(parents=True)
            build.write_json(version, {"MajorVersion": 5, "MinorVersion": 9, "PatchVersion": 1})
            build.write_json(modules, {"BuildId": "example"})
            self.assertEqual(build.engine_info(engine), ("5.9.1", "example"))
            build.write_json(version, {"MajorVersion": 5, "MinorVersion": 8, "PatchVersion": 1})
            with self.assertRaisesRegex(RuntimeError, "UE 5.9"):
                build.engine_info(engine)

    def test_archive_traversal_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            archive = root / "malformed.zip"
            with zipfile.ZipFile(archive, "w") as z:
                z.writestr("../escape.dll", "bad")
            with self.assertRaisesRegex(RuntimeError, "Unsafe archive"):
                build.safe_extract(archive, root / "destination")

    def test_smoke_requires_success_marker_and_no_source_project(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            package = root / "BuiltPlugin"
            package.mkdir()
            logs = root / "logs"
            logs.mkdir()

            def fake_editor(args, path):
                project = Path(args[1])
                self.assertFalse((project.parent / "Source").exists())
                self.assertNotIn("Modules", build.read_json(project))
                self.assertTrue((project.parent / "Plugins/MMD2Unreal").is_dir())
                path.write_text("Exited without the smoke marker", encoding="utf-8")

            with patch.object(build, "run_logged", side_effect=fake_editor):
                with self.assertRaisesRegex(RuntimeError, "success marker"):
                    build.smoke_project(Path("UnrealEditor-Cmd.exe"), package, root, logs, "5.9.0")


if __name__ == "__main__":
    unittest.main()
