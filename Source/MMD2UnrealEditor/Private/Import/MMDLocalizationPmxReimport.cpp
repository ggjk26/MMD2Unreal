#include "Import/MMDLocalization.h"

#include "Internationalization/Culture.h"
#include "Internationalization/Internationalization.h"

namespace
{
enum class EPmxReimportLanguage : uint8
{
    English,
    SimplifiedChinese,
    Japanese
};

EPmxReimportLanguage ResolveLanguage(const FString& CultureName)
{
    if (CultureName.StartsWith(TEXT("zh"))) return EPmxReimportLanguage::SimplifiedChinese;
    if (CultureName.StartsWith(TEXT("ja"))) return EPmxReimportLanguage::Japanese;
    return EPmxReimportLanguage::English;
}

using FReimportStringTable = TMap<FName, const TCHAR*>;

const FReimportStringTable& EnglishTable()
{
    static const FReimportStringTable Table = {
        { TEXT("PmxReimportConflictMessage"), TEXT("A PMX with the same name already exists. MMD2Unreal will open a second dialog where you can choose which generated assets are replaced. Skeletal Mesh and compatible Skeleton data are refreshed as one core transaction while preserving the existing Skeleton asset identity.") },
        { TEXT("PmxReimportButton"), TEXT("Reimport PMX Model") },
        { TEXT("PmxReimportOptionsTitle"), TEXT("PMX Reimport Options") },
        { TEXT("PmxReimportSkeletonBlockedTitle"), TEXT("PMX Reimport Blocked") },
        { TEXT("PmxReimportSkeletonBlockedMessage"), TEXT("The new PMX changes the existing model's skeleton structure, so MMD2Unreal stopped this Reimport before writing any assets.\n\nYour existing Skeletal Mesh, Skeleton, animations, and generated assets were not modified.\n\nDetected change:\n{0}\n\nNormal Reimport does not remove, rename, or reparent existing bones because that could invalidate dependent assets. If this skeleton change is intentional, import the PMX as a new model instead.") },
        { TEXT("PmxReimportOptionsMessage"), TEXT("Choose which generated assets may be refreshed. Skeletal Mesh plus compatible Skeleton synchronization is selected by default. The Skeleton UObject/path is preserved; destructive bone removal, rename, or reparenting is refused. Every unchecked companion asset is left at its original path and is not rebuilt, renamed, compiled, saved, or deleted.") },
        { TEXT("PmxReimportOverwriteMeshSkeleton"), TEXT("Overwrite Skeletal Mesh + synchronize Skeleton") },
        { TEXT("PmxReimportOverwriteMaterials"), TEXT("Overwrite existing materials and textures") },
        { TEXT("PmxReimportOverwritePhysics"), TEXT("Overwrite existing PhysicsAsset") },
        { TEXT("PmxReimportOverwritePostProcess"), TEXT("Overwrite existing Post Process AnimBP") },
        { TEXT("PmxHandAntiClipping"), TEXT("Arm Constraint Correction") },
        { TEXT("PmxHandAntiClippingDesc"), TEXT("Correct the generated arm constraints to reduce penetration into the torso, neck, head, or the opposite arm. This controls the generated post-process node Alpha and is enabled by default.") },
        { TEXT("PmxReimportHandAntiClipping"), TEXT("Arm Constraint Correction") },
        { TEXT("PmxReimportAllowWorldCollision"), TEXT("Allow World Collision on regenerated Kawaii Physics nodes") },
        { TEXT("PmxReimportOverwriteIKRig"), TEXT("Overwrite existing IK Rig / IK Retargeter") },
        { TEXT("PmxReimportOverwriteControlRigs"), TEXT("Overwrite existing Control Rigs (CR / CRMMD)") },
        { TEXT("PmxReimportProceedButton"), TEXT("Reimport") }
    };
    return Table;
}

const FReimportStringTable& ChineseTable()
{
    static const FReimportStringTable Table = {
        { TEXT("PmxReimportConflictMessage"), TEXT("同名 PMX 已存在。MMD2Unreal 会继续弹出重新导入选项窗口，由使用者决定哪些生成资产允许被覆盖。骨骼网格体与兼容的 Skeleton 数据会作为一个核心事务同步刷新，但不会替换现有 Skeleton 资产身份。") },
        { TEXT("PmxReimportButton"), TEXT("重新导入PMX模型") },
        { TEXT("PmxReimportOptionsTitle"), TEXT("PMX 重新导入选项") },
        { TEXT("PmxReimportSkeletonBlockedTitle"), TEXT("PMX 重新导入已阻止") },
        { TEXT("PmxReimportSkeletonBlockedMessage"), TEXT("检测到新的 PMX 修改了现有模型的骨骼结构，因此 MMD2Unreal 已在写入任何资产之前停止本次重新导入。\n\n现有骨骼网格体、Skeleton、动画和生成资产均未被修改。\n\n检测到的变化：\n{0}\n\n普通重新导入不会删除、重命名现有骨骼或修改其父级关系，因为这可能使依赖资产失效。如果这是有意的骨架结构修改，请将该 PMX 作为新模型导入。") },
        { TEXT("PmxReimportOptionsMessage"), TEXT("选择本次允许刷新的生成资产。骨骼网格体与兼容 Skeleton 同步默认勾选；Skeleton UObject 与路径保持不变，删除、重命名、改父级等破坏性骨架变化会被拒绝。每个未勾选的附属资产都会保持原路径，不会被重建、改名、编译、保存或删除。") },
        { TEXT("PmxReimportOverwriteMeshSkeleton"), TEXT("覆盖骨骼网格体并同步 Skeleton") },
        { TEXT("PmxReimportOverwriteMaterials"), TEXT("覆盖已有材质与纹理") },
        { TEXT("PmxReimportOverwritePhysics"), TEXT("覆盖已有 PhysicsAsset") },
        { TEXT("PmxReimportOverwritePostProcess"), TEXT("覆盖已有 Post Process AnimBP") },
        { TEXT("PmxHandAntiClipping"), TEXT("手臂约束修正") },
        { TEXT("PmxHandAntiClippingDesc"), TEXT("修正生成的手臂约束，减少手臂和手部穿过躯干、颈部、头部或另一侧手臂的情况。该选项控制生成的后处理节点 Alpha，默认开启。") },
        { TEXT("PmxReimportHandAntiClipping"), TEXT("手臂约束修正") },
        { TEXT("PmxReimportAllowWorldCollision"), TEXT("重建 Kawaii Physics 节点时启用世界碰撞") },
        { TEXT("PmxReimportOverwriteIKRig"), TEXT("覆盖已有 IK Rig / IK Retargeter") },
        { TEXT("PmxReimportOverwriteControlRigs"), TEXT("覆盖已有 Control Rig（CR / CRMMD）") },
        { TEXT("PmxReimportProceedButton"), TEXT("重新导入") }
    };
    return Table;
}

const FReimportStringTable& JapaneseTable()
{
    static const FReimportStringTable Table = {
        { TEXT("PmxReimportConflictMessage"), TEXT("同名の PMX がすでに存在します。MMD2Unreal は次のダイアログで、どの生成アセットを上書きするか選択できます。Skeletal Mesh と互換性のある Skeleton データは一つのコアトランザクションとして同期更新され、既存 Skeleton アセットの識別子は維持されます。") },
        { TEXT("PmxReimportButton"), TEXT("PMXモデルを再インポート") },
        { TEXT("PmxReimportOptionsTitle"), TEXT("PMX 再インポートオプション") },
        { TEXT("PmxReimportSkeletonBlockedTitle"), TEXT("PMX 再インポートを停止しました") },
        { TEXT("PmxReimportSkeletonBlockedMessage"), TEXT("新しい PMX で既存モデルのスケルトン構造が変更されているため、MMD2Unreal はアセットへ書き込む前に今回の再インポートを停止しました。\n\n既存の Skeletal Mesh、Skeleton、アニメーション、生成アセットは変更されていません。\n\n検出された変更：\n{0}\n\n通常の再インポートでは、依存アセットが無効になる可能性を避けるため、既存ボーンの削除、名前変更、親変更は行いません。このスケルトン変更が意図したものである場合は、PMX を新しいモデルとしてインポートしてください。") },
        { TEXT("PmxReimportOptionsMessage"), TEXT("今回更新を許可する生成アセットを選択します。Skeletal Mesh と互換性のある Skeleton 同期は既定で選択されます。Skeleton の UObject とパスは維持され、既存ボーンの削除、名前変更、親変更など破壊的な変更は拒否されます。チェックを外した付随アセットは元のパスに保持され、再生成、名前変更、コンパイル、保存、削除されません。") },
        { TEXT("PmxReimportOverwriteMeshSkeleton"), TEXT("Skeletal Mesh を上書きして Skeleton を同期") },
        { TEXT("PmxReimportOverwriteMaterials"), TEXT("既存のマテリアルとテクスチャを上書き") },
        { TEXT("PmxReimportOverwritePhysics"), TEXT("既存の PhysicsAsset を上書き") },
        { TEXT("PmxReimportOverwritePostProcess"), TEXT("既存の Post Process AnimBP を上書き") },
        { TEXT("PmxHandAntiClipping"), TEXT("腕の拘束補正") },
        { TEXT("PmxHandAntiClippingDesc"), TEXT("生成された腕の拘束を補正し、腕や手が胴体、首、頭部、または反対側の腕を貫通するのを抑えます。生成されるポストプロセスノードの Alpha を制御し、既定で有効です。") },
        { TEXT("PmxReimportHandAntiClipping"), TEXT("腕の拘束補正") },
        { TEXT("PmxReimportAllowWorldCollision"), TEXT("Kawaii Physics ノードの再生成時にワールドコリジョンを有効化") },
        { TEXT("PmxReimportOverwriteIKRig"), TEXT("既存の IK Rig / IK Retargeter を上書き") },
        { TEXT("PmxReimportOverwriteControlRigs"), TEXT("既存の Control Rig（CR / CRMMD）を上書き") },
        { TEXT("PmxReimportProceedButton"), TEXT("再インポート") }
    };
    return Table;
}

const FReimportStringTable& TableForCulture(const FString& CultureName)
{
    switch (ResolveLanguage(CultureName))
    {
    case EPmxReimportLanguage::SimplifiedChinese: return ChineseTable();
    case EPmxReimportLanguage::Japanese: return JapaneseTable();
    default: return EnglishTable();
    }
}
}

namespace MMDLoc
{
FString PmxReimportStringForCulture(FName Id, const FString& CultureName)
{
    if (const TCHAR* const* Value = TableForCulture(CultureName).Find(Id)) return FString(*Value);
    if (const TCHAR* const* Fallback = EnglishTable().Find(Id)) return FString(*Fallback);
    return Id.ToString();
}

FString PmxReimportString(FName Id)
{
    return PmxReimportStringForCulture(Id, FInternationalization::Get().GetCurrentCulture()->GetName());
}

FText PmxReimportText(FName Id)
{
    return FText::FromString(PmxReimportString(Id));
}

TArray<FName> GetPmxReimportStringIds()
{
    TSet<FName> Ids;
    for (const TPair<FName, const TCHAR*>& Pair : EnglishTable()) Ids.Add(Pair.Key);
    for (const TPair<FName, const TCHAR*>& Pair : ChineseTable()) Ids.Add(Pair.Key);
    for (const TPair<FName, const TCHAR*>& Pair : JapaneseTable()) Ids.Add(Pair.Key);
    return Ids.Array();
}

bool HasPmxReimportStringForCulture(FName Id, const FString& CultureName)
{
    return TableForCulture(CultureName).Contains(Id);
}
}
