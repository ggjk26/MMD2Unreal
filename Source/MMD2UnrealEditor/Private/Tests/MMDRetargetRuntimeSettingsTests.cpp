#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "PMX/MMDPmxArmRetargetOp.h"
#include "PMX/MMDPmxSourcePoseBakeOp.h"
#include "PMX/MMDPmxRetargetLocalFollowOp.h"
#include "PMX/MMDPmxAuthoringIkTargetsOp.h"
#include "PMX/MMDPmxVirtualWaistOp.h"
#include "PMX/MMDPmxVirtualHipsOp.h"
#include "PMX/MMDMannyFingerAnchorOp.h"
#include "Retargeter/IKRetargetProfile.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDRetargetRuntimeSettingsTest,
    "MMD2Unreal.V2.RetargetRuntimeSettings",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDRetargetRuntimeSettingsTest::RunTest(const FString&)
{
    // Check profile dispatch for all eight native op types. A disabled op
    // can later be re-enabled, so an old tier bound must not survive a reset.
    auto CheckProfile = [this]<typename TOp>()
    {
        FInstancedStruct Instance = FInstancedStruct::Make<TOp>();
        auto& Current = Instance.GetMutable<TOp>().Settings;
        using TSettings = decltype(TOp::Settings);
        const FString Name = TSettings::StaticStruct()->GetName();
        TSettings Incoming;
        Incoming.MaxLOD = 4;
        Incoming.MinTier = 1;
        Incoming.MaxTier = 2;
        FRetargetProfile Profile;
        Profile.RetargetOpProfiles.Emplace(NAME_None, TSettings::StaticStruct(), &Incoming);
        TestTrue(Name + TEXT(" profile applied"),
            Profile.ApplyOpProfilesToOpStruct(Instance, ECopyOpSettingsContext::Runtime));
        TestTrue(Name + TEXT(" independent LOD and tier bounds"),
            Current.MaxLOD == 4 && Current.MinTier == 1 && Current.MaxTier == 2);
        TestTrue(Name + TEXT(" inclusive quality range"),
            !Current.IsAllowedAtTier(0) && Current.IsAllowedAtTier(1) &&
            Current.IsAllowedAtTier(2) && !Current.IsAllowedAtTier(3));
        TSettings Defaults;
        Current.CopySettingsAtRuntime(&Defaults);
        TestTrue(Name + TEXT(" clears every bound"),
            Current.MaxLOD == INDEX_NONE && Current.MinTier == INDEX_NONE && Current.MaxTier == INDEX_NONE &&
            Current.IsAllowedAtTier(0) && Current.IsAllowedAtTier(3));
        // Pre-initialization uses the engine's complete reflected copy instead.
        TestTrue(Name + TEXT(" pre-initialization copies all bounds"),
            Profile.ApplyOpProfilesToOpStruct(Instance, ECopyOpSettingsContext::PreInitialize) &&
            Current.MaxLOD == 4 && Current.MinTier == 1 && Current.MaxTier == 2);
    };
    CheckProfile.operator()<FMMDPmxRetargetLocalFollowOp>();
    CheckProfile.operator()<FMMDPmxVirtualWaistOp>();
    CheckProfile.operator()<FMMDPmxVirtualHipsOp>();
    CheckProfile.operator()<FMMDPmxSpineSpaceOp>();
    CheckProfile.operator()<FMMDPmxArmRetargetOp>();
    CheckProfile.operator()<FMMDPmxSourcePoseBakeOp>();
    CheckProfile.operator()<FMMDPmxAuthoringIkTargetsOp>();
    CheckProfile.operator()<FMMDMannyFingerAnchorOp>();

    // Exercise the individual settings that may change without reinitialization.
    FInstancedStruct Follow = FInstancedStruct::Make<FMMDPmxRetargetLocalFollowOp>();
    auto& FollowSettings = Follow.GetMutable<FMMDPmxRetargetLocalFollowOp>().Settings;
    FollowSettings.Bones.AddDefaulted_GetRef().BoneName = TEXT("OriginalHelper");
    FMMDPmxRetargetLocalFollowSettings FollowOverride;
    FollowOverride.bEnabled = false;
    FollowOverride.MaxLOD = 2;
    FollowOverride.MinTier = 1;
    FollowOverride.MaxTier = 3;
    FollowOverride.bDebugDraw = false;
    FollowOverride.Bones.AddDefaulted_GetRef().BoneName = TEXT("DifferentHelper");
    FRetargetProfile FollowProfile;
    FollowProfile.RetargetOpProfiles.Emplace(NAME_None,
        FMMDPmxRetargetLocalFollowSettings::StaticStruct(), &FollowOverride);
    TestTrue(TEXT("Runtime profile dispatches local follow settings"),
        FollowProfile.ApplyOpProfilesToOpStruct(Follow, ECopyOpSettingsContext::Runtime));
    TestFalse(TEXT("Follow enabled flag copied"), FollowSettings.bEnabled);
    TestEqual(TEXT("Follow LOD copied"), FollowSettings.MaxLOD, 2);
    TestEqual(TEXT("Follow minimum tier copied"), FollowSettings.MinTier, 1);
    TestEqual(TEXT("Follow maximum tier copied"), FollowSettings.MaxTier, 3);
    TestFalse(TEXT("Follow debug flag copied"), FollowSettings.bDebugDraw);
    TestEqual(TEXT("Cached follow bone setup preserved"),
        FollowSettings.Bones[0].BoneName, FName(TEXT("OriginalHelper")));

    FInstancedStruct Waist = FInstancedStruct::Make<FMMDPmxVirtualWaistOp>();
    auto& WaistSettings = Waist.GetMutable<FMMDPmxVirtualWaistOp>().Settings;
    WaistSettings.BodyRoot.BoneName = TEXT("Center");
    WaistSettings.UpperBodyRoot.BoneName = TEXT("Upper");
    WaistSettings.LowerBodyRoot.BoneName = TEXT("Lower");
    FMMDPmxVirtualWaistSettings WaistOverride;
    WaistOverride.bEnabled = false;
    WaistSettings.MinTier = 1;
    WaistSettings.MaxTier = 2;
    WaistOverride.MinTier = INDEX_NONE;
    WaistOverride.MaxTier = INDEX_NONE;
    WaistOverride.MaxLOD = 3;
    WaistOverride.bDebugDraw = false;
    WaistOverride.PivotOffset = FVector(1.0, 2.0, 3.0);
    FRetargetProfile WaistProfile;
    WaistProfile.RetargetOpProfiles.Emplace(NAME_None,
        FMMDPmxVirtualWaistSettings::StaticStruct(), &WaistOverride);
    TestTrue(TEXT("Runtime profile dispatches virtual waist settings"),
        WaistProfile.ApplyOpProfilesToOpStruct(Waist, ECopyOpSettingsContext::Runtime));
    TestFalse(TEXT("Waist enabled flag copied"), WaistSettings.bEnabled);
    TestEqual(TEXT("Waist LOD copied"), WaistSettings.MaxLOD, 3);
    TestEqual(TEXT("Waist minimum tier cleared"), WaistSettings.MinTier, INDEX_NONE);
    TestEqual(TEXT("Waist maximum tier cleared"), WaistSettings.MaxTier, INDEX_NONE);
    TestFalse(TEXT("Waist debug flag copied"), WaistSettings.bDebugDraw);
    TestTrue(TEXT("Runtime pivot offset copied"), WaistSettings.PivotOffset.Equals(WaistOverride.PivotOffset));
    TestEqual(TEXT("Cached body root preserved"), WaistSettings.BodyRoot.BoneName, FName(TEXT("Center")));
    TestEqual(TEXT("Cached upper root preserved"), WaistSettings.UpperBodyRoot.BoneName, FName(TEXT("Upper")));
    TestEqual(TEXT("Cached lower root preserved"), WaistSettings.LowerBodyRoot.BoneName, FName(TEXT("Lower")));
    FInstancedStruct Spine = FInstancedStruct::Make<FMMDPmxSpineSpaceOp>();
    auto& SpineSettings = Spine.GetMutable<FMMDPmxSpineSpaceOp>().Settings;
    SpineSettings.SourceSpineEnd = TEXT("Chest");
    FMMDPmxSpineSpaceSettings SpineOverride;
    SpineOverride.bEnabled = false;
    SpineOverride.SourceSpineEnd = TEXT("OtherChest");
    FRetargetProfile SpineProfile;
    SpineProfile.RetargetOpProfiles.Emplace(NAME_None, FMMDPmxSpineSpaceSettings::StaticStruct(), &SpineOverride);
    TestTrue(TEXT("Runtime profile dispatches spine space settings"), SpineProfile.ApplyOpProfilesToOpStruct(Spine, ECopyOpSettingsContext::Runtime));
    TestFalse(TEXT("Spine space enabled flag copied"), SpineSettings.bEnabled);
    TestEqual(TEXT("Cached spine binding preserved"), SpineSettings.SourceSpineEnd, FName(TEXT("Chest")));

    FInstancedStruct AuthoringIk = FInstancedStruct::Make<FMMDPmxAuthoringIkTargetsOp>();
    auto& AuthoringSettings = AuthoringIk.GetMutable<FMMDPmxAuthoringIkTargetsOp>().Settings;
    FMMDPmxAuthoringIkTargetBinding& OriginalBinding = AuthoringSettings.Targets.AddDefaulted_GetRef();
    OriginalBinding.TargetChainName = TEXT("LeftLeg");
    OriginalBinding.AnchorTargetChainName = TEXT("LeftLeg");
    OriginalBinding.TargetEffector = TEXT("左足首");
    OriginalBinding.TargetController = TEXT("左足ＩＫ");
    FMMDPmxAuthoringIkTargetsSettings AuthoringOverride;
    AuthoringOverride.bEnabled = false;
    AuthoringOverride.MaxLOD = 4;
    AuthoringOverride.bEnableKneePrebend = true;
    AuthoringOverride.Targets.AddDefaulted_GetRef().TargetEffector = TEXT("左つま先");
    FRetargetProfile AuthoringProfile;
    AuthoringProfile.RetargetOpProfiles.Emplace(NAME_None,
        FMMDPmxAuthoringIkTargetsSettings::StaticStruct(), &AuthoringOverride);
    TestTrue(TEXT("Runtime profile dispatches authoring IK settings"),
        AuthoringProfile.ApplyOpProfilesToOpStruct(AuthoringIk, ECopyOpSettingsContext::Runtime));
    TestFalse(TEXT("Authoring IK enabled flag copied"), AuthoringSettings.bEnabled);
    TestEqual(TEXT("Authoring IK LOD copied"), AuthoringSettings.MaxLOD, 4);
    TestTrue(TEXT("Knee prebend switch copied at runtime"),
        AuthoringSettings.bEnableKneePrebend);
    TestEqual(TEXT("Cached authoring binding count preserved"), AuthoringSettings.Targets.Num(), 1);
    TestEqual(TEXT("Cached authoring target chain preserved"),
        AuthoringSettings.Targets[0].TargetChainName, FName(TEXT("LeftLeg")));
    TestEqual(TEXT("Cached authoring anchor target chain preserved"),
        AuthoringSettings.Targets[0].AnchorTargetChainName, FName(TEXT("LeftLeg")));
    TestEqual(TEXT("Cached authoring target effector preserved"),
        AuthoringSettings.Targets[0].TargetEffector, FName(TEXT("左足首")));
    TestEqual(TEXT("Cached authoring controller preserved"),
        AuthoringSettings.Targets[0].TargetController, FName(TEXT("左足ＩＫ")));

    FInstancedStruct Finger = FInstancedStruct::Make<FMMDMannyFingerAnchorOp>();
    auto& FingerSettings = Finger.GetMutable<FMMDMannyFingerAnchorOp>().Settings;
    FMMDMannyFingerAnchorSettings FingerOverride;
    FingerOverride.MaxJointRotationDegrees = 95.0f;
    FRetargetProfile FingerProfile;
    FingerProfile.RetargetOpProfiles.Emplace(NAME_None, FMMDMannyFingerAnchorSettings::StaticStruct(), &FingerOverride);
    TestTrue(TEXT("Runtime profile dispatches finger limit"), FingerProfile.ApplyOpProfilesToOpStruct(Finger, ECopyOpSettingsContext::Runtime));
    TestEqual(TEXT("Finger limit copied"), FingerSettings.MaxJointRotationDegrees, 95.0f);
    return true;
}

#endif
