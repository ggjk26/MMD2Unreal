# Unreal Engine 5.9 Win64 — build and install (preview)

本分支目标：UE 5.9 Win64 **普通蓝图项目可直接安装的已编译插件**。保留原版的 PMX/VMD、SDEF、表情、Control Rig 和 KawaiiPhysics 工作流。此处是预览移植分支；只有 Actions 中的编译及加载检查成功后，才存在已验证的二进制产物。

## 使用者：安装到普通工程（无需 C++ 项目）

1. 在 GitHub Actions 的成功构建中下载 `MMD2Unreal-UE5.9-Win64-<commit>`。
2. 将压缩包里的 `MMD2Unreal` 文件夹复制到项目的 `Plugins/MMD2Unreal`（与 .uproject 同级的 Plugins 下）。
3. 安装 [KawaiiPhysics 1.22.1 的官方 UE5.9 Win64 二进制包](https://github.com/pafuhana1213/KawaiiPhysics/releases/tag/20261213-v1.22.1) 到项目的 `Plugins/KawaiiPhysics`，或者安装到相同引擎。它是必需的物理依赖；VRM4U 仍是可选插件。
4. 使用产物对应的 UE5.9 引擎版本及 BuildId 打开工程，并在 Plugins 面板中启用 MMD2Unreal 和 KawaiiPhysics；重启编辑器。

```text
MyProject/
  MyProject.uproject
  Plugins/
    MMD2Unreal/
      MMD2Unreal.uplugin
      Binaries/Win64/
      Content/
      Config/
      Source/                # UAT 自带的规则/源文件，不是工程 C++ 模块
      Intermediate/          # 如 UAT 生成预编译文件，则保留
      LICENSE
      BuildInfo.json
    KawaiiPhysics/
      KawaiiPhysics.uplugin
      Binaries/Win64/
      ...
```

产物中不包含构建时临时使用的 .uproject、C++ 项目或 UE 引擎文件。不要从旧版本复制 DLL，不要手改 .modules 的 BuildId。若使用自编译引擎或不同补丁版，必须使用对应引擎重新构建。蓝图项目编辑器的加载验证不等同于打包游戏验证。

## 维护者：配置 GitHub Actions（首次一次性准备）

普通 GitHub 托管的 Windows runner 不自带 UE5.9。请准备一台独立的 Windows x64 构建机，已安装合法 UE5.9、Visual Studio 2022 C++ 工具链、Windows SDK，以及 Python 3.12（或可用 actions/setup-python 安装）。不要使用存有个人资料或其他敏感项目的日常机器作为公开仓库的长期自托管 runner。

- 在 GitHub 仓库 Settings → Actions → Runners 注册自托管 Windows x64 runner，并设置专用 label（例如 `ue59`）。
- Settings → Secrets and variables → Actions → Variables 中设置 `UE59_RUNNER=ue59`。
- 设置 `UE59_ROOT` 为该机器 UE5.9 根目录；未设置时依次检查 %ProgramFiles%\Epic Games\UE_5.9 和 %USERPROFILE%\Epic Games\UE_5.9。
- 构建只在可信的移植分支/main 的 push 或手动运行上启动；公开 PR 只进行静态测试。工作流合并到默认分支后可通过 Actions 手动运行。
- Runner 需要访问 GitHub 官方 KawaiiPhysics release，以及 UE 安装目录的写权限（仅当需要临时安装依赖时）。如果 KawaiiPhysics 已在 Engine/Plugins 下存在，脚本不会替换它，而是检查 1.22.1、实际 BuildId 和模块 DLL。若未安装则自动下载经过 SHA-256 校验的官方 5.9 二进制包，临时安装并在结束后删除。不同 BuildId 时失败，不伪造兼容性；请先为当前引擎编译 KawaiiPhysics 后再重试。

本地在插件源码根目录打开 PowerShell 后执行下列命令。GitHub 下载的源码 ZIP 解压后也可使用，此时 BuildInfo.json 的 revision 为 null。

```powershell
python Scripts/build_ue59_plugin.py
# 自定义路径可加 --engine-root 'D:\Epic Games\UE_5.9'
# 仅当构建机允许临时安装官方依赖时，添加 --bootstrap-kawaii
```

成功后输出 `Dist/UE5.9/package/MMD2Unreal/`。再次运行前移除上一轮的 package 文件夹。编译与加载日志保留于 `Dist/UE5.9/logs/`。Actions 将独立上传插件和日志；如果编译或加载检查失败，不会上传伪装成成功的插件包。

## UE 5.9 编译兼容性

- 重定向运行时设置使用 `MaxLOD`、`MinTier`、`MaxTier`。保留每个操作的骨骼缓存和专用参数。
- Control Rig 资产和生成类同时调用 setter 写入 Sequencer 发现标记。控件属性通过层级读取，导入通知使用 UImportSubsystem。
- UE 5.9 的部分 KawaiiPhysics 安装缺少 `KawaiiPhysicsSyncBone.generated.h`。MMD2Unreal 通过反射创建原生节点并写入约束资产，编译不再直接包含第三方头文件。加载时仍须启用相同 BuildId 的 KawaiiPhysics。若约束资产字段不匹配，保留节点内联约束并报告警告。
- 升级后请从当前分支的插件根目录构建，选择新的输出目录。不要从上次 UAT 生成的 HostProject 副本重新构建。

## Technical validation

- The Windows builder checks the actual engine version, editor BuildId, required KawaiiPhysics module binaries; stages sources and assets without old binaries; calls UAT BuildPlugin; checks both new MMD editor DLLs against the real engine module manifest.
- The installed plugin descriptor is stamped with the engine's **actual** patch version after compilation. The package retains UAT build rules/precompiled metadata rather than removing these indiscriminately.
- A disposable content-only project (no C++ Source, no project Modules) loads the compiled plugin via `UnrealEditor-Cmd.exe -run=MMDPluginSmoke`. The commandlet checks module loading, the KawaiiPhysics reflected node layout, PMX/VMD factory and camera classes, and bundled Manny rig/material assets. It must emit an explicit success marker before publication.
- These checks do not establish animation quality, PMX/VMD import/export fidelity, graphical editor behavior or cooked-game support. The included .uassets are not silently resaved or modified in the build.
- This branch has not yet been compiled against actual UE5.9 at the time of writing; no compatibility or artifact claim until the build job passes.

## Regression checks after compilation

1. Open a normal Blueprint project and enable MMD2Unreal without generating project C++.
2. Import PMX 2.0/2.1 with Japanese names, textures, SDEF, vertex and group morphs. Save and reopen; check Morph Target persistence.
3. Check `ABP_Post_*`, `IKR_*`, both `RTG_*` directions, `CR_*`, `CRMMD_*`, and Grant/CCD IK/arm correction.
4. Test KawaiiPhysics hair/skirt and collision behavior, including a paused preview and reimport.
5. Import and export VMD animation and camera at 30/60 FPS, including Bezier interpolation and hard camera cuts.
6. Reimport using selective overwrite flags and verify unselected assets remain unchanged.

Original license and third-party rights, including bundled UE assets, remain unchanged.
