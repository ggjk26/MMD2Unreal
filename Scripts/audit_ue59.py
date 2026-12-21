"""Audit every Source file. Optionally compare a local engine and Kawaii SDK."""
from pathlib import Path
import argparse
import json
import re

ROOT = Path(__file__).resolve().parents[1]
EDITOR = "MMD2UnrealEditor/Private/"
FLAGS = ("SupportsControls", "ExposesAnimatableControls", "SupportsInversion")
# Migration inventory only. Never introduce these identifiers as writable members.
OLD_LOD = "LODThreshold"
RULES = {
    rf"\b{OLD_LOD}\b": "MaxLOD only, preserve independent quality bounds",
    **{rf"\bGet{flag}\b": f"Set{flag}(bool) for writes" for flag in FLAGS},
    r"KawaiiPhysicsSyncBone\.generated\.h": "load native Kawaii nodes via FKawaiiNodeView",
    r"(?m)^[ \t]*#[ \t]*include\s*[<\"][^>\"\n]*KawaiiPhysics[^>\"\n]*[>\"]": "FKawaiiNodeView",
    r"FEditorDelegates\s*::\s*OnAsset(?:PostImport|Reimport)\b": "UImportSubsystem",
    r"\bGetControls\s*\(": "GetControlElements or GetControlsDepthFirst",
    r"\b(?:FRigControlElement\s*::|(?:\w*Control|Element|UpperArm|LowerArm|Hand|Find<FRigControlElement>\([^)]*\))\s*(?:->|\.))\s*Settings\b":
        "URigHierarchy::MakeControlSettings",
}


def inventory(source):
    """Return files examined and (path, line, matched text, remedy, allowed) rows."""
    files = sorted(p for p in source.rglob("*") if p.is_file())
    if not files:
        raise ValueError(f"No sources under {source}")
    rows = []
    for path in files:
        relative = path.relative_to(source).as_posix()
        code = path.read_text(encoding="utf-8-sig")
        lines = code.split("\n")
        for rule, remedy in RULES.items():
            for match in re.finditer(rule, code):
                n = code.count("\n", 0, match.start())
                allowed = False
                if relative == EDITOR + "Tests/MMDControlRigPersistenceTests.cpp":
                    allowed = any(lines[n].strip() == f"{obj}->Get{flag}()); // UE59-READ-ONLY: verify persisted discovery flag."
                                  for obj in ("Rig", "GeneratedClass") for flag in FLAGS)
                if relative == EDITOR + "Commandlets/MMDPluginSmokeCommandlet.cpp":
                    allowed = (n > 0 and "// UE59-REDIRECT:" in lines[n-1] and
                               lines[n].strip() == f'const FCoreRedirectObjectName OldLimit(FName(TEXT("{OLD_LOD}")), '
                                                   'FName(TEXT("IKRetargetOpSettingsBase")), FName(TEXT("/Script/IKRig")));')
                rows.append((relative, n+1, match.group().strip(), remedy, allowed))
    return len(files), sorted(rows)


