#include "Import/MMDLocalization.h"

#include "Internationalization/Culture.h"
#include "Internationalization/Internationalization.h"

namespace
{
    enum class EMMDPanelLanguage : uint8
    {
        English,
        SimplifiedChinese,
        Japanese
    };

    EMMDPanelLanguage ResolveLanguage(const FString& CultureName)
    {
        if (CultureName.StartsWith(TEXT("zh")))
        {
            return EMMDPanelLanguage::SimplifiedChinese;
        }
        if (CultureName.StartsWith(TEXT("ja")))
        {
            return EMMDPanelLanguage::Japanese;
        }
        return EMMDPanelLanguage::English;
    }

    EMMDPanelLanguage ResolveEditorLanguage()
    {
        return ResolveLanguage(FInternationalization::Get().GetCurrentCulture()->GetName());
    }

    using FMMDStringTable = TMap<FName, const TCHAR*>;

    // English strings double as the canonical fallback for unknown ids.
    const FMMDStringTable& GetEnglishTable()
    {
        static const FMMDStringTable Table = {
            { TEXT("PmxSkinningLimitations"), TEXT("MMD2Unreal skinning limitations\nQDEF is currently imported as BDEF4 linear skinning with its four-bone weights. This does not reproduce dual-quaternion deformation: twisting and bending may shrink or flatten the mesh compared with MMD. SDEF uses native pose corrections on imported LOD0; additional reduced LODs have no matching corrections. Models mixing SDEF and QDEF can be imported.\nA PMXD Mesh Deformer solution existed during development, but has been temporarily removed due to real-time preview performance concerns and numerous compatibility issues. No PMXD assets are generated.") },
            // Window titles / buttons
            { TEXT("PmxImportTitle"), TEXT("M2U PMX Import") },
            { TEXT("VmdCharacterImportTitle"), TEXT("M2U VMD Character Motion Import") },
            { TEXT("VmdCameraImportTitle"), TEXT("M2U VMD Camera Import") },
            { TEXT("ImportButton"), TEXT("Import") },
            { TEXT("CancelButton"), TEXT("Cancel") },
            { TEXT("VmdCharacterConflictTitle"), TEXT("M2U VMD Character Motion Import Conflict") },
            { TEXT("VmdCameraConflictTitle"), TEXT("M2U VMD Camera Import Conflict") },
            { TEXT("PmxConflictTitle"), TEXT("M2U PMX Import Conflict") },
            { TEXT("VmdConflictMessage"), TEXT("Importing a file with the same name would overwrite existing data and cannot be undone. In an asset-heavy Unreal workflow, this can lead to unpredictable consequences. RedialC blocks this operation as a safety measure, but you can import an incremental copy instead.") },
            { TEXT("PmxConflictMessage"), TEXT("Importing a file with the same name would overwrite existing data and cannot be undone. In an asset-heavy Unreal workflow, this can lead to unpredictable consequences. RedialC blocks this operation as a safety measure. Rename the model and import it into a different Unreal folder.") },
            { TEXT("AppendImportButton"), TEXT("Incremental Import") },
            { TEXT("AbandonImportButton"), TEXT("Abandon Import") },

            // PMX import progress
            { TEXT("PmxImportProgress"), TEXT("Importing PMX model {0}...") },
            { TEXT("PmxImportParsing"), TEXT("Parsing PMX data...") },
            { TEXT("PmxImportSkeleton"), TEXT("Preparing the skeleton...") },
            { TEXT("PmxImportTextures"), TEXT("Importing textures...") },
            { TEXT("PmxImportMaterials"), TEXT("Creating materials...") },
            { TEXT("PmxImportPrepareMorphs"), TEXT("Preparing morph targets...") },
            { TEXT("PmxImportBuildMesh"), TEXT("Building and compiling the skeletal mesh...") },
            { TEXT("PmxImportMorphs"), TEXT("Creating morph targets...") },
            { TEXT("PmxImportRigAssets"), TEXT("Creating rig assets...") },
            { TEXT("PmxImportPostProcess"), TEXT("Creating physics and animation assets...") },
            { TEXT("PmxImportFinalize"), TEXT("Finalizing imported assets...") },
            { TEXT("PmxImportWaitingForAssets"), TEXT("Waiting for generated assets to appear...") },
            { TEXT("VmdImportMotion"), TEXT("Import VMD motion") },
            { TEXT("VmdImportExpression"), TEXT("Import VMD expression") },
            { TEXT("PmxFinalizeProgressFormat"), TEXT("MMD2Unreal: {0} - {1}") },
            { TEXT("PmxFinalizeGeneratingControlRig"), TEXT("Generating Control Rig...") },
            { TEXT("PmxFinalizeControlRigReady"), TEXT("Control Rig ready") },
            { TEXT("PmxFinalizeGeneratingMmdControlRig"), TEXT("Generating MMD Control Rig...") },
            { TEXT("PmxFinalizeMmdControlRigReady"), TEXT("MMD Control Rig ready") },
            { TEXT("PmxFinalizeImportComplete"), TEXT("Import complete") },
            { TEXT("PmxFinalizeControlRigTimeout"), TEXT("Control Rig finalization timed out - check Output Log") },
            { TEXT("PmxFinalizeControlRigCompileFailed"), TEXT("Control Rig compile failed - check Output Log") },
            { TEXT("PmxFinalizeMmdControlRigCompileFailed"), TEXT("MMD Control Rig compile failed - check Output Log") },

            // Detail view categories
            { TEXT("Category_Assets"), TEXT("Assets") },
            { TEXT("Category_Rig"), TEXT("Rig") },
            { TEXT("Category_Physics"), TEXT("Physics") },
            { TEXT("Category_VMD"), TEXT("VMD Motion") },
            { TEXT("Category_Character"), TEXT("Character") },
            { TEXT("Category_Camera"), TEXT("Camera") },

            // PMX options
            { TEXT("Pmx_AssetType"), TEXT("Asset Type") },
            { TEXT("Pmx_AssetType_Desc"), TEXT("Choose whether to import the PMX as a character or a scene.") },
            { TEXT("Enum_PmxAssetType_Character"), TEXT("Character") },
            { TEXT("Enum_PmxAssetType_Scene"), TEXT("Scene") },
            { TEXT("Pmx_ImportTextures"), TEXT("Import Textures") },
            { TEXT("Pmx_ImportTextures_Desc"), TEXT("Import the texture files referenced by the PMX model.") },
            { TEXT("Pmx_CreateMaterials"), TEXT("Create Materials") },
            { TEXT("Pmx_CreateMaterials_Desc"), TEXT("Create UE materials and material instances for the imported model.") },
            { TEXT("Pmx_ImportMorphTargets"), TEXT("Import Expressions") },
            { TEXT("Pmx_ImportMorphTargets_Desc"), TEXT("Import PMX vertex morphs as UE Morph Target assets and animation curves. Group / Flip morphs are expanded recursively.") },
            { TEXT("Pmx_CreateIKAsset"), TEXT("Create IK Asset") },
            { TEXT("Pmx_CreateIKAsset_Desc"), TEXT("Create an IK Rig asset for this PMX model.") },
            { TEXT("Pmx_CreateRigBinding"), TEXT("Create Rig Binding") },
            { TEXT("Pmx_CreateRigBinding_Desc"), TEXT("Create CR hand-IK and CRMMD arm-FK Control Rig bindings for this PMX model.") },
            { TEXT("Pmx_EnablePhysics"), TEXT("Enable Physics") },
            { TEXT("Pmx_EnablePhysics_Desc"), TEXT("Generate Kawaii Physics nodes for PMX dynamic rigid-body chains.") },
            { TEXT("Pmx_AllowWorldCollision"), TEXT("World Physics Collision") },
            { TEXT("Pmx_AllowWorldCollision_Desc"), TEXT("Enable Allow World Collision on every generated Kawaii Physics node.") },

            // VMD options
            { TEXT("Vmd_ImportType"), TEXT("Import Type") },
            { TEXT("Vmd_ImportType_Desc"), TEXT("Automatically detect whether the VMD contains character motion or camera data.") },
            { TEXT("Enum_ImportType_Auto"), TEXT("Auto Detect") },
            { TEXT("Enum_ImportType_Character"), TEXT("Character Motion") },
            { TEXT("Enum_ImportType_Camera"), TEXT("Camera") },
            { TEXT("Enum_FrameRate_30"), TEXT("30 FPS") },
            { TEXT("Enum_FrameRate_60"), TEXT("60 FPS") },
            { TEXT("Vmd_TargetSkeletalMesh"), TEXT("Target Skeletal Mesh") },
            { TEXT("Vmd_TargetSkeletalMesh_Desc"), TEXT("Skeletal mesh used to retarget the imported character motion.") },
            { TEXT("Vmd_CharacterBakeRate"), TEXT("Character Bake Rate") },
            { TEXT("Vmd_CharacterBakeRate_Desc"), TEXT("Frame rate of the exported character animation sequence.") },
            { TEXT("Vmd_CameraFrameRate"), TEXT("Camera Bake Rate") },
            { TEXT("Vmd_CameraFrameRate_Desc"), TEXT("Frame rate of the exported camera sequence.") },
            { TEXT("Vmd_CameraKeyframesOnly"), TEXT("Camera Keyframes Only") },
            { TEXT("Vmd_CameraKeyframesOnly_Desc"), TEXT("Write only original VMD camera keys and preserve their per-channel Bezier curves. Disabled keeps the full-frame bake.") },
            { TEXT("Vmd_SeparateMotionAndExpression"), TEXT("Separate Motion and Expression Data") },
            { TEXT("Vmd_SeparateMotionAndExpression_Desc"), TEXT("Separate bone motion and morph expression data into two animation sequences.") },

            // Shared VMD export labels
            { TEXT("VmdExport_ExportButton"), TEXT("Export VMD") },
            { TEXT("VmdExport_ActorTransform"), TEXT("Actor Transform") },
            { TEXT("VmdExport_ComponentTransform"), TEXT("Component Transform") },
            { TEXT("VmdExport_BoneSocketTransform"), TEXT("Bone / Socket Transform") },
            { TEXT("VmdExport_LockAtExportStart"), TEXT("Lock at Export Start") },
            { TEXT("VmdExport_FollowEveryFrame"), TEXT("Follow Every Frame") },
            { TEXT("VmdExport_CurrentSequencerRange"), TEXT("Current Sequencer Range") },
            { TEXT("VmdExport_FrameRange"), TEXT("Frame Range") },
            { TEXT("VmdExport_CustomRange"), TEXT("Custom Range") },
            { TEXT("VmdExport_CustomFrameRange"), TEXT("Custom Frame Range") },
            { TEXT("VmdExport_ComponentBoneSocket"), TEXT("Component / Bone / Socket") },
            { TEXT("VmdExport_None"), TEXT("None") },

            // Character VMD export
            { TEXT("VmdCharacterExport_SequencerDescription"), TEXT("Bake the selected Sequencer character into sparse, editable MMD motion keys.") },
            { TEXT("VmdCharacterExport_AnimationDescription"), TEXT("Convert the selected Animation Sequence into sparse, editable MMD motion keys.") },
            { TEXT("VmdCharacterExport_Unnamed"), TEXT("Unnamed") },
            { TEXT("VmdCharacterExport_Unclassified"), TEXT("[M2U] Unclassified") },
            { TEXT("VmdCharacterExport_AllBones"), TEXT("[M2U] All Bones") },
            { TEXT("VmdCharacterExport_NoGroupData"), TEXT("No MMD Model Data / bone groups are available for this source.") },
            { TEXT("VmdCharacterExport_Character"), TEXT("Character") },
            { TEXT("VmdCharacterExport_SelectCharacter"), TEXT("Select Character") },
            { TEXT("VmdCharacterExport_ReferenceActor"), TEXT("Reference Actor") },
            { TEXT("VmdCharacterExport_ReferenceSource"), TEXT("Reference Source") },
            { TEXT("VmdCharacterExport_ReferenceEvaluation"), TEXT("Reference Evaluation") },
            { TEXT("VmdCharacterExport_Animation"), TEXT("Animation") },
            { TEXT("VmdCharacterExport_KeyGenerationAlgorithm"), TEXT("Key Generation Algorithm") },
            { TEXT("VmdCharacterExport_Advanced"), TEXT("Advanced Curve Fitting") },
            { TEXT("VmdCharacterExport_PositionTolerance"), TEXT("Position Tolerance (cm)") },
            { TEXT("VmdCharacterExport_RotationTolerance"), TEXT("Rotation Tolerance (deg)") },
            { TEXT("VmdCharacterExport_MorphTolerance"), TEXT("Morph Fitting Tolerance") },
            { TEXT("VmdCharacterExport_MorphZeroThreshold"), TEXT("Morph Zero Threshold") },
            { TEXT("VmdCharacterExport_BoneGroups"), TEXT("Bone Groups Participating in Export") },
            { TEXT("VmdCharacterExport_IncludePhysicsBones"), TEXT("Include Physics Bones") },
            { TEXT("VmdCharacterExport_ExcludePhysicsBonesTooltip"), TEXT("Off by default. Dynamic PMX physics bones are removed even when their PMX display group is selected.") },
            { TEXT("VmdCharacterExport_IncludeMorphMotion"), TEXT("Include Morph Motion") },
            { TEXT("VmdCharacterExport_ModelData"), TEXT("Model Data: {0}") },
            { TEXT("VmdCharacterExport_ModelDataUnavailable"), TEXT("Model Data is unavailable. Reimport the PMX or restore its source file.") },
            { TEXT("VmdCharacterExport_CurveFittingSolver"), TEXT("Curve Fitting Solver") },
            { TEXT("VmdCharacterExport_FastLinearInterpolation"), TEXT("Fast Linear Interpolation") },
            { TEXT("VmdCharacterExport_CompletePerFrameBaking"), TEXT("Complete Per-frame Baking") },
            { TEXT("VmdCharacterExport_RedialCFitNote"), TEXT("Uses RedialC's curve-fitting algorithm. It produces fewer final keys and matches MMD data requirements almost perfectly, but is computationally expensive and may take a long time to export.") },
            { TEXT("VmdCharacterExport_StandardInterpolationNote"), TEXT("Uses RedialC's fast interpolation key-reduction algorithm. It produces a moderate number of keys and exports quickly, but can make later adjustment in MMD more difficult.") },
            { TEXT("VmdCharacterExport_FullFramesNote"), TEXT("Uses complete per-frame baking, filling every frame with data. The volume of data may cause MMD to fail to load it, so this option is generally not recommended.") },
            { TEXT("VmdCharacterExport_WorkEstimate"), TEXT("Bones participating in calculation: {0}\nFrames participating in calculation: {1}\nThis export may take approximately {2} minutes.\nExport note: {3}") },
            { TEXT("VmdCharacterExport_EstimatedMaximumDeviation"), TEXT("Estimated maximum result deviation: {0}%") },
            { TEXT("VmdCharacterExport_ModelDataRequired"), TEXT("MMD Model Data is required for character VMD export.") },
            { TEXT("VmdCharacterExport_SelectBoneGroup"), TEXT("Select at least one bone group.") },
            { TEXT("VmdCharacterExport_SelectCharacterSettings"), TEXT("Select valid Character and Reference settings.") },
            { TEXT("VmdCharacterExport_FileDialogTitle"), TEXT("Export MMD Character VMD") },
            { TEXT("VmdCharacterExport_ExportFailed"), TEXT("Character VMD export failed:\n{0}") },
            { TEXT("VmdCharacterExport_Warnings"), TEXT("\nThere were {0} unexpected but ignorable messages. See the log for details.") },
            { TEXT("VmdCharacterExport_Summary"), TEXT("{0}\n\nDense samples: {1}\nCandidate bones: {2}\nExcluded physics bones: {3}\nExported bone tracks: {4}\nBone keys: {5}\nMorph keys: {6}{7}") },
            { TEXT("VmdCharacterExport_Success"), TEXT("Character VMD exported successfully:\n{0}") },
            { TEXT("VmdCharacterExport_IncludeDisplacementBones"), TEXT("Always export whole-body displacement bones") },
            { TEXT("VmdCharacterExport_IncludeDisplacementBonesTooltip"), TEXT("Keeps the MMD root and body displacement bones (全ての親 / センター / グルーブ / 腰) in the output even when their bone group is unchecked. Without them the exported VMD loses the character's whole-body motion.") },
            { TEXT("VmdCharacterExport_WarningList"), TEXT("\n\nNotes:\n{0}") },
            { TEXT("VmdCharacterExport_AutoIncludedDisplacementNote"), TEXT("Whole-body displacement bone '{0}' is not part of the selected groups and was added automatically.") },
            { TEXT("VmdCharacterExport_ExcludedDisplacementWarning"), TEXT("Whole-body displacement bone data was excluded: {0}. The exported VMD loses that character displacement; enable 'Always export whole-body displacement bones' or select the bone group that contains it.") },
            { TEXT("VmdCharacterExport_NoTrackBoneWarning"), TEXT("{0} bone(s) have no track in the character animation, so static reference-pose keys were written: {1}. Foot IK controllers listed here make MMD pull the legs toward a static target when PMX IK is enabled.") },
            { TEXT("VmdCharacterExport_StaticIkControllerWarning"), TEXT("{0} foot / toe IK controller(s) stay static over the whole animation: {1}. This usually means the retarget MMD Authoring IK Targets did not produce goals, or the animation is an older bake. MMD enables PMX IK and pulls the legs toward those targets, which shows up as foot jitter, foot sliding, or body drift.") },
            { TEXT("VmdCharacterExport_ToolbarTooltip"), TEXT("Export MMD VMD data from the current Sequencer.") },
            { TEXT("VmdExport_VmdOutput"), TEXT("VMD Output") },
            { TEXT("VmdExport_CameraMotionMenu"), TEXT("Camera Motion...") },
            { TEXT("VmdExport_CameraMotionTooltip"), TEXT("Export the current Camera Cut result as VMD camera motion.") },
            { TEXT("VmdExport_CharacterMotionMenu"), TEXT("Character Motion...") },
            { TEXT("VmdExport_CharacterMotionTooltip"), TEXT("Bake a Skeletal Mesh binding in the current Sequencer to VMD character motion.") },
            { TEXT("VmdCharacterExport_OpenSequence"), TEXT("Open a Level Sequence in Sequencer before exporting Character VMD.") },
            { TEXT("VmdCharacterExport_WindowTitle"), TEXT("M2U Character VMD Export") },
            { TEXT("VmdCharacterExport_PreviewMeshRequired"), TEXT("Assign the MMD Skeletal Mesh as the Animation Sequence Preview Mesh before exporting VMD.") },
            { TEXT("VmdCharacterExport_AnimationWindowTitle"), TEXT("M2U Animation Sequence VMD Export") },
            { TEXT("VmdCharacterExport_ContentMenuLabel"), TEXT("Export Motion VMD...") },
            { TEXT("VmdCharacterExport_ContentMenuTooltip"), TEXT("Export this Animation Sequence as MMD character motion.") },
            { TEXT("VmdCharacterExport_SelectOneAnimationSequence"), TEXT("Select exactly one Animation Sequence to export.") },
            { TEXT("VmdCharacterExport_BakeSequencerProgress"), TEXT("Baking Sequencer character for VMD output...") },
            { TEXT("VmdCharacterExport_SampleAnimationProgress"), TEXT("Sampling Animation Sequence for VMD output...") },
            { TEXT("VmdCharacterExport_Cancelled"), TEXT("Character VMD output was cancelled.") },
            { TEXT("VmdCharacterExport_AnimationCancelled"), TEXT("Animation Sequence VMD output was cancelled.") },

            // Camera VMD export
            { TEXT("VmdCameraExport_Description"), TEXT("Compile the current Sequencer Camera Cut result into sparse, editable MMD camera keys.") },
            { TEXT("VmdCameraExport_NoneManual"), TEXT("None (Manual Coordinates)") },
            { TEXT("VmdCameraExport_GenericDistance"), TEXT("Generic Camera Distance (MMD units)") },
            { TEXT("VmdCameraExport_PositionTolerance"), TEXT("Position Tolerance (cm)") },
            { TEXT("VmdCameraExport_RotationTolerance"), TEXT("Rotation Tolerance (deg)") },
            { TEXT("VmdCameraExport_ViewAngleTolerance"), TEXT("View Angle Tolerance (deg)") },
            { TEXT("VmdCameraExport_Sequence"), TEXT("Sequence") },
            { TEXT("VmdCameraExport_OriginBinding"), TEXT("Camera Origin Binding") },
            { TEXT("VmdCameraExport_ManualOrigin"), TEXT("Manual Origin (cm)") },
            { TEXT("VmdCameraExport_OriginSource"), TEXT("Origin Source") },
            { TEXT("VmdCameraExport_OriginEvaluation"), TEXT("Origin Evaluation") },
            { TEXT("VmdCameraExport_Advanced"), TEXT("Advanced") },
            { TEXT("VmdCameraExport_SelectSettings"), TEXT("Select valid sequence and export settings.") },
            { TEXT("VmdCameraExport_FileDialogTitle"), TEXT("Export MMD Camera VMD") },
            { TEXT("VmdCameraExport_ExportFailed"), TEXT("Camera VMD export failed:\n{0}") },
            { TEXT("VmdCameraExport_WarningsLabel"), TEXT("\nWarnings:") },
            { TEXT("VmdCameraExport_Summary"), TEXT("{0}\n\nDense samples: {1}\nShots: {2}\nSparse VMD keys: {3}\nMax position error: {4} cm\nMax rotation error: {5} deg\nMax view-angle error: {6} deg{7}") },
            { TEXT("VmdCameraExport_Success"), TEXT("Camera VMD exported successfully:\n{0}") },
            { TEXT("VmdCameraExport_ToolbarTooltip"), TEXT("Compile the current Camera Cut track into sparse MMD camera VMD keys.") },
            { TEXT("VmdCameraExport_OpenSequence"), TEXT("Open a Level Sequence in Sequencer before exporting Camera VMD.") },
            { TEXT("VmdCameraExport_WindowTitle"), TEXT("M2U Camera VMD Export") },
            { TEXT("VmdCameraExport_BindingNotResolvedAtTime"), TEXT("The selected camera-origin binding does not resolve at the current Sequencer time") },
            { TEXT("VmdCameraExport_OriginUnresolved"), TEXT("Unable to resolve the requested camera-origin Actor, Component, Bone, or Socket") },
            { TEXT("VmdCameraExport_OverlappingCameraSections"), TEXT("Overlapping Camera Cut sections are not supported by VMD output at sequence frame {0}") },
            { TEXT("VmdCameraExport_NoActiveCamera"), TEXT("Camera Cut track has no active camera at sequence frame {0}") },
            { TEXT("VmdCameraExport_PlaybackRangeFinite"), TEXT("Level Sequence playback range must have finite start and end frames") },
            { TEXT("VmdCameraExport_PlaybackRangeEmpty"), TEXT("Level Sequence playback range is empty") },
            { TEXT("VmdCameraExport_CustomStartOutOfRange"), TEXT("Custom start frame {0} is outside the readable Sequencer range [{1}, {2}]") },
            { TEXT("VmdCameraExport_CustomEndOutOfRange"), TEXT("Custom end frame {0} must be between start frame {1} and Sequencer frame {2}") },
            { TEXT("VmdCameraExport_CustomRangeEmpty"), TEXT("Custom frame range is empty") },
            { TEXT("VmdCameraExport_SequenceNotOpen"), TEXT("Camera VMD output requires the target Level Sequence to be open in Sequencer") },
            { TEXT("VmdCameraExport_InvalidOutputPath"), TEXT("Camera VMD output path must end in .vmd") },
            { TEXT("VmdCameraExport_NoMovieScene"), TEXT("Level Sequence has no MovieScene") },
            { TEXT("VmdCameraExport_NoCameraCutTrack"), TEXT("Level Sequence has no Camera Cut track with camera sections") },
            { TEXT("VmdCameraExport_BakingProgress"), TEXT("Baking Sequencer camera for VMD output...") },
            { TEXT("VmdCameraExport_Cancelled"), TEXT("Camera VMD output was cancelled") },
            { TEXT("VmdCameraExport_CameraBindingNoCamera"), TEXT("Camera Cut binding does not resolve to a camera at VMD frame {0}") },
            { TEXT("VmdCameraExport_GenericDistanceWarning"), TEXT("One or more cameras use deterministic generic Target/Distance reconstruction because no intact M2U camera rig distance is available.") }
        };
        return Table;
    }

