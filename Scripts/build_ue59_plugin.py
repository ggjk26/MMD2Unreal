"""Build a UE 5.9 Win64 installed project plugin; no C++ project is shipped."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import urllib.request
import zipfile
from contextlib import contextmanager

ROOT = Path(__file__).resolve().parents[1]
KP_VERSION = "1.22.1"
KP_URL = ("https://github.com/pafuhana1213/KawaiiPhysics/releases/download/"
          "20261213-v1.22.1/KawaiiPhysics_5.9_1.22.1.zip")
KP_SHA256 = "94d686831f575c533c2c8df7fda97d016c1da6bee67ab8cfa5329529b3d12df8"
SMOKE_MARKER = "MMD2UNREAL_BINARY_SMOKE_OK"
MMD_MODULES = ("MMD2UnrealCore", "MMD2UnrealEditor")
KP_MODULES = ("KawaiiPhysics", "KawaiiPhysicsEd", "KawaiiPhysicsSequencer")


def read_json(path: Path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def write_json(path: Path, data):
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def engine_info(engine: Path):
    info = read_json(engine / "Engine/Build/Build.version")
    require((info["MajorVersion"], info["MinorVersion"]) == (5, 9),
            "This branch must be built with UE 5.9, not UE 5.8 or another engine.")
    version = ".".join(str(info[key]) for key in ("MajorVersion", "MinorVersion", "PatchVersion"))
    build_id = read_json(engine / "Engine/Binaries/Win64/UnrealEditor.modules")["BuildId"]
    require(bool(build_id), "Engine editor module manifest has no BuildId.")
    return version, build_id


def validate_modules(plugin: Path, expected: tuple[str, ...], build_id: str):
    binary = plugin / "Binaries/Win64"
    manifest = read_json(binary / "UnrealEditor.modules")
    require(manifest.get("BuildId") == build_id,
            f"{plugin.name}: module BuildId {manifest.get('BuildId')} != engine {build_id}. "
            "Rebuild for this exact installed engine; never patch the manifest.")
    for module in expected:
        name = manifest.get("Modules", {}).get(module)
        require(isinstance(name, str) and Path(name).name == name and name.lower().endswith(".dll"),
                f"{plugin.name}: missing/invalid editor manifest entry for {module}")
        dll = binary / name
        require(dll.is_file() and dll.stat().st_size > 0,
                f"{plugin.name}: missing/empty module binary {dll}")


def stage_source(destination: Path):
    destination.mkdir()
    for name in ("Source", "Content", "Config", "Resources", "ThirdPartyNotices"):
        src = ROOT / name
        if src.is_dir():
            shutil.copytree(src, destination / name)
    for name in ("MMD2Unreal.uplugin", "LICENSE"):
        shutil.copy2(ROOT / name, destination / name)
    (destination / "Docs").mkdir()
    shutil.copy2(ROOT / "Docs/UE5.9-Port.md", destination / "Docs/UE5.9-Port.md")
    # Do not copy tracked 5.8 binaries, generated object files or .git.


def locate_kawaii(engine: Path):
    matches = list((engine / "Engine/Plugins").rglob("KawaiiPhysics.uplugin"))
    require(len(matches) <= 1, "Multiple engine KawaiiPhysics installations; keep exactly one.")
    return matches[0].parent if matches else None


def validate_kawaii(plugin: Path, build_id: str):
    info = read_json(plugin / "KawaiiPhysics.uplugin")
    require(info.get("VersionName") == KP_VERSION,
            f"KawaiiPhysics {KP_VERSION} required for this build; found {info.get('VersionName')}.")
    validate_modules(plugin, KP_MODULES, build_id)


def safe_extract(archive: Path, dest: Path):
    with zipfile.ZipFile(archive) as z:
        for member in z.infolist():
            # Reject ambiguous Windows paths and archives escaping the staging root.
            name = member.filename.replace("\\", "/")
            parts = Path(name).parts
            require(not name.startswith("/") and ":" not in name and ".." not in parts,
                    f"Unsafe archive member: {member.filename}")
            require((member.external_attr >> 16) & 0o170000 != 0o120000,
                    f"Symbolic link in dependency archive: {member.filename}")
        z.extractall(dest)


@contextmanager
def kawaii_dependency(engine: Path, scratch: Path, build_id: str, bootstrap: bool):
    existing = locate_kawaii(engine)
    if existing is not None:
        validate_kawaii(existing, build_id)
        yield existing
        return
    require(bootstrap, f"KawaiiPhysics {KP_VERSION} not found under Engine/Plugins; "
            "install the official 5.9 binary or pass --bootstrap-kawaii.")
    archive = scratch / "KawaiiPhysics.zip"
    print(f"Downloading pinned KawaiiPhysics {KP_VERSION}...", flush=True)
    with urllib.request.urlopen(KP_URL, timeout=120) as response, archive.open("wb") as out:
        shutil.copyfileobj(response, out)
    with archive.open("rb") as f:
        digest = hashlib.file_digest(f, "sha256").hexdigest()
    require(digest == KP_SHA256, f"KawaiiPhysics archive SHA-256 mismatch: {digest}")
    unpacked = scratch / "kawaii"
    unpacked.mkdir()
    safe_extract(archive, unpacked)
    found = list(unpacked.rglob("KawaiiPhysics.uplugin"))
    require(len(found) == 1, "Expected exactly one KawaiiPhysics.uplugin in the official ZIP.")
    validate_kawaii(found[0].parent, build_id)

    # BuildPlugin creates its own host, so a project-local dependency would
    # not be discovered. Temporarily install only on an explicitly opted-in,
    # dedicated build machine. Never overwrite an existing plugin.
    target = engine / "Engine/Plugins/Marketplace/KawaiiPhysics"
    require(not target.exists(), f"Refusing to overwrite {target}")
    target.parent.mkdir(parents=True, exist_ok=True)
    # mkdir atomically claims the path; only our own addition is cleaned up.
    target.mkdir()
    try:
        shutil.copytree(found[0].parent, target, dirs_exist_ok=True)
        yield target
    finally:
        shutil.rmtree(target)


def run_logged(args, log_path: Path):
    print("Running:", subprocess.list2cmdline([str(arg) for arg in args]), flush=True)
    with log_path.open("w", encoding="utf-8") as log:
        with subprocess.Popen([str(arg) for arg in args], stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True,
                              encoding="utf-8", errors="replace") as process:
            for line in process.stdout:
                print(line, end="", flush=True)
                log.write(line)
            result = process.wait()
    require(result == 0, f"Command failed ({result}). See {log_path}")


def validate_mmd(plugin: Path, build_id: str):
    validate_modules(plugin, MMD_MODULES, build_id)
    for name in (
        "MMD2Unreal.uplugin",
        "Source/MMD2UnrealCore/MMD2UnrealCore.Build.cs",
        "Source/MMD2UnrealEditor/MMD2UnrealEditor.Build.cs",
        "Content/Manny/SKM_Manny_Simple.uasset",
        "Content/Manny/IK_SKM_Manny_Simple.uasset",
        "Content/Materials/MF_MMD_RedialC.uasset",
    ):
        require((plugin / name).is_file(), f"Packaged plugin is missing {name}")


def smoke_project(editor: Path, package: Path, scratch: Path, logs: Path, version: str):
    project = scratch / "BlueprintSmoke"
    plugins = project / "Plugins"
    plugins.mkdir(parents=True)
    shutil.copytree(package, plugins / "MMD2Unreal")
    (project / "Content").mkdir()
    project_file = project / "BlueprintSmoke.uproject"
    write_json(project_file, {
        "FileVersion": 3, "EngineAssociation": ".".join(version.split(".")[:2]),
        "Category": "", "Description": "Disposable content-only plugin load test",
        "Plugins": [{"Name": "MMD2Unreal", "Enabled": True},
                    {"Name": "KawaiiPhysics", "Enabled": True}],
    })
    require(not (project / "Source").exists(), "Smoke project must not have a Source directory.")
    log = logs / "blueprint-smoke.log"
    run_logged([editor, project_file, "-run=MMDPluginSmoke", "-unattended", "-nop4",
                "-nosplash", "-nullrhi", "-nosound", "-stdout", "-UTF8Output", "-FullStdOutLogOutput"], log)
    require(SMOKE_MARKER in log.read_text(encoding="utf-8"),
            "Editor exited without the plugin smoke-test success marker.")


def source_revision():
    # An archive has no .git. Do not report the enclosing project's revision.
    if revision := os.environ.get("GITHUB_SHA"):
        return revision
    if (ROOT / ".git").exists():
        try:
            return subprocess.check_output(["git", "-C", str(ROOT), "rev-parse", "HEAD"],
                                           text=True, stderr=subprocess.DEVNULL).strip() or None
        except (OSError, subprocess.CalledProcessError):
            pass
    return None


def default_engine_root():
    if root := os.environ.get("UE59_ROOT"):
        return Path(root)
    standard = Path(os.getenv("ProgramFiles") or r"C:\Program Files") / "Epic Games/UE_5.9"
    personal = Path.home() / "Epic Games/UE_5.9"
    if not (standard / "Engine/Build/Build.version").is_file() and (personal / "Engine/Build/Build.version").is_file():
        return personal
    return standard


def build(engine: Path, output: Path, bootstrap: bool):
    require(os.name == "nt", "Actual UE 5.9 Win64 compilation requires Windows.")
    uat = engine / "Engine/Build/BatchFiles/RunUAT.bat"
    editor = engine / "Engine/Binaries/Win64/UnrealEditor-Cmd.exe"
    require(uat.is_file() and editor.is_file(), f"UE build tools not found in {engine}")
    version, build_id = engine_info(engine)
    require(not (output / "package").exists(),
            f"Remove the previous build's {output / 'package'} directory before retrying.")
    output.mkdir(parents=True, exist_ok=True)
    logs = output / "logs"
    logs.mkdir(exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="mmd2u-ue59-") as temp:
        scratch = Path(temp)
        source = scratch / "MMD2Unreal"
        stage_source(source)
        built = scratch / "BuiltPlugin"
        with kawaii_dependency(engine, scratch, build_id, bootstrap) as kawaii:
            run_logged([sys.executable, "-X", "utf8", ROOT / "Scripts/audit_ue59.py",
                        "--engine-root", engine, "--kawaii-root", kawaii], logs / "ue59-audit.log")
            run_logged([uat, "BuildPlugin", f"-Plugin={source / 'MMD2Unreal.uplugin'}",
                        f"-Package={built}", "-TargetPlatforms=Win64", "-Rocket", "-utf8output"], logs / "buildplugin.log")
            validate_mmd(built, build_id)
            descriptor_path = built / "MMD2Unreal.uplugin"
            descriptor = read_json(descriptor_path)
            # Stamp the actual engine patch only after compiling and validating
            # its real editor module manifest; don't edit BuildId.
            descriptor["Installed"] = True
            descriptor["EngineVersion"] = version
            write_json(descriptor_path, descriptor)
            shutil.copy2(ROOT / "LICENSE", built / "LICENSE")
            for pdb in built.rglob("*.pdb"):
                pdb.unlink()
            # Must succeed from a content-only project before publishing.
            smoke_project(editor, built, scratch, logs, version)
            write_json(built / "BuildInfo.json", {
                "plugin_version": descriptor["VersionName"], "engine_version": version,
                "engine_build_id": build_id, "platform": "Win64", "revision": source_revision(),
                "kawaii_physics_version": KP_VERSION, "kawaii_physics_download": KP_URL,
                "blueprint_project_smoke": "passed",
            })
            shutil.copy2(ROOT / "Docs/UE5.9-Port.md", built / "UE5.9-Install.md")
            # Publish only the verified plugin; no .uproject, temp host, or engine files.
            package = output / "package" / "MMD2Unreal"
            shutil.copytree(built, package)
    print(f"Verified plugin: {package}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine-root", type=Path,
                        default=default_engine_root())
    parser.add_argument("--output", type=Path, default=ROOT / "Dist/UE5.9")
    parser.add_argument("--bootstrap-kawaii", action="store_true",
                        help="Temporarily install the SHA-256-pinned official dependency if absent.")
    args = parser.parse_args()
    try:
        build(args.engine_root.resolve(), args.output.resolve(), args.bootstrap_kawaii)
    except (RuntimeError, OSError, ValueError, subprocess.SubprocessError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
