# UE 5.9 兼容性审计

**仅静态检查通过，未验证 UBT**。本轮以 MMD2Unreal 的 `c66de6f3` 为基础。所附 Win64 日志第 3639 行是失败结果，共有 36 条编译错误和 34 条编译器警告。第 3209、3362、3504 行附近仍能看到修复前的源码。日志没有给出插件提交号，不能作为当前修订的构建结果。

## 残留符号清单

以下旧名称仅用于迁移记录。全仓 269 个跟踪文件按字面量搜索，并对 `Source/` 下全部 174 个文件进行跨行规则检查，覆盖 96 个 cpp、76 个 h 和 2 个 Build.cs。源文件共 7 处明确保留，违规 0 处。下表中的 `E/` 代表 `Source/MMD2UnrealEditor/`，`C/` 代表 `Source/MMD2UnrealCore/`。行号对应本次提交。

|符号|Source 中的命中|处理方式|
|---|---|---|
|`LODThreshold`|`E/Private/Commandlets/MMDPluginSmokeCommandlet.cpp` 98|上一行注明 UE59-REDIRECT。只将旧序列化名称传给引擎查询重定向，访问旧成员 0 处。新字段为 `MaxLOD`。|
|`GetSupportsControls()`|`E/Private/Tests/MMDControlRigPersistenceTests.cpp` 298、314|只读测试，写入用 `SetSupportsControls(bool)`。|
|`GetExposesAnimatableControls()`|同文件 301、317|只读测试，写入用 `SetExposesAnimatableControls(bool)`。|
|`GetSupportsInversion()`|同文件 304、320|只读测试，写入用 `SetSupportsInversion(bool)`。|
|`KawaiiPhysicsSyncBone.generated.h`|0|通过已加载的原生类型和反射访问，第三方生成头无需放进本插件。|
|`FEditorDelegates::OnAssetPostImport`、`FEditorDelegates::OnAssetReimport`|均为 0|由 `UImportSubsystem` 注册和解绑。|
|`GetControls()`、`FRigControlElement::Settings`|均为 0|存储顺序用 `GetControlElements()`，设置快照用 `MakeControlSettings`。|
|KawaiiPhysics 原生头直接包含|0|使用 `FKawaiiNodeView`，保留插件运行时依赖。|

六个读取点逐行标有 UE59-READ-ONLY。另查所有无参 Getter 赋值，只余 `E/Private/Import/MMDControlRigBuilder.cpp` 594 和 `E/Private/Import/MMDControlRigFaceLayout.cpp` 251。两处均为 `GetSourceHierarchyImport()` 返回的可写软引用，已注释。

非 Source 命中仅用于说明与检查。本文第 11–17、32 行列出旧名称及其出处，`Docs/UE5.9-Port.md` 57 说明生成头缺失，`Scripts/audit_ue59.py` 11–20 是禁用规则，73、74、76、89 是第三方头文件核对项。`Scripts/tests/test_build_ue59_plugin.py` 117 的跨行委托是明确标注的反例。全仓检索不包含外部引擎、第三方 SDK 和构建目录。

## 核对依据