    const FMMDStringTable& GetSimplifiedChineseTable()
    {
        static const FMMDStringTable Table = {
            { TEXT("PmxSkinningLimitations"), TEXT("MMD2Unreal 蒙皮局限\nQDEF 目前按四骨权重转换为 BDEF4 线性蒙皮，不能还原双四元数变形；扭转和弯曲时可能比 MMD 更容易收缩或压扁。SDEF 使用导入 LOD0 的原生姿态修正，后续简化 LOD 没有对应修正数据。SDEF 与 QDEF 混合模型可以导入。\n开发过程中曾使用 PMXD Mesh Deformer 方案，但考虑到实时预览性能与大量兼容性问题，目前暂时移除了该方案，不再生成 PMXD 资产。") },
            { TEXT("PmxImportTitle"), TEXT("M2U PMX 导入") },
            { TEXT("VmdCharacterImportTitle"), TEXT("M2U VMD 角色动作导入") },
            { TEXT("VmdCameraImportTitle"), TEXT("M2U VMD 相机导入") },
            { TEXT("ImportButton"), TEXT("导入") },
            { TEXT("CancelButton"), TEXT("取消") },
            { TEXT("VmdCharacterConflictTitle"), TEXT("M2U VMD 角色动作导入冲突") },
            { TEXT("VmdCameraConflictTitle"), TEXT("M2U VMD 相机导入冲突") },
            { TEXT("PmxConflictTitle"), TEXT("M2U PMX 导入冲突") },
            { TEXT("VmdConflictMessage"), TEXT("相同命名文件导入会导致覆盖而无法撤回，这在重资产的unreal流程下容易导致不可预料的后果，RedialC基于安全原则不允许这样的事情发生，但是你可以选择增量导入一份。") },
            { TEXT("PmxConflictMessage"), TEXT("相同命名文件导入会导致覆盖而无法撤回，这在重资产的unreal流程下容易导致不可预料的后果，RedialC基于安全原则不允许这样的事情发生，建议更改模型命名然后换一个UE文件夹进行导入。") },
            { TEXT("AppendImportButton"), TEXT("追加导入") },
            { TEXT("AbandonImportButton"), TEXT("放弃导入") },

            { TEXT("PmxImportProgress"), TEXT("正在导入 PMX 模型 {0}...") },
            { TEXT("PmxImportParsing"), TEXT("正在解析 PMX 数据...") },
            { TEXT("PmxImportSkeleton"), TEXT("正在准备骨骼...") },
            { TEXT("PmxImportTextures"), TEXT("正在导入贴图...") },
            { TEXT("PmxImportMaterials"), TEXT("正在创建材质...") },
            { TEXT("PmxImportPrepareMorphs"), TEXT("正在准备 Morph Target...") },
            { TEXT("PmxImportBuildMesh"), TEXT("正在构建并编译骨骼网格体...") },
            { TEXT("PmxImportMorphs"), TEXT("正在创建 Morph Target...") },
            { TEXT("PmxImportRigAssets"), TEXT("正在创建 Rig 资产...") },
            { TEXT("PmxImportPostProcess"), TEXT("正在创建物理与动画资产...") },
            { TEXT("PmxImportFinalize"), TEXT("正在完成导入资产...") },
            { TEXT("PmxImportWaitingForAssets"), TEXT("正在等待生成的资产显示...") },
            { TEXT("VmdImportMotion"), TEXT("导入 VMD 动作") },
            { TEXT("VmdImportExpression"), TEXT("导入 VMD 表情") },
            { TEXT("PmxFinalizeProgressFormat"), TEXT("MMD2Unreal：{0} - {1}") },
            { TEXT("PmxFinalizeGeneratingControlRig"), TEXT("正在生成 Control Rig...") },
            { TEXT("PmxFinalizeControlRigReady"), TEXT("Control Rig 已就绪") },
            { TEXT("PmxFinalizeGeneratingMmdControlRig"), TEXT("正在生成 MMD Control Rig...") },
            { TEXT("PmxFinalizeMmdControlRigReady"), TEXT("MMD Control Rig 已就绪") },
            { TEXT("PmxFinalizeImportComplete"), TEXT("导入完成") },
            { TEXT("PmxFinalizeControlRigTimeout"), TEXT("Control Rig 最终处理超时 - 请检查 Output Log") },
            { TEXT("PmxFinalizeControlRigCompileFailed"), TEXT("Control Rig 编译失败 - 请检查 Output Log") },
            { TEXT("PmxFinalizeMmdControlRigCompileFailed"), TEXT("MMD Control Rig 编译失败 - 请检查 Output Log") },

            { TEXT("Category_Assets"), TEXT("资产") },
            { TEXT("Category_Rig"), TEXT("Rig") },
            { TEXT("Category_Physics"), TEXT("物理") },
            { TEXT("Category_VMD"), TEXT("VMD 动作") },
            { TEXT("Category_Character"), TEXT("角色") },
            { TEXT("Category_Camera"), TEXT("相机") },

            { TEXT("Pmx_AssetType"), TEXT("资产类型") },
            { TEXT("Pmx_AssetType_Desc"), TEXT("选择将 PMX 作为角色或场景导入。") },
            { TEXT("Enum_PmxAssetType_Character"), TEXT("角色") },
            { TEXT("Enum_PmxAssetType_Scene"), TEXT("场景") },
            { TEXT("Pmx_ImportTextures"), TEXT("导入贴图") },
            { TEXT("Pmx_ImportTextures_Desc"), TEXT("导入 PMX 模型引用的纹理文件。") },
            { TEXT("Pmx_CreateMaterials"), TEXT("创建材质") },
            { TEXT("Pmx_CreateMaterials_Desc"), TEXT("为导入的模型创建 UE 材质与材质实例。") },
            { TEXT("Pmx_ImportMorphTargets"), TEXT("导入表情") },
            { TEXT("Pmx_ImportMorphTargets_Desc"), TEXT("将 PMX 顶点变形导入为 UE Morph Target 资产与动画曲线，并递归展开 Group / Flip Morph。") },
            { TEXT("Pmx_CreateIKAsset"), TEXT("创建IK资产") },
            { TEXT("Pmx_CreateIKAsset_Desc"), TEXT("为此 PMX 模型创建 IK Rig 资产。") },
            { TEXT("Pmx_CreateRigBinding"), TEXT("创建Rig绑定") },
            { TEXT("Pmx_CreateRigBinding_Desc"), TEXT("为此 PMX 模型创建 CR 手臂 IK 与 CRMMD 手臂 FK 两套 Control Rig 绑定。") },
            { TEXT("Pmx_EnablePhysics"), TEXT("启用物理") },
            { TEXT("Pmx_EnablePhysics_Desc"), TEXT("为 PMX 动态刚体链生成 Kawaii Physics 节点。") },
            { TEXT("Pmx_AllowWorldCollision"), TEXT("世界物理碰撞") },
            { TEXT("Pmx_AllowWorldCollision_Desc"), TEXT("为每个生成的 Kawaii Physics 节点开启 Allow World Collision。") },

            { TEXT("Vmd_ImportType"), TEXT("导入类型") },
            { TEXT("Vmd_ImportType_Desc"), TEXT("自动检测 VMD 中包含的是角色动作还是相机数据。") },
            { TEXT("Enum_ImportType_Auto"), TEXT("自动识别") },
            { TEXT("Enum_ImportType_Character"), TEXT("角色动作") },
            { TEXT("Enum_ImportType_Camera"), TEXT("相机") },
            { TEXT("Enum_FrameRate_30"), TEXT("30 FPS") },
            { TEXT("Enum_FrameRate_60"), TEXT("60 FPS") },
            { TEXT("Vmd_TargetSkeletalMesh"), TEXT("目标骨骼网格体") },
            { TEXT("Vmd_TargetSkeletalMesh_Desc"), TEXT("用于重定向导入角色动作的骨骼网格体。") },
            { TEXT("Vmd_CharacterBakeRate"), TEXT("角色烘焙帧率") },
            { TEXT("Vmd_CharacterBakeRate_Desc"), TEXT("导出的角色动画序列帧率。") },
            { TEXT("Vmd_CameraFrameRate"), TEXT("相机烘焙帧率") },
            { TEXT("Vmd_CameraFrameRate_Desc"), TEXT("导出的相机序列帧率。") },
            { TEXT("Vmd_CameraKeyframesOnly"), TEXT("仅导入相机关键帧") },
            { TEXT("Vmd_CameraKeyframesOnly_Desc"), TEXT("仅写入 VMD 原始相机关键帧并保留各通道的贝塞尔曲线；关闭时烘焙全部帧。") },
            { TEXT("Vmd_SeparateMotionAndExpression"), TEXT("分离动作数据与表情数据") },
            { TEXT("Vmd_SeparateMotionAndExpression_Desc"), TEXT("将骨骼动作与表情 Morph 数据拆分为两个动画序列。") },

            // Shared VMD export labels
            { TEXT("VmdExport_ExportButton"), TEXT("导出 VMD") },
            { TEXT("VmdExport_ActorTransform"), TEXT("Actor 变换") },
            { TEXT("VmdExport_ComponentTransform"), TEXT("组件变换") },
            { TEXT("VmdExport_BoneSocketTransform"), TEXT("骨骼 / Socket 变换") },
            { TEXT("VmdExport_LockAtExportStart"), TEXT("锁定导出起始帧") },
            { TEXT("VmdExport_FollowEveryFrame"), TEXT("逐帧跟随") },
            { TEXT("VmdExport_CurrentSequencerRange"), TEXT("当前 Sequencer 范围") },
            { TEXT("VmdExport_FrameRange"), TEXT("帧范围") },
            { TEXT("VmdExport_CustomRange"), TEXT("自定义范围") },
            { TEXT("VmdExport_CustomFrameRange"), TEXT("自定义帧范围") },
            { TEXT("VmdExport_ComponentBoneSocket"), TEXT("Component / 骨骼 / Socket") },
            { TEXT("VmdExport_None"), TEXT("无") },

            // Character VMD export
            { TEXT("VmdCharacterExport_SequencerDescription"), TEXT("将所选 Sequencer 角色烘焙为稀疏、可继续编辑的 MMD 动作关键帧。") },
            { TEXT("VmdCharacterExport_AnimationDescription"), TEXT("将所选 Animation Sequence 转换为稀疏、可继续编辑的 MMD 动作关键帧。") },
            { TEXT("VmdCharacterExport_Unnamed"), TEXT("未命名") },
            { TEXT("VmdCharacterExport_Unclassified"), TEXT("[M2U] 未分组") },
            { TEXT("VmdCharacterExport_AllBones"), TEXT("[M2U] 全部骨骼") },
            { TEXT("VmdCharacterExport_NoGroupData"), TEXT("此来源没有可用的 MMD Model Data / 骨骼分组。") },
            { TEXT("VmdCharacterExport_Character"), TEXT("角色") },
            { TEXT("VmdCharacterExport_SelectCharacter"), TEXT("选择角色") },
            { TEXT("VmdCharacterExport_ReferenceActor"), TEXT("参考 Actor") },
            { TEXT("VmdCharacterExport_ReferenceSource"), TEXT("参考来源") },
            { TEXT("VmdCharacterExport_ReferenceEvaluation"), TEXT("参考求值") },
            { TEXT("VmdCharacterExport_Animation"), TEXT("动画") },
            { TEXT("VmdCharacterExport_KeyGenerationAlgorithm"), TEXT("关键帧生成算法") },
            { TEXT("VmdCharacterExport_Advanced"), TEXT("高级曲线拟合") },
            { TEXT("VmdCharacterExport_PositionTolerance"), TEXT("位置容差（cm）") },
            { TEXT("VmdCharacterExport_RotationTolerance"), TEXT("旋转容差（度）") },
            { TEXT("VmdCharacterExport_MorphTolerance"), TEXT("表情拟合容差") },
            { TEXT("VmdCharacterExport_MorphZeroThreshold"), TEXT("表情零值阈值") },
            { TEXT("VmdCharacterExport_BoneGroups"), TEXT("参与导出的骨骼组") },
            { TEXT("VmdCharacterExport_IncludePhysicsBones"), TEXT("包含物理骨骼") },
            { TEXT("VmdCharacterExport_ExcludePhysicsBonesTooltip"), TEXT("默认关闭。即使勾选了对应 PMX 分组，动态 PMX 物理骨仍会被排除。") },
            { TEXT("VmdCharacterExport_IncludeMorphMotion"), TEXT("包含表情动作") },
            { TEXT("VmdCharacterExport_ModelData"), TEXT("Model Data：{0}") },
            { TEXT("VmdCharacterExport_ModelDataUnavailable"), TEXT("Model Data 不可用。请重新导入 PMX 或恢复源 PMX 文件。") },
            { TEXT("VmdCharacterExport_CurveFittingSolver"), TEXT("曲线拟合求解") },
            { TEXT("VmdCharacterExport_FastLinearInterpolation"), TEXT("线性快速插值") },
            { TEXT("VmdCharacterExport_CompletePerFrameBaking"), TEXT("完全逐帧烘焙") },
            { TEXT("VmdCharacterExport_RedialCFitNote"), TEXT("使用 RedialC 设计的曲线拟合算法，最终生成关键帧更少，近乎完美地匹配 MMD 数据需求，但是计算量很大，导出时间会比较久。") },
            { TEXT("VmdCharacterExport_StandardInterpolationNote"), TEXT("使用 RedialC 设计的快速插值减帧算法，最终关键帧数量适中，导出速度快，但会增加 MMD 中后期调整数据的难度。") },
            { TEXT("VmdCharacterExport_FullFramesNote"), TEXT("采用全帧烘焙的方式，每一帧都填满了数据，可能因为数据量过多而导致载入 MMD 失败，一般不推荐此选项。") },
            { TEXT("VmdCharacterExport_WorkEstimate"), TEXT("即将参与计算的骨骼数：{0}\n即将参与计算的帧数：{1}\n可能会需要大约 {2} 分钟时间。\n{3}") },
            { TEXT("VmdCharacterExport_EstimatedMaximumDeviation"), TEXT("预计结果最大偏移：{0}%") },
            { TEXT("VmdCharacterExport_ModelDataRequired"), TEXT("角色 VMD 导出需要 MMD Model Data。") },
            { TEXT("VmdCharacterExport_SelectBoneGroup"), TEXT("请至少选择一个骨骼分组。") },
            { TEXT("VmdCharacterExport_SelectCharacterSettings"), TEXT("请选择有效的角色和参考设置。") },
            { TEXT("VmdCharacterExport_FileDialogTitle"), TEXT("导出 MMD 角色 VMD") },
            { TEXT("VmdCharacterExport_ExportFailed"), TEXT("角色 VMD 导出失败：\n{0}") },
            { TEXT("VmdCharacterExport_Warnings"), TEXT("\n出现了预期之外但可以忽略的 {0} 条信息，可以在日志中查看详情。") },
            { TEXT("VmdCharacterExport_Summary"), TEXT("{0}\n\n稠密采样数：{1}\n候选骨骼：{2}\n排除物理骨：{3}\n导出骨骼轨道：{4}\n骨骼关键帧：{5}\n表情关键帧：{6}{7}") },
            { TEXT("VmdCharacterExport_Success"), TEXT("角色 VMD 导出成功：\n{0}") },
            { TEXT("VmdCharacterExport_IncludeDisplacementBones"), TEXT("始终导出整体位移骨骼") },
            { TEXT("VmdCharacterExport_IncludeDisplacementBonesTooltip"), TEXT("即使未勾选对应骨骼分组，也把这些骨骼保留在输出中：MMD 根骨与身体位移骨骼（全ての親 / センター / グルーブ / 腰）。缺少它们会丢失角色的整体位移。") },
            { TEXT("VmdCharacterExport_WarningList"), TEXT("\n\n注意：\n{0}") },
            { TEXT("VmdCharacterExport_AutoIncludedDisplacementNote"), TEXT("整体位移骨骼“{0}”不在勾选分组中，已自动加入导出。") },
            { TEXT("VmdCharacterExport_ExcludedDisplacementWarning"), TEXT("整体位移骨骼数据被排除：{0}。导出的 VMD 会丢失这部分角色整体位移。请勾选“始终导出整体位移骨骼”，或选中包含该骨骼的骨骼分组。") },
            { TEXT("VmdCharacterExport_NoTrackBoneWarning"), TEXT("有 {0} 根骨骼在角色动画中没有轨道，已写出静置姿态的常量键：{1}。其中若包含足 IK / 足先 IK 控制骨，MMD 启用 PMX IK 时会把腿部拉向静态目标。") },
            { TEXT("VmdCharacterExport_StaticIkControllerWarning"), TEXT("有 {0} 根足 IK / 足先 IK 控制骨在整段动画中保持静态：{1}。这通常表示重定向的 MMD Authoring IK Targets 没有生成目标，或动画是较旧的烘焙结果。MMD 启用 PMX IK 后会把腿部拉向这些目标，表现为脚部抖动、滑移或身体漂移。") },
            { TEXT("VmdCharacterExport_ToolbarTooltip"), TEXT("从当前 Sequencer 导出 MMD VMD 数据。") },
            { TEXT("VmdExport_VmdOutput"), TEXT("VMD 输出") },
            { TEXT("VmdExport_CameraMotionMenu"), TEXT("相机数据...") },
            { TEXT("VmdExport_CameraMotionTooltip"), TEXT("将当前 Camera Cut 最终结果导出为 VMD 相机数据。") },
            { TEXT("VmdExport_CharacterMotionMenu"), TEXT("角色动作...") },
            { TEXT("VmdExport_CharacterMotionTooltip"), TEXT("将当前 Sequencer 中的骨骼网格体 Binding 烘焙为 VMD 角色动作。") },
            { TEXT("VmdCharacterExport_OpenSequence"), TEXT("请先在 Sequencer 中打开一个 Level Sequence，再导出角色 VMD。") },
            { TEXT("VmdCharacterExport_WindowTitle"), TEXT("M2U 角色 VMD 导出") },
            { TEXT("VmdCharacterExport_PreviewMeshRequired"), TEXT("导出 VMD 前，请先把对应 MMD Skeletal Mesh 设置为 Animation Sequence 的 Preview Mesh。") },
            { TEXT("VmdCharacterExport_AnimationWindowTitle"), TEXT("M2U Animation Sequence VMD 导出") },
            { TEXT("VmdCharacterExport_ContentMenuLabel"), TEXT("导出动作 VMD...") },
            { TEXT("VmdCharacterExport_ContentMenuTooltip"), TEXT("将此 Animation Sequence 导出为 MMD 角色动作。") },
            { TEXT("VmdCharacterExport_SelectOneAnimationSequence"), TEXT("请选择一个 Animation Sequence 进行导出。") },
            { TEXT("VmdCharacterExport_BakeSequencerProgress"), TEXT("正在为 VMD 输出烘焙 Sequencer 角色...") },
            { TEXT("VmdCharacterExport_SampleAnimationProgress"), TEXT("正在为 VMD 输出采样 Animation Sequence...") },
            { TEXT("VmdCharacterExport_Cancelled"), TEXT("角色 VMD 导出已取消。") },
            { TEXT("VmdCharacterExport_AnimationCancelled"), TEXT("Animation Sequence VMD 导出已取消。") },

            // Camera VMD export
            { TEXT("VmdCameraExport_Description"), TEXT("将当前 Sequencer 的 Camera Cut 最终结果编译为稀疏、可继续编辑的 MMD 相机关键帧。") },
            { TEXT("VmdCameraExport_NoneManual"), TEXT("未选择（手动坐标）") },
            { TEXT("VmdCameraExport_GenericDistance"), TEXT("普通相机距离（MMD 单位）") },
            { TEXT("VmdCameraExport_PositionTolerance"), TEXT("位置容差（cm）") },
            { TEXT("VmdCameraExport_RotationTolerance"), TEXT("旋转容差（度）") },
            { TEXT("VmdCameraExport_ViewAngleTolerance"), TEXT("视角容差（度）") },
            { TEXT("VmdCameraExport_Sequence"), TEXT("序列") },
            { TEXT("VmdCameraExport_OriginBinding"), TEXT("相机原点 Binding") },
            { TEXT("VmdCameraExport_ManualOrigin"), TEXT("手动原点（cm）") },
            { TEXT("VmdCameraExport_OriginSource"), TEXT("原点来源") },
            { TEXT("VmdCameraExport_OriginEvaluation"), TEXT("原点评估") },
            { TEXT("VmdCameraExport_Advanced"), TEXT("高级") },
            { TEXT("VmdCameraExport_SelectSettings"), TEXT("请选择有效的序列和导出设置。") },
            { TEXT("VmdCameraExport_FileDialogTitle"), TEXT("导出 MMD 相机 VMD") },
            { TEXT("VmdCameraExport_ExportFailed"), TEXT("相机 VMD 导出失败：\n{0}") },
            { TEXT("VmdCameraExport_WarningsLabel"), TEXT("\n警告：") },
            { TEXT("VmdCameraExport_Summary"), TEXT("{0}\n\n稠密采样数：{1}\n镜头数：{2}\n稀疏 VMD 关键帧数：{3}\n最大位置误差：{4} cm\n最大旋转误差：{5} 度\n最大视角误差：{6} 度{7}") },
            { TEXT("VmdCameraExport_Success"), TEXT("相机 VMD 导出成功：\n{0}") },
            { TEXT("VmdCameraExport_ToolbarTooltip"), TEXT("将当前 Camera Cut 轨道编译为稀疏 MMD 相机 VMD 关键帧。") },
            { TEXT("VmdCameraExport_OpenSequence"), TEXT("请先在 Sequencer 中打开一个 Level Sequence，再导出相机 VMD。") },
            { TEXT("VmdCameraExport_WindowTitle"), TEXT("M2U 相机 VMD 导出") },
            { TEXT("VmdCameraExport_BindingNotResolvedAtTime"), TEXT("所选的相机原点 Binding 在当前 Sequencer 时间无法解析") },
            { TEXT("VmdCameraExport_OriginUnresolved"), TEXT("无法解析指定的相机原点 Actor、组件、骨骼或 Socket") },
            { TEXT("VmdCameraExport_OverlappingCameraSections"), TEXT("相机 VMD 导出不支持在序列帧 {0} 重叠的 Camera Cut 区段") },
            { TEXT("VmdCameraExport_NoActiveCamera"), TEXT("Camera Cut 轨道在序列帧 {0} 没有活动相机") },
            { TEXT("VmdCameraExport_PlaybackRangeFinite"), TEXT("Level Sequence 的播放范围必须有有限的起止帧") },
            { TEXT("VmdCameraExport_PlaybackRangeEmpty"), TEXT("Level Sequence 的播放范围为空") },
            { TEXT("VmdCameraExport_CustomStartOutOfRange"), TEXT("自定义起始帧 {0} 不在可读取的 Sequencer 范围 [{1}, {2}] 内") },
            { TEXT("VmdCameraExport_CustomEndOutOfRange"), TEXT("自定义结束帧 {0} 必须介于起始帧 {1} 与 Sequencer 帧 {2} 之间") },
            { TEXT("VmdCameraExport_CustomRangeEmpty"), TEXT("自定义帧范围为空") },
            { TEXT("VmdCameraExport_SequenceNotOpen"), TEXT("相机 VMD 导出要求目标 Level Sequence 已在 Sequencer 中打开") },
            { TEXT("VmdCameraExport_InvalidOutputPath"), TEXT("相机 VMD 输出路径必须以 .vmd 结尾") },
            { TEXT("VmdCameraExport_NoMovieScene"), TEXT("Level Sequence 没有 MovieScene") },
            { TEXT("VmdCameraExport_NoCameraCutTrack"), TEXT("Level Sequence 没有包含相机区段的 Camera Cut 轨道") },
            { TEXT("VmdCameraExport_BakingProgress"), TEXT("正在为 VMD 输出烘焙 Sequencer 相机...") },
            { TEXT("VmdCameraExport_Cancelled"), TEXT("相机 VMD 导出已取消") },
            { TEXT("VmdCameraExport_CameraBindingNoCamera"), TEXT("Camera Cut Binding 在 VMD 帧 {0} 无法解析为相机") },
            { TEXT("VmdCameraExport_GenericDistanceWarning"), TEXT("一个或多个相机因无法获取完整的 M2U 相机机架距离，使用了确定性的通用目标/距离重建。") }
        };
        return Table;
    }