def contracts(engine, kawaii):
    """Yield path, enclosing type, and expected declaration fragments."""
    if engine:
        plugins = engine / "Engine/Plugins/Animation"
        ik = plugins / "IKRig"
        yield ik / "Source/IKRig/Public/Retargeter/IKRetargetOps.h", "FIKRetargetOpSettingsBase", [
            *(f"int32 {field} = INDEX_NONE;" for field in ("MaxLOD", "MinTier", "MaxTier")),
            "bool IsAllowedAtTier(const int32 InTier) const", "virtual void CopySettingsAtRuntime(const FIKRetargetOpSettingsBase*"]
        yield ik / "Config/DefaultIKRig.ini", "", [
            f'+PropertyRedirects=(OldName="/Script/IKRig.IKRetargetOpSettingsBase.{OLD_LOD}", NewName="MaxLOD")']
        rig = plugins / "ControlRig/Source"
        for name, module, filename in [("UControlRigBlueprint", "ControlRigDeveloper", "ControlRigBlueprintLegacy.h"),
                                       ("UControlRigBlueprintGeneratedClass", "ControlRig", "ControlRigBlueprintGeneratedClass.h")]:
            yield rig / module / "Public" / filename, name, [
                *(f"bool Get{flag}() const" for flag in FLAGS), *(f"void Set{flag}(bool " for flag in FLAGS),
                "TSoftObjectPtr<UObject>& GetSourceHierarchyImport()"]
        yield rig / "ControlRig/Public/Rigs/RigHierarchy.h", "URigHierarchy", [
            "const TArray<FRigControlElement*>& GetControlElements() const",
            "FRigControlSettings MakeControlSettings(const FRigControlElement*"]
        yield engine / "Engine/Source/Editor/UnrealEd/Public/Subsystems/ImportSubsystem.h", "UImportSubsystem", [
            "FOnAssetPostImport OnAssetPostImport;", "FOnAssetReimport OnAssetReimport;"]
    if kawaii:
        public = kawaii / "Source/KawaiiPhysics/Public"
        # Expected only inside the vendor SDK. Never require the generated file itself.
        yield public / "KawaiiPhysicsSyncBone.h", "", ['#include "KawaiiPhysicsSyncBone.generated.h"']
        yield kawaii / "Source/KawaiiPhysicsEd/Public/AnimGraphNode_KawaiiPhysics.h", "UAnimGraphNode_KawaiiPhysics", [
            "FAnimNode_KawaiiPhysics Node;"]
        yield public / "AnimNode_KawaiiPhysics.h", "FAnimNode_KawaiiPhysics", [
            "FBoneReference RootBone;", "TArray<FBoneReference> ExcludeBones;",
            "TArray<FKawaiiPhysicsRootBoneSetting> AdditionalRootBones;", "FKawaiiPhysicsSettings PhysicsSettings;",
            "EKawaiiPhysicsSimulationSpace SimulationSpace", "FBoneReference SimulationBaseBone;", "int32 TargetFramerate",
            "FRuntimeFloatCurve RadiusCurveData;", "TObjectPtr<UPhysicsAsset> PhysicsAssetForLimits",
            "TArray<FModifyBoneConstraint> BoneConstraints;", "TArray<FModifyBoneConstraint> BoneConstraintsData;",
            "TObjectPtr<UKawaiiPhysicsBoneConstraintsDataAsset> BoneConstraintsDataAsset;", "FVector Gravity",
            "bool bUseLegacyGravity", "bool bUseWorldSpaceGravity", "bool bAllowWorldCollision"]
        types = public / "KawaiiPhysicsTypes.h"
        yield types, "FKawaiiPhysicsRootBoneSetting", ["FBoneReference RootBone;"]
        yield types, "FKawaiiPhysicsSettings", [f"float {field} =" for field in
            ("Radius", "Damping", "Stiffness", "WorldDampingLocation", "WorldDampingRotation", "LimitAngle")]
        yield types, "EKawaiiPhysicsSimulationSpace", ["ComponentSpace,", "BaseBoneSpace,"]
        asset = public / "KawaiiPhysicsBoneConstraintsDataAsset.h"
        constraint = public / "KawaiiPhysicsBoneConstraintTypes.h"
        yield constraint, "EXPBDComplianceType", ["Leather UMETA"]
        for path, name, field in [(constraint, "FModifyBoneConstraint", "Bone"),
                                  (asset, "FModifyBoneConstraintData", "BoneReference")]:
            yield path, name, [f"FBoneReference {field}1;", f"FBoneReference {field}2;", "bool bOverrideCompliance",
                               "EXPBDComplianceType ComplianceType", "bool bExcludeFromSubdivision"]
        yield asset, "UKawaiiPhysicsBoneConstraintsDataAsset", [
            "TArray<FModifyBoneConstraintData> BoneConstraintsData;", "TSoftObjectPtr<USkeleton> PreviewSkeleton;"]


def check_headers(engine, kawaii):
    issues = []
    if engine:
        version = json.loads((engine / "Engine/Build/Build.version").read_text(encoding="utf-8-sig"))
        if (version["MajorVersion"], version["MinorVersion"]) != (5, 9):
            raise ValueError("Expected UE 5.9")
    for path, scope, declarations in contracts(engine, kawaii):
        if not path.is_file():
            issues.append(f"{path.name} unavailable")
            continue
        code = path.read_text(encoding="utf-8-sig")
        if scope:
            code = re.sub(r"//[^\n]*|/\*.*?\*/", lambda m: "\n"*m.group().count("\n"), code, flags=re.S)
            start = re.search(rf"(?m)^(?:enum class|class|struct)\s+(?:\w+_API\s+)?{scope}\b[^;{{]*{{", code)
            if not start:
                issues.append(f"{path.name} missing {scope}")
                continue
            end = re.search(r"(?m)^};", code[start.end():])
            code = "\n"*code.count("\n", 0, start.end()) + code[start.end():][:end.start() if end else None]
        elif path.suffix == ".ini":
            code = re.sub(r"(?m)^[ \t]*[;#][^\n]*", "", code)
        locations = []
        for fragment in declarations:
            pattern = re.escape(fragment).replace(r"\ ", r"\s+")
            if scope and fragment[-1].isalnum():
                pattern += r"\b"
            if not scope:
                pattern = r"(?m)^[ \t]*" + pattern
            found = re.search(pattern, code)
            if not found:
                issues.append(f"{path.name} {scope} missing {fragment}")
            else:
                locations.append(str(1 + code.count("\n", 0, found.start())))
        print(f"{path.name} {scope} lines {', '.join(locations)}")
    return issues


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine-root", type=Path)
    parser.add_argument("--kawaii-root", type=Path)
    parser.add_argument("--strict-headers", action="store_true", help="Require both source trees and exact declarations")
    args = parser.parse_args()
    if args.strict_headers and not (args.engine_root and args.kawaii_root):
        parser.error("Strict checks need --engine-root and --kawaii-root")
    count, rows = inventory(ROOT / "Source")
    for path, line, hit, remedy, allowed in rows:
        print(f"{'KEEP' if allowed else 'ERROR'} Source/{path}:{line} {hit} -> {remedy}")
    errors = sum(not row[-1] for row in rows)
    print(f"{count} files, {len(rows)} matches, {errors} forbidden")
    issues = check_headers(args.engine_root, args.kawaii_root)
    for issue in issues:
        print("UNVERIFIED:", issue)
    return int(bool(errors or (issues and args.strict_headers)))


if __name__ == "__main__":
    raise SystemExit(main())