直接读取 [UE 源码 f899a044](https://github.com/ggjk26/UnrealEngine/tree/f899a0448809228953d452f6e66a8b40454bc2e5/Engine) 的 `Build/Build.version`，版本为 5.9.0。下列路径以该提交为准。查阅引擎仓库需要相应权限。

- [IKRetargetOps.h 94–137](https://github.com/ggjk26/UnrealEngine/blob/f899a0448809228953d452f6e66a8b40454bc2e5/Engine/Plugins/Animation/IKRig/Source/IKRig/Public/Retargeter/IKRetargetOps.h#L94-L137) 与 [DefaultIKRig.ini 第 7 行](https://github.com/ggjk26/UnrealEngine/blob/f899a0448809228953d452f6e66a8b40454bc2e5/Engine/Plugins/Animation/IKRig/Config/DefaultIKRig.ini#L7) 确认只有 `MaxLOD` 继承旧值。三个字段都是 `int32`，基类默认均为 `INDEX_NONE`（−1），表示该边界无限制。派生类没有重复字段或覆盖默认值的构造函数。
- [IKRetargetProcessor.cpp 1477–1505](https://github.com/ggjk26/UnrealEngine/blob/f899a0448809228953d452f6e66a8b40454bc2e5/Engine/Plugins/Animation/IKRig/Source/IKRig/Private/Retargeter/IKRetargetProcessor.cpp#L1477-L1505) 分开判断网格 LOD 和质量档位。未提供网格 LOD 时按 0 处理，`MaxLOD=2` 允许 0–2，3 以上跳过。质量档位由资产策略选取网格、可伸缩性或二者较高或较低质量，0 最高。`MinTier=1, MaxTier=2` 只允许 1、2。两个条件必须同时通过。
- `IKRetargetProfile.cpp` 33–71、164–184 和 `IKRetargetOps.cpp` 612–635 区分初始化前的完整属性复制与运行时的虚函数复制。八个设置结构均以 `UPROPERTY()` 保存在对应 Op 中。保持引擎属性重定向，不重复注册，不把旧值写入两个档位。插件没有需要单独转换的同名自定义序列化数据。新格式序列化往返和重定向查询不能替代真实旧资产加载。
- `ControlRigBlueprintLegacy.h` 54–55、65–69 与 `ControlRigBlueprintGeneratedClass.h` 89–94、100 确认三组读取均按值返回 `bool`，写入均为 `void Set…(bool)`，源层级导入返回 `TSoftObjectPtr<UObject>&`。`RigHierarchy.h` 1425–1443、4996 确认存储顺序和控制设置接口。`ImportSubsystem.h` 50–52、67–68 确认回调参数分别为 `UFactory*, UObject*` 与 `UObject*`。
- [KawaiiPhysics 1.22.1 源码 5a2d0c21](https://github.com/pafuhana1213/KawaiiPhysics/tree/5a2d0c217b445279f5a3c0ed51bb1b1200b7d858/Source) 的 `KawaiiPhysicsSyncBone.h` 6 依赖 UHT 生成头。图节点头 21 行的 `Node` 是原生动画结构。动画节点头 213–227、299–322、453、510、657–673、692–715、873 核对了根骨、模拟空间、物理参数、曲线、约束、重力和碰撞。`KawaiiPhysicsTypes.h` 13、17、165、265–315 核对了枚举、附加根骨和六个浮点量。`KawaiiPhysicsBoneConstraintTypes.h` 36–55 与 `KawaiiPhysicsBoneConstraintsDataAsset.h` 29–48、90、100 确认节点端 `Bone1/2` 与资产端 `BoneReference1/2` 的区别，以及预览骨架为软引用。

## 本轮逐文件修改

|文件|具体变更|
|---|---|
|`C/Private/PMX/MMDRetargetRuntimeSettings.h`|三项类型断言，注明独立边界、无限制值与缓存保留。|
|`C/Public/PMX/MMDPmxExpressionData.h`|为表情骨偏移、表情引用和表情结构补上 Core 导出宏。|
|`E/MMD2UnrealEditor.Build.cs`|公开工厂头所需的 UnrealEd 改为公开依赖，删除重复的 AnimGraphRuntime，补上私有 PhysicsCore。|
|`E/Public/Import/MMDImportData.h`|为导入 IK 链节、骨骼和变形结构补上 Editor 导出宏。|
|`E/Public/Model/MMDModelData.h`|为模型骨骼、骨组、自定义骨组和变形结构补上 Editor 导出宏。|
|`E/Private/Import/MMDControlRigBuilder.cpp`|标注源网格软引用的可写返回类型。|
|`E/Private/Import/MMDControlRigFaceLayout.cpp`|标注生成类同步软引用的依据，复核两组 Setter。|
|`E/Private/Tests/MMDControlRigPersistenceTests.cpp`|改为按存储顺序直接枚举控件，保留空指针断言，明确标记六个持久化读取点。|
|`E/Private/Tests/MMDRetargetRuntimeSettingsTests.cpp`|覆盖八种 Op 的运行时、初始化前、边界包含和清除限制。|
|`E/Private/Commandlets/MMDPluginSmokeCommandlet.cpp`|查询旧属性重定向，检查八种设置默认值、复制、UE 反射序列化往返、档位区间及重置。|
|`Scripts/audit_ue59.py`|新增全目录扫描、行号和替换建议、限定位置的例外及本机引擎与物理插件核对。|
|`Scripts/build_ue59_plugin.py`|在 UAT 之前执行审计，结果写入 `logs/ue59-audit.log`。源代码违规即失败。二进制安装可能没有完整第三方源码，头文件缺失或文本不匹配会显示 UNVERIFIED。|
|`Scripts/tests/test_build_ue59_plugin.py`|加入反例、模块依赖、公开反射类型导出、8 组声明与复制及测试覆盖检查。|
|`Docs/UE5.9-Audit.md`|记录本次证据、命中、修改和验证边界。|

另核对 `C/MMD2UnrealCore.Build.cs`，已公开依赖 IKRig 和 AnimGraphRuntime，无需引入编辑器模块。两个 Public 目录共 53 个 UCLASS 或 USTRUCT 声明均有相应模块导出宏。私有命令行测试类仅在编辑器模块内注册。

## 旧日志对应的修复位置

这些改动在本轮之前已进入移植分支。旧行号取自修复前源文件，用于辨认旧副本。`C/Private/PMX/` 下八处运行时复制均调用 `MMD::CopyRetargetRuntimeFlags`，保留各 Op 自己的可变参数和已初始化的绑定。

|文件|旧行号 → 当前行号|
|---|---|
|`MMDMannyFingerAnchorOp.cpp`|87 → 87|
|`MMDPmxArmRetargetOp.cpp`|19 → 19|
|`MMDPmxAuthoringIkTargetsOp.cpp`|186 → 186|
|`MMDPmxRetargetLocalFollowOp.cpp`|10 → 10|
|`MMDPmxSourcePoseBakeOp.cpp`|16 → 16|
|`MMDPmxVirtualHipsOp.cpp`|26、97 → 26、95，包含 SpineSpace|
|`MMDPmxVirtualWaistOp.cpp`|13 → 13|

下表相对 `E/Private/`。

|文件|旧位置与现处理|
|---|---|
|`Tests/MMDRetargetRuntimeSettingsTests.cpp`|24、33、45、54、81、90 → 65、76、94、103、132、141，更新赋值和断言，消除无效成员导致的连带重载错误。|
|`Import/MMDControlRigFaceLayout.cpp`|240–242、247–249 两组写入改用 Setter，209 读取层级设置。|
|`Editor/MMDFaceControlPanelVisualizer.cpp`|123、125 → 123，从层级读取显示名。|
|`Tests/MMDControlRigPersistenceTests.cpp`|182、184、186 → 184、187–190，枚举控件并读取形状设置。|
|`Tests/MMDEditorImportTests.cpp`|1679、1699、1721、1732、1743、1818、1864–1872、1885–1886、2217、2219、2255–2257 改为层级设置快照，颜色按值保存。|
|`Import/MMDPmxFinalizeProgress.cpp`|572、577、590、595 → 579、584、613、614，通过子系统注册和移除导入、重导入回调。|
|`Import/MMDPmxPostProcessRepair.cpp`|527、543 → 533、565，同步迁移导入回调。|
|`Import/MMDKawaiiNodeView.h`、`Import/MMDKawaiiNodeView.cpp`|去除头文件 3–4 的第三方包含，通过反射核对原生类、属性和数组元素，映射约束资产。|
|`Import/MMDArmAntiClippingBuilder.cpp`、`Import/MMDArmConstraintCorrectionAssetFinalizer.cpp`、`Import/MMDGeneratedPostProcessLayout.cpp`|原 8、11、5 行直接包含移除，分别在 1105、150、58 检查原生图节点类。|
|`Import/MMDPmxPostProcessBuilder.cpp`、`Tests/MMDV2ImportTests.cpp`|原 13、11 行间接引入第三方头，目前使用反射视图构建和测试附加根骨、约束与缓存。|
|`Tests/MMDBidirectionalRetargetTests.cpp`、`Tests/MMDFingerRotationRegressionTests.cpp`、`Tests/MMDReverseArmIkRegressionTests.cpp`|249、366 和另两文件的 152、155 改用 float 时间步，避免隐式窄化。|

## 复现与待验证风险

`python -B -m unittest discover -s Scripts/tests -v` 的 14 项主机测试通过。以下严格检查在上述引擎与第三方实际文件上通过，不执行 C++。省略两个目录参数时只检查 Source。

```powershell
python Scripts/audit_ue59.py --engine-root "$env:UE59_ROOT" --kawaii-root "$env:UE59_ROOT\Engine\Plugins\Marketplace\KawaiiPhysics" --strict-headers
```

1. Windows 上应从当前分支的干净副本运行 `python Scripts/build_ue59_plugin.py --bootstrap-kawaii`。旧日志路径指向 `Dist/MMD2Unreal/HostProject`，避免把这个临时目录当作新源码。核实 Win64 编辑器及运行时模块的 UHT、UBT 编译和跨模块链接。日志第 3152 行另有引擎 Fab 的依赖警告，本插件未改动 Fab。
2. 验证实际 BuildId 匹配、原生 Kawaii 模块加载、反射布局、约束缓存及纯蓝图项目命令行测试。脚本在成功后才生成 `Dist/UE5.9/package/MMD2Unreal`。运行时仍需同引擎版本的 KawaiiPhysics。Windows 作业需要配置 `UE59_RUNNER`。
3. 在编辑器执行 `MMD2Unreal.V2.RetargetRuntimeSettings`，用保存过 LOD 上限的旧资产验证迁移、重存和再次加载。确认真实网格在上限与下一档的行为、不同质量策略以及 Control Rig 保存重启后 Sequencer 的发现和反解。
4. 用真实 PMX、VMD 测试导入、重导入、物理模拟和项目打包。静态匹配不证明这些运行路径已成功。