    const FMMDStringTable& GetJapaneseTable()
    {
        static const FMMDStringTable Table = {
            { TEXT("PmxSkinningLimitations"), TEXT("MMD2Unreal スキニングの制限\nQDEFは現在、4ボーンのウェイトを使うBDEF4リニアスキニングとしてインポートされます。双対クォータニオン変形は再現されず、ねじりや曲げでMMDより収縮・扁平化する場合があります。SDEFのネイティブ姿勢補正はインポート時のLOD0のみを対象とし、追加の簡略化LODには対応する補正データがありません。SDEFとQDEFの混在モデルもインポートできます。\n開発中にはPMXD Mesh Deformer方式が存在しましたが、リアルタイムプレビューの性能と多数の互換性問題を考慮し、現在は一時的に削除しています。PMXDアセットは生成されません。") },
            { TEXT("PmxImportTitle"), TEXT("M2U PMX インポート") },
            { TEXT("VmdCharacterImportTitle"), TEXT("M2U VMD キャラクターモーション インポート") },
            { TEXT("VmdCameraImportTitle"), TEXT("M2U VMD カメラ インポート") },
            { TEXT("ImportButton"), TEXT("インポート") },
            { TEXT("CancelButton"), TEXT("キャンセル") },
            { TEXT("VmdCharacterConflictTitle"), TEXT("M2U VMD キャラクターモーションのインポート競合") },
            { TEXT("VmdCameraConflictTitle"), TEXT("M2U VMD カメラのインポート競合") },
            { TEXT("PmxConflictTitle"), TEXT("M2U PMX のインポート競合") },
            { TEXT("VmdConflictMessage"), TEXT("同名ファイルをインポートすると既存データが上書きされ、元に戻すことができません。大量のアセットを扱う Unreal のワークフローでは、予期しない結果を招く可能性があります。RedialC は安全性を優先し、この操作を許可していませんが、連番を付けた別アセットとして追加インポートできます。") },
            { TEXT("PmxConflictMessage"), TEXT("同名ファイルをインポートすると既存データが上書きされ、元に戻すことができません。大量のアセットを扱う Unreal のワークフローでは、予期しない結果を招く可能性があります。RedialC は安全性を優先し、この操作を許可していません。モデル名を変更し、別の Unreal フォルダーにインポートすることを推奨します。") },
            { TEXT("AppendImportButton"), TEXT("追加インポート") },
            { TEXT("AbandonImportButton"), TEXT("インポートを中止") },

            { TEXT("PmxImportProgress"), TEXT("PMXモデル {0} をインポートしています...") },
            { TEXT("PmxImportParsing"), TEXT("PMXデータを解析しています...") },
            { TEXT("PmxImportSkeleton"), TEXT("スケルトンを準備しています...") },
            { TEXT("PmxImportTextures"), TEXT("テクスチャをインポートしています...") },
            { TEXT("PmxImportMaterials"), TEXT("マテリアルを作成しています...") },
            { TEXT("PmxImportPrepareMorphs"), TEXT("モーフターゲットを準備しています...") },
            { TEXT("PmxImportBuildMesh"), TEXT("スケルタルメッシュをビルドおよびコンパイルしています...") },
            { TEXT("PmxImportMorphs"), TEXT("モーフターゲットを作成しています...") },
            { TEXT("PmxImportRigAssets"), TEXT("リグアセットを作成しています...") },
            { TEXT("PmxImportPostProcess"), TEXT("フィジックスおよびアニメーションアセットを作成しています...") },
            { TEXT("PmxImportFinalize"), TEXT("インポートしたアセットを最終処理しています...") },
            { TEXT("PmxImportWaitingForAssets"), TEXT("生成したアセットの表示を待っています...") },
            { TEXT("VmdImportMotion"), TEXT("VMD モーションをインポート") },
            { TEXT("VmdImportExpression"), TEXT("VMD 表情をインポート") },
            { TEXT("PmxFinalizeProgressFormat"), TEXT("MMD2Unreal: {0} - {1}") },
            { TEXT("PmxFinalizeGeneratingControlRig"), TEXT("Control Rig を生成しています...") },
            { TEXT("PmxFinalizeControlRigReady"), TEXT("Control Rig の準備が完了しました") },
            { TEXT("PmxFinalizeGeneratingMmdControlRig"), TEXT("MMD Control Rig を生成しています...") },
            { TEXT("PmxFinalizeMmdControlRigReady"), TEXT("MMD Control Rig の準備が完了しました") },
            { TEXT("PmxFinalizeImportComplete"), TEXT("インポートが完了しました") },
            { TEXT("PmxFinalizeControlRigTimeout"), TEXT("Control Rig の最終処理がタイムアウトしました - Output Log を確認してください") },
            { TEXT("PmxFinalizeControlRigCompileFailed"), TEXT("Control Rig のコンパイルに失敗しました - Output Log を確認してください") },
            { TEXT("PmxFinalizeMmdControlRigCompileFailed"), TEXT("MMD Control Rig のコンパイルに失敗しました - Output Log を確認してください") },

            { TEXT("Category_Assets"), TEXT("アセット") },
            { TEXT("Category_Rig"), TEXT("リグ") },
            { TEXT("Category_Physics"), TEXT("フィジックス") },
            { TEXT("Category_VMD"), TEXT("VMD モーション") },
            { TEXT("Category_Character"), TEXT("キャラクター") },
            { TEXT("Category_Camera"), TEXT("カメラ") },

            { TEXT("Pmx_AssetType"), TEXT("アセットタイプ") },
            { TEXT("Pmx_AssetType_Desc"), TEXT("PMXをキャラクターまたはシーンとして取り込みます。") },
            { TEXT("Enum_PmxAssetType_Character"), TEXT("キャラクター") },
            { TEXT("Enum_PmxAssetType_Scene"), TEXT("シーン") },
            { TEXT("Pmx_ImportTextures"), TEXT("テクスチャをインポート") },
            { TEXT("Pmx_ImportTextures_Desc"), TEXT("PMXモデルが参照するテクスチャファイルを取り込みます。") },
            { TEXT("Pmx_CreateMaterials"), TEXT("マテリアルを作成") },
            { TEXT("Pmx_CreateMaterials_Desc"), TEXT("取り込んだモデルのUEマテリアルとマテリアルインスタンスを作成します。") },
            { TEXT("Pmx_ImportMorphTargets"), TEXT("表情をインポート") },
            { TEXT("Pmx_ImportMorphTargets_Desc"), TEXT("PMXの頂点モーフをUEのモーフターゲットおよびアニメーションカーブとして取り込みます。グループ/フリップモーフも再帰的に展開します。") },
            { TEXT("Pmx_CreateIKAsset"), TEXT("IKアセットを作成") },
            { TEXT("Pmx_CreateIKAsset_Desc"), TEXT("このPMXモデル用のIK Rigアセットを作成します。") },
            { TEXT("Pmx_CreateRigBinding"), TEXT("Rigバインディングを作成") },
            { TEXT("Pmx_CreateRigBinding_Desc"), TEXT("このPMXモデル用に、CRの腕IKとCRMMDの腕FKという2つのControl Rigバインディングを作成します。") },
            { TEXT("Pmx_EnablePhysics"), TEXT("フィジックスを有効化") },
            { TEXT("Pmx_EnablePhysics_Desc"), TEXT("PMXのダイナミック剛体チェーンに対してKawaii Physicsノードを生成します。") },
            { TEXT("Pmx_AllowWorldCollision"), TEXT("ワールド物理コリジョン") },
            { TEXT("Pmx_AllowWorldCollision_Desc"), TEXT("生成されるすべてのKawaii PhysicsノードでAllow World Collisionを有効にします。") },

            { TEXT("Vmd_ImportType"), TEXT("インポートタイプ") },
            { TEXT("Vmd_ImportType_Desc"), TEXT("VMDの内容（キャラクターモーション／カメラ）を自動判定します。") },
            { TEXT("Enum_ImportType_Auto"), TEXT("自動判定") },
            { TEXT("Enum_ImportType_Character"), TEXT("キャラクターモーション") },
            { TEXT("Enum_ImportType_Camera"), TEXT("カメラ") },
            { TEXT("Enum_FrameRate_30"), TEXT("30 FPS") },
            { TEXT("Enum_FrameRate_60"), TEXT("60 FPS") },
            { TEXT("Vmd_TargetSkeletalMesh"), TEXT("ターゲットスケルタルメッシュ") },
            { TEXT("Vmd_TargetSkeletalMesh_Desc"), TEXT("取り込むキャラクターモーションのリターゲットに使用するスケルタルメッシュ。") },
            { TEXT("Vmd_CharacterBakeRate"), TEXT("キャラクターのベークレート") },
            { TEXT("Vmd_CharacterBakeRate_Desc"), TEXT("書き出すキャラクターアニメーションシーケンスのフレームレート。") },
            { TEXT("Vmd_CameraFrameRate"), TEXT("カメラのベークレート") },
            { TEXT("Vmd_CameraFrameRate_Desc"), TEXT("書き出すカメラシーケンスのフレームレート。") },
            { TEXT("Vmd_CameraKeyframesOnly"), TEXT("カメラキーフレームのみ") },
            { TEXT("Vmd_CameraKeyframesOnly_Desc"), TEXT("VMDの元のカメラキーのみを書き込み、チャンネルごとのベジェ曲線を保持します。無効の場合は全フレームをベークします。") },
            { TEXT("Vmd_SeparateMotionAndExpression"), TEXT("モーションと表情データを分離") },
            { TEXT("Vmd_SeparateMotionAndExpression_Desc"), TEXT("骨のモーションと表情モーフデータを2つのアニメーションシーケンスに分けます。") },

            // Shared VMD export labels
            { TEXT("VmdExport_ExportButton"), TEXT("VMD を書き出す") },
            { TEXT("VmdExport_ActorTransform"), TEXT("アクタ トランスフォーム") },
            { TEXT("VmdExport_ComponentTransform"), TEXT("コンポーネント トランスフォーム") },
            { TEXT("VmdExport_BoneSocketTransform"), TEXT("ボーン / ソケット トランスフォーム") },
            { TEXT("VmdExport_LockAtExportStart"), TEXT("書き出し開始時に固定") },
            { TEXT("VmdExport_FollowEveryFrame"), TEXT("毎フレーム追従") },
            { TEXT("VmdExport_CurrentSequencerRange"), TEXT("現在の Sequencer 範囲") },
            { TEXT("VmdExport_FrameRange"), TEXT("フレーム範囲") },
            { TEXT("VmdExport_CustomRange"), TEXT("カスタム範囲") },
            { TEXT("VmdExport_CustomFrameRange"), TEXT("カスタムフレーム範囲") },
            { TEXT("VmdExport_ComponentBoneSocket"), TEXT("Component / Bone / Socket") },
            { TEXT("VmdExport_None"), TEXT("なし") },

            // Character VMD export
            { TEXT("VmdCharacterExport_SequencerDescription"), TEXT("選択した Sequencer キャラクターを編集可能な疎な MMD モーションキーへベークします。") },
            { TEXT("VmdCharacterExport_AnimationDescription"), TEXT("選択した Animation Sequence を編集可能な疎な MMD モーションキーへ変換します。") },
            { TEXT("VmdCharacterExport_Unnamed"), TEXT("名称なし") },
            { TEXT("VmdCharacterExport_Unclassified"), TEXT("[M2U] 未分類") },
            { TEXT("VmdCharacterExport_AllBones"), TEXT("[M2U] 全ボーン") },
            { TEXT("VmdCharacterExport_NoGroupData"), TEXT("このソースには利用可能な MMD Model Data / ボーングループがありません。") },
            { TEXT("VmdCharacterExport_Character"), TEXT("キャラクター") },
            { TEXT("VmdCharacterExport_SelectCharacter"), TEXT("キャラクターを選択") },
            { TEXT("VmdCharacterExport_ReferenceActor"), TEXT("基準アクタ") },
            { TEXT("VmdCharacterExport_ReferenceSource"), TEXT("基準ソース") },
            { TEXT("VmdCharacterExport_ReferenceEvaluation"), TEXT("基準評価") },
            { TEXT("VmdCharacterExport_Animation"), TEXT("アニメーション") },
            { TEXT("VmdCharacterExport_KeyGenerationAlgorithm"), TEXT("キー生成アルゴリズム") },
            { TEXT("VmdCharacterExport_Advanced"), TEXT("高度なカーブフィット") },
            { TEXT("VmdCharacterExport_PositionTolerance"), TEXT("位置許容差（cm）") },
            { TEXT("VmdCharacterExport_RotationTolerance"), TEXT("回転許容差（度）") },
            { TEXT("VmdCharacterExport_MorphTolerance"), TEXT("モーフフィット許容差") },
            { TEXT("VmdCharacterExport_MorphZeroThreshold"), TEXT("モーフゼロしきい値") },
            { TEXT("VmdCharacterExport_BoneGroups"), TEXT("出力対象のボーングループ") },
            { TEXT("VmdCharacterExport_IncludePhysicsBones"), TEXT("物理ボーンを含める") },
            { TEXT("VmdCharacterExport_ExcludePhysicsBonesTooltip"), TEXT("既定ではオフです。PMX 表示枠が選択されていても動的物理ボーンは除外されます。") },
            { TEXT("VmdCharacterExport_IncludeMorphMotion"), TEXT("モーフモーションを含める") },
            { TEXT("VmdCharacterExport_ModelData"), TEXT("Model Data: {0}") },
            { TEXT("VmdCharacterExport_ModelDataUnavailable"), TEXT("Model Data を利用できません。PMX を再インポートするかソース PMX を復元してください。") },
            { TEXT("VmdCharacterExport_CurveFittingSolver"), TEXT("カーブフィットソルバー") },
            { TEXT("VmdCharacterExport_FastLinearInterpolation"), TEXT("高速線形補間") },
            { TEXT("VmdCharacterExport_CompletePerFrameBaking"), TEXT("完全フレームベーク") },
            { TEXT("VmdCharacterExport_RedialCFitNote"), TEXT("RedialC 設計のカーブフィットを使用します。キー数を減らしつつ MMD データ要件にほぼ完璧に一致しますが、計算量が大きく書き出しに時間がかかります。") },
            { TEXT("VmdCharacterExport_StandardInterpolationNote"), TEXT("RedialC 設計の高速補間キー削減を使用します。キー数は適度で高速に書き出せますが、MMD での後編集が難しくなる場合があります。") },
            { TEXT("VmdCharacterExport_FullFramesNote"), TEXT("全フレームベークですべてのフレームにデータを記録します。データ量が多すぎて MMD で読み込めない可能性があるため、通常は推奨しません。") },
            { TEXT("VmdCharacterExport_WorkEstimate"), TEXT("計算対象のボーン数: {0}\n計算対象のフレーム数: {1}\n約 {2} 分かかる可能性があります。\n書き出しメモ: {3}") },
            { TEXT("VmdCharacterExport_EstimatedMaximumDeviation"), TEXT("推定される結果の最大偏差: {0}%") },
            { TEXT("VmdCharacterExport_ModelDataRequired"), TEXT("キャラクター VMD の書き出しには MMD Model Data が必要です。") },
            { TEXT("VmdCharacterExport_SelectBoneGroup"), TEXT("少なくとも1つのボーングループを選択してください。") },
            { TEXT("VmdCharacterExport_SelectCharacterSettings"), TEXT("有効なキャラクターと基準設定を選択してください。") },
            { TEXT("VmdCharacterExport_FileDialogTitle"), TEXT("MMD キャラクター VMD を書き出す") },
            { TEXT("VmdCharacterExport_ExportFailed"), TEXT("キャラクター VMD の書き出しに失敗しました:\n{0}") },
            { TEXT("VmdCharacterExport_Warnings"), TEXT("\n想定外ですが無視できる情報が {0} 件あります。詳細はログで確認できます。") },
            { TEXT("VmdCharacterExport_Summary"), TEXT("{0}\n\n密サンプル数: {1}\n候補ボーン: {2}\n除外した物理ボーン: {3}\n出力ボーントラック: {4}\nボーンキー: {5}\nモーフキー: {6}{7}") },
            { TEXT("VmdCharacterExport_Success"), TEXT("キャラクター VMD を書き出しました:\n{0}") },
            { TEXT("VmdCharacterExport_IncludeDisplacementBones"), TEXT("全身の移動ボーンを常に書き出す") },
            { TEXT("VmdCharacterExport_IncludeDisplacementBonesTooltip"), TEXT("ボーングループのチェックを外していても、MMD のルートと身体の移動ボーン（全ての親 / センター / グルーブ / 腰）を出力に残します。これらが無いとキャラクター全体の移動が失われます。") },
            { TEXT("VmdCharacterExport_WarningList"), TEXT("\n\n注意:\n{0}") },
            { TEXT("VmdCharacterExport_AutoIncludedDisplacementNote"), TEXT("全身の移動ボーン「{0}」は選択グループに含まれていなかったため、自動的に追加しました。") },
            { TEXT("VmdCharacterExport_ExcludedDisplacementWarning"), TEXT("全身の移動ボーンのデータが除外されました: {0}。書き出した VMD ではこのキャラクター全体の移動が失われます。「全身の移動ボーンを常に書き出す」を有効にするか、該当ボーンを含むグループを選択してください。") },
            { TEXT("VmdCharacterExport_NoTrackBoneWarning"), TEXT("{0} 本のボーンにキャラクターアニメーションのトラックが無く、基準姿勢の定数キーを書き出しました: {1}。足 IK コントローラーが含まれる場合、MMD が PMX IK を有効にすると脚が固定目標へ引かれます。") },
            { TEXT("VmdCharacterExport_StaticIkControllerWarning"), TEXT("{0} 本の足 IK / 足先 IK コントローラーが全区間で静止しています: {1}。リターゲットの MMD Authoring IK Targets が目標を生成していないか、古いベーク結果の可能性があります。MMD が PMX IK を有効にすると脚がその目標へ引かれ、足のブレ・滑り・身体のドリフトとして現れます。") },
            { TEXT("VmdCharacterExport_ToolbarTooltip"), TEXT("現在の Sequencer から MMD VMD データを書き出します。") },
            { TEXT("VmdExport_VmdOutput"), TEXT("VMD 出力") },
            { TEXT("VmdExport_CameraMotionMenu"), TEXT("カメラモーション...") },
            { TEXT("VmdExport_CameraMotionTooltip"), TEXT("現在の Camera Cut の最終結果を VMD カメラモーションとして書き出します。") },
            { TEXT("VmdExport_CharacterMotionMenu"), TEXT("キャラクターモーション...") },
            { TEXT("VmdExport_CharacterMotionTooltip"), TEXT("現在の Sequencer の Skeletal Mesh Binding を VMD キャラクターモーションへベークします。") },
            { TEXT("VmdCharacterExport_OpenSequence"), TEXT("キャラクター VMD を書き出す前に Sequencer で Level Sequence を開いてください。") },
            { TEXT("VmdCharacterExport_WindowTitle"), TEXT("M2U キャラクター VMD 書き出し") },
            { TEXT("VmdCharacterExport_PreviewMeshRequired"), TEXT("VMD を書き出す前に対応する MMD Skeletal Mesh を Animation Sequence の Preview Mesh に設定してください。") },
            { TEXT("VmdCharacterExport_AnimationWindowTitle"), TEXT("M2U Animation Sequence VMD 書き出し") },
            { TEXT("VmdCharacterExport_ContentMenuLabel"), TEXT("モーション VMD を書き出す...") },
            { TEXT("VmdCharacterExport_ContentMenuTooltip"), TEXT("この Animation Sequence を MMD キャラクターモーションとして書き出します。") },
            { TEXT("VmdCharacterExport_SelectOneAnimationSequence"), TEXT("書き出す Animation Sequence を1つ選択してください。") },
            { TEXT("VmdCharacterExport_BakeSequencerProgress"), TEXT("VMD 出力向けにシーケンサー キャラクターをベークしています...") },
            { TEXT("VmdCharacterExport_SampleAnimationProgress"), TEXT("VMD 出力向けに Animation Sequence をサンプリングしています...") },
            { TEXT("VmdCharacterExport_Cancelled"), TEXT("キャラクター VMD の出力がキャンセルされました。") },
            { TEXT("VmdCharacterExport_AnimationCancelled"), TEXT("Animation Sequence VMD の出力がキャンセルされました。") },

            // Camera VMD export
            { TEXT("VmdCameraExport_Description"), TEXT("現在の Sequencer Camera Cut の最終結果を、編集可能な疎な MMD カメラキーへコンパイルします。") },
            { TEXT("VmdCameraExport_NoneManual"), TEXT("未選択（座標を手動入力）") },
            { TEXT("VmdCameraExport_GenericDistance"), TEXT("汎用カメラ距離（MMD 単位）") },
            { TEXT("VmdCameraExport_PositionTolerance"), TEXT("位置許容差（cm）") },
            { TEXT("VmdCameraExport_RotationTolerance"), TEXT("回転許容差（度）") },
            { TEXT("VmdCameraExport_ViewAngleTolerance"), TEXT("画角許容差（度）") },
            { TEXT("VmdCameraExport_Sequence"), TEXT("シーケンス") },
            { TEXT("VmdCameraExport_OriginBinding"), TEXT("カメラ原点 Binding") },
            { TEXT("VmdCameraExport_ManualOrigin"), TEXT("手動原点（cm）") },
            { TEXT("VmdCameraExport_OriginSource"), TEXT("原点ソース") },
            { TEXT("VmdCameraExport_OriginEvaluation"), TEXT("原点評価") },
            { TEXT("VmdCameraExport_Advanced"), TEXT("詳細設定") },
            { TEXT("VmdCameraExport_SelectSettings"), TEXT("有効なシーケンスと書き出し設定を選択してください。") },
            { TEXT("VmdCameraExport_FileDialogTitle"), TEXT("MMD カメラ VMD を書き出す") },
            { TEXT("VmdCameraExport_ExportFailed"), TEXT("カメラ VMD の書き出しに失敗しました：\n{0}") },
            { TEXT("VmdCameraExport_WarningsLabel"), TEXT("\n警告:") },
            { TEXT("VmdCameraExport_Summary"), TEXT("{0}\n\n密サンプル数: {1}\nショット数: {2}\n疎なVMDキー数: {3}\n最大位置誤差: {4} cm\n最大回転誤差: {5} 度\n最大画角誤差: {6} 度{7}") },
            { TEXT("VmdCameraExport_Success"), TEXT("カメラ VMD を書き出しました：\n{0}") },
            { TEXT("VmdCameraExport_ToolbarTooltip"), TEXT("現在の Camera Cut トラックを疎な MMD カメラ VMD キーへコンパイルします。") },
            { TEXT("VmdCameraExport_OpenSequence"), TEXT("カメラ VMD を書き出す前に Sequencer で Level Sequence を開いてください。") },
            { TEXT("VmdCameraExport_WindowTitle"), TEXT("M2U カメラ VMD 書き出し") },
            { TEXT("VmdCameraExport_BindingNotResolvedAtTime"), TEXT("選択されたカメラ原点バインディングは現在の Sequencer 時間で解決できません") },
            { TEXT("VmdCameraExport_OriginUnresolved"), TEXT("要求されたカメラ原点のアクタ、コンポーネント、ボーン、ソケットを解決できません") },
            { TEXT("VmdCameraExport_OverlappingCameraSections"), TEXT("VMD カメラ出力ではシーケンスフレーム {0} の重複する Camera Cut セクションはサポートされていません") },
            { TEXT("VmdCameraExport_NoActiveCamera"), TEXT("Camera Cut トラックにシーケンスフレーム {0} のアクティブなカメラがありません") },
            { TEXT("VmdCameraExport_PlaybackRangeFinite"), TEXT("Level Sequence の再生範囲には有限の開始フレームと終了フレームが必要です") },
            { TEXT("VmdCameraExport_PlaybackRangeEmpty"), TEXT("Level Sequence の再生範囲が空です") },
            { TEXT("VmdCameraExport_CustomStartOutOfRange"), TEXT("カスタム開始フレーム {0} は読み取り可能な Sequencer 範囲 [{1}, {2}] の外側です") },
            { TEXT("VmdCameraExport_CustomEndOutOfRange"), TEXT("カスタム終了フレーム {0} は開始フレーム {1} と Sequencer フレーム {2} の間である必要があります") },
            { TEXT("VmdCameraExport_CustomRangeEmpty"), TEXT("カスタム フレーム範囲が空です") },
            { TEXT("VmdCameraExport_SequenceNotOpen"), TEXT("カメラ VMD の出力には対象の Level Sequence が Sequencer で開かれている必要があります") },
            { TEXT("VmdCameraExport_InvalidOutputPath"), TEXT("カメラ VMD の出力パスは .vmd で終わる必要があります") },
            { TEXT("VmdCameraExport_NoMovieScene"), TEXT("Level Sequence に MovieScene がありません") },
            { TEXT("VmdCameraExport_NoCameraCutTrack"), TEXT("Level Sequence にカメラセクションを含む Camera Cut トラックがありません") },
            { TEXT("VmdCameraExport_BakingProgress"), TEXT("VMD 出力向けにシーケンサー カメラをベークしています...") },
            { TEXT("VmdCameraExport_Cancelled"), TEXT("カメラ VMD の書き出しがキャンセルされました") },
            { TEXT("VmdCameraExport_CameraBindingNoCamera"), TEXT("Camera Cut バインディングは VMD フレーム {0} でカメラに解決できません") },
            { TEXT("VmdCameraExport_GenericDistanceWarning"), TEXT("一部のカメラは、完全な M2U カメラリグの距離を取得できないため、決定論的な汎用ターゲット/距離再構成を使用しています。") }
        };
        return Table;
    }

    const FMMDStringTable& GetTable(EMMDPanelLanguage Language)
    {
        switch (Language)
        {
        case EMMDPanelLanguage::SimplifiedChinese:
            return GetSimplifiedChineseTable();
        case EMMDPanelLanguage::Japanese:
            return GetJapaneseTable();
        case EMMDPanelLanguage::English:
        default:
            return GetEnglishTable();
        }
    }

    FString FindString(FName Id, EMMDPanelLanguage Language)
    {
        if (const TCHAR* const* Found = GetTable(Language).Find(Id))
        {
            return *Found;
        }

        if (const TCHAR* const* Found = GetEnglishTable().Find(Id))
        {
            return *Found;
        }
        // Last resort: echo the id so missing keys stay visible.
        return Id.ToString();
    }

    FString FindString(FName Id)
    {
        return FindString(Id, ResolveEditorLanguage());
    }
}

namespace MMDLoc
{
    FText Text(FName Id)
    {
        return FText::FromString(FindString(Id));
    }

    FString String(FName Id)
    {
        return FindString(Id);
    }

    FString StringForCulture(FName Id, const FString& CultureName)
    {
        return FindString(Id, ResolveLanguage(CultureName));
    }

    TArray<FName> GetStringIds()
    {
        TSet<FName> IdSet;
        for (const TPair<FName, const TCHAR*>& Pair : GetEnglishTable()) IdSet.Add(Pair.Key);
        for (const TPair<FName, const TCHAR*>& Pair : GetSimplifiedChineseTable()) IdSet.Add(Pair.Key);
        for (const TPair<FName, const TCHAR*>& Pair : GetJapaneseTable()) IdSet.Add(Pair.Key);

        TArray<FName> Ids;
        for (const FName& Id : IdSet) Ids.Add(Id);
        Ids.Sort([](const FName& A, const FName& B)
        {
            return A.ToString() < B.ToString();
        });
        return Ids;
    }

    bool HasStringForCulture(FName Id, const FString& CultureName)
    {
        const TCHAR* const* Found = GetTable(ResolveLanguage(CultureName)).Find(Id);
        return Found != nullptr && *Found != nullptr && **Found != 0;
    }
}
