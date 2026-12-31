<div align="center">

# SpineAE

**Adobe After Effects 原生 C++ Spine 动画渲染效果与停靠式控制台插件**

[![Platform](https://img.shields.io/badge/Platform-Windows%20x64-0078D6?logo=windows&logoColor=white)](#系统要求)
[![macOS 构建](https://github.com/TelosmaYLX/SpineAE/actions/workflows/macos.yml/badge.svg?branch=main&event=push)](https://github.com/TelosmaYLX/SpineAE/actions/workflows/macos.yml?query=branch%3Amain)
[![Spine](https://img.shields.io/badge/Spine-3.5%20--%205.0-FF6F00)](#支持的-spine-版本)
[![Renderer](https://img.shields.io/badge/Renderer-CPU%20%2B%20CUDA%20%2B%20OpenCL%20%2B%20Metal-3572A5)](#核心特性)
[![License](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

**简体中文** | [English](README.en.md)

[核心特性](#核心特性) · [安装与快速上手](#安装与快速上手) · [完整使用手册](docs/USER_GUIDE.md) · [从源码构建](#从源码构建) · [项目结构](#项目结构)

</div>

---

**SpineAE** 是一款 Adobe After Effects 原生插件，集成了 **AEIO 素材导入器**、**GPU/CPU 渲染效果** 与 **原生停靠控制台面板**。插件静态链接了 Spine **3.5 至 5.0** 九条版本线的官方运行库，按骨架内容自动路由版本，支持在同一合成内混用不同版本的 JSON 与二进制骨架（`.json` / `.skel` / `.bytes`）。

---

> Windows x64 版交付 `SpineAE.aex`。[macOS 版](#macos) 支持 Metal 和多线程 CPU 渲染，尚待 Mac 端 AE 2027 实机验收。

## 核心特性

- **九版运行库合一**：原生支持 Spine **3.5、3.6、3.7、3.8、4.0、4.1、4.2、4.3、5.0**，按文件头自动识别 JSON / 二进制骨架并路由运行库。Windows 版以单文件 `SpineAE.aex` 交付，运行时不解压额外 DLL。
- **六轨时间轴编排**：内置主轨 + 5 条叠加轨、覆盖 / 增量叠加模式、自动与手动过渡、自动吸附与主轨吸附、逐帧与整轮伸缩、单段动画速度 / 裁入 / 淡出 / 翻转、浮动宽屏时间轴，并与 AE 工程历史共享撤销与重做。
- **合成视图 Gizmo 与绑定控制**：在 AE 合成视图直接渲染骨骼、名称、裁剪、路径与点附件参考线（不增加额外图层、不进入最终渲染）；支持视图拾取、世界 / 本地骨骼手柄拖动预览，以及骨骼、IK、滑块、路径、变换约束控制层和 AE 蒙版驱动 Spine 路径约束。
- **逐帧烘焙与自动精简**：一键将骨骼或点附件轨迹烘焙为标准 AE 空对象（支持 3D 与父级坐标系换算）、将路径与裁剪附件烘焙为形状图层或蒙版路径，支持仅烘焙工作区及自动精简冗余关键帧。
- **绘制顺序拆层与插槽贴图替换**：按深度动态拆层或固定提取不相邻插槽；单层最多支持 8 个插槽的动态贴图替换（支持「继承原网格」「自由替换」「自适应网格」三种模式及独立变换关键帧）。
- **物理模拟与外部运动惯性**：支持 Spine 4.2+ 物理约束、硬切连续物理、AE 图层 / 父级链 / 表达式运动驱动惯性、附加风力 / 重力关键帧与按循环次数预热。
- **高保真渲染与色彩管理**：CPU、CUDA、OpenCL 和 Metal 共享光栅化算法，支持 8 / 16 / 32 位浮点、多帧渲染（MFR）、独立区域三线性 Mipmap、ICC 与 OpenColorIO（OCIO）工作空间、Spine 5.0 扩展混合模式与嵌套合并组，以及循环帧复用缓存。
- **完整生产工作流**：原生对接 AE「收集文件」、全工程素材检查与批量重定位、带冲突解决的无损素材重载 / 替换、事件标记写入与音效图层自动排布、完整支持 `aerender` 渲染节点。
- **中英文双语与界面缩放**：支持简体中文与 English 切换，提供 80%–150% 独立界面缩放。

---

## 支持的 Spine 版本

**实验性工程导入**可直接读取已保存的 `.spine` 文件，无需安装 Spine 或预先导出。AE 链接原工程，优先使用散图。原图片目录的绝对路径失效时，插件会查找工程旁的同名子目录。完全找不到散图时，只有一份图集匹配全部附件且贴图页可用，才自动使用该图集。

多骨架工程可选一个骨架，或点「导入全部」，每个骨架独占一个图层。图层按名称绑定骨架，调整骨架顺序不影响绑定。保存 `.spine` 后，插件在 AE 下次请求素材时检查文件变化。如果 AE 正在显示缓存帧，可点「重新加载」立即更新。

已用 3.3 至 4.3 各版本线的单骨架和多骨架工程与官方导出结果对照。3.5 仅验证了事件工程。测试尚未覆盖所有补丁版本，5.0 仅验证了导出数据。下表仅列出已导出数据的运行库支持。

| 版本线 | 官方运行库 | 格式支持 |
| --- | --- | --- |
| `3.5`、`3.6` | `spine-c` | JSON / `.skel` / `.bytes`（含骨骼与网格增量叠加） |
| `3.7`、`3.8`、`4.0`、`4.1` | `spine-cpp` | JSON / `.skel` / `.bytes` |
| `4.2` | `spine-cpp` | JSON / `.skel` / `.bytes`（含物理约束、风力 / 重力） |
| `4.3`、`5.0`（Beta） | `spine-cpp` | JSON / `.skel` / `.bytes`（含滑块约束、5.0 混合模式与分组） |

---

## 系统要求

Mac 环境见 [macOS 构建与安装](#macos)。以下为 Windows 发行版要求。

- **操作系统**：Windows 10 / 11（x64）
- **宿主软件**：Adobe After Effects（Windows x64；开发与验证基线为 AE 2027，核心套件采用向下兼容设计）
- **GPU 加速可选**。插件跟随 AE「项目设置 → 视频渲染和效果」中的 [Mercury 加速方式](https://helpx.adobe.com/after-effects/desktop/get-started/technical-requirements/basics-gpu-after-effects.html)。NVIDIA 可选 CUDA，兼容的 AMD、Intel 显卡可选 OpenCL。选择软件渲染或设备初始化失败时使用多线程 CPU。

---

## 安装与快速上手

### 安装插件

Windows 版从 [Releases](https://github.com/TelosmaYLX/SpineAE/releases) 下载。Mac 开发版见 [macOS 安装与验证](#macos)。

**使用安装程序**

1. 双击 `SpineAE-Setup.exe`，按 Windows 提示授予管理员权限。
2. 勾选目标 AE 版本，或点「全选」。找不到某个版本时，点「选择 AE 路径」，选择对应的 `AfterFX.exe`。
3. 核对路径后点「安装」。安装程序会覆盖所有勾选目录中的同名插件，即使文件内容相同。安装成功后可点「打开安装目录」查看文件，或点「关闭」退出。

**手动安装**

将下载或[自行构建](#从源码构建)的 `SpineAE.aex` 复制到目标 AE 安装目录下的 `Support Files\Plug-ins\`。

无论选择哪种方式，如果 AE 已打开，请保存工程并重启 AE。

### 三步上手

1. **导入骨架**：打开合成后，通过菜单 **文件 → 导入 → 导入 Spine 动画** 选择骨架文件或目录；或打开控制台直接从资源管理器拖入 `.json`、`.skel`、`.bytes` 或 `.spine`。
2. **调整基础参数**：选中 Spine 主图层，按 `F3` 打开 **效果控件**，可替换文件、切换动画、调节变换与物理参数，或展开「视图」勾选合成参考线。
3. **打开停靠面板**：在效果控件点击 **打开控制台**，或通过菜单 **窗口 → SpineAE** 打开停靠面板，进行骨骼控制、烘焙、六轨编排、皮肤组合、事件音效、绘制顺序拆层与贴图替换。

> [!TIP]
> 控制台右上角齿轮菜单可切换 **简体中文 / English**（重启 AE 生效）、调节 80%–150% 界面缩放，以及管理整个工程的 Spine 素材。

### 文档导航

完整功能说明、快捷键与细节规范已整理至 **[完整使用手册（docs/USER_GUIDE.md）](docs/USER_GUIDE.md)**：

| 章节 | 涵盖内容 |
| --- | --- |
| [参考线与视图拾取](docs/USER_GUIDE.md#合成中的参考线) | 骨骼 / 名称 / 裁剪 / 路径 / 点附件 Gizmo、框选与重叠轮选 |
| [控制台与骨骼控制](docs/USER_GUIDE.md#控制台) | 图层锁定、骨骼手柄（世界 / 本地）、控制层、烘焙与关键帧精简 |
| [约束与蒙版路径](docs/USER_GUIDE.md#约束控制) | IK、滑块、路径与变换约束、AE 蒙版驱动 Spine 路径 |
| [六轨时间轴编排](docs/USER_GUIDE.md#六轨编排) | 浮动时间轴、吸附、循环次数、单段调速 / 裁入 / 淡出 / 翻转、混合模式 |
| [绘制顺序与贴图替换](docs/USER_GUIDE.md#从绘制顺序拆层) | 动态拆层、固定提取、继承网格 / 自由 / 自适应贴图替换 |
| [物理模拟与色彩缓存](docs/USER_GUIDE.md#物理模拟与预热) | 连续物理、图层运动惯性、Mipmap、ICC / OCIO、循环帧复用 |
| [素材更新与收集文件](docs/USER_GUIDE.md#从-spine-更新已有编排) | 冲突重绑、事件标记与音效排布、AE 原生「收集文件」打包移交 |

---

## 渲染节点

渲染节点需在 `Support Files\Plug-ins\` 中安装 `SpineAE.aex`。读取 `.spine` 工程无需安装 Spine。可直接使用 `aerender.exe`，也可通过 [tools/SpineRender.ps1](tools/SpineRender.ps1) 启动无界面渲染：

```powershell
.\tools\SpineRender.ps1 -Project 'C:\Projects\main.aep' -Renderer 'C:\Program Files\Adobe\Adobe After Effects\Support Files\aerender.exe' -comp Main
```

---

## 从源码构建

本仓库不包含第三方闭源 SDK 或上游运行库源码，Fork 或克隆仓库后按以下步骤即可在本地完整构建与运行测试。

### macOS

默认部署目标为 macOS 14。登录 GitHub，在 [main 的 macOS 构建记录](https://github.com/TelosmaYLX/SpineAE/actions/workflows/macos.yml?query=branch%3Amain) 打开一次成功的构建，从 **Artifacts** 下载与 AE 进程架构一致的 ZIP。Apple Silicon 原生运行选 `arm64`，Intel 选 `x86_64`。构建产物保留 14 天。

退出 AE，解压 ZIP，只需将整个 `SpineAE` 文件夹复制到 AE 的 `Plug-ins/` 后重启。升级时替换旧文件夹。开发版使用临时签名，未经 Apple 公证。

Windows 将三个入口打包进一个 `SpineAE.aex`。macOS 将启动时注册面板和导入器的 `SpineAEConsole.plugin`（AEGP）与提供主效果和分层效果的 `SpineAE.plugin`（效果）分别注册。它们共用一份核心库，必须保留在同一文件夹里。

在 AE「项目设置 → 视频渲染和效果」中选择「Mercury GPU 加速 (Metal)」，主效果和分层效果均可用 Metal 渲染。选择软件渲染或设备初始化失败时使用多线程 CPU。

从源码构建时，请在 Mac 的图形登录会话中执行以下步骤。

1. 安装 Xcode（含 `Rez`）、Git、Python 3.10 以上、CMake 3.23 以上及 Ninja。若 Xcode 26 缺少 [Metal 编译工具](https://developer.apple.com/documentation/xcode/downloading-and-installing-additional-xcode-components)，运行 `xcodebuild -downloadComponent MetalToolchain`。
2. 从 [Adobe Developer](https://developer.adobe.com/after-effects/) 获取 Mac 版 SDK。将解压出的 `AfterEffectsSDK` 目录改名为 `AfterEffectsSDK_27.0_mac` 并放入 `docs/`，确认存在 `docs/AfterEffectsSDK_27.0_mac/Examples/Headers/AE_Effect.h`。也可设置 `AE_SDK` 指向 SDK 根目录或 `Examples`。SDK 不提交到 Git。
3. 在仓库根目录执行 `./build.sh`。脚本按版本清单补齐运行库与样例，构建依赖和插件，使用本地临时签名并运行 CTest。测试包含双包加载、PiPL 与签名、两种语言的 AppKit 面板、九版素材及图像解码。已有源码时可用 `cmake --build build-mac --target SpineAE` 增量构建两个包。
4. 测试通过后，将整个 `dist/SpineAE/` 复制到目标 After Effects 的 `Plug-ins/`，重启 AE。运行 `./tools/package_mac.sh` 在 `dist/v<版本号>/` 生成当前架构的 ZIP，包含安装说明和合并的 `LICENSE.txt`。
5. 新建空工程，运行 [macOS 宿主检查脚本](tests/host/macos.jsx)，检查各版二进制素材导入和两个效果的注册。再从「窗口 → SpineAE」打开控制台，导入带中文路径的骨架，检查停靠、骨骼拾取、片段拖动、撤销重做、分层、连续预览和保存重开。时间轴支持触控板缩放，部分编辑命令在右键或「更多」菜单中。

默认启用 Metal。纯 CPU 构建用 `./build.sh -DSAE_METAL=OFF`，恢复用 `./build.sh -DSAE_METAL=ON`。CMake 会记住该选项。

#### macOS 构建与分发测试

在有 Metal 设备的 Mac 上用 `ctest --test-dir build-mac -R '^metal$' -V` 复测 GPU 与 CPU 输出、缓存、跨队列同步和内存不足时的回退。没有设备时本地会跳过该项。AE 2027 实机验收时，在同一工程切换 Metal 和软件渲染，对比 8、16、32 bpc 下分层、替换图层和混合组的预览及导出。

分发构建先验证纯 CPU 插件，再在同一目录启用 Metal 重建。两次都检查插件加载、签名和完整的 PiPL 效果标志。Release 构建在签名前移除共享核心的内部符号。CI 必须在 Metal 设备上运行样例对照，才会打包 ZIP。解压后再次检查插件，并与本次编译的着色器库逐字节核对。

[GitHub Actions 工作流](.github/workflows/macos.yml) 在 Apple Silicon 和 Intel 上分别进行原生验证。

- 向 `main` 提交 PR 时，两个架构均执行 `./build.sh -DSAE_BUILD_AE=OFF -DSAE_METAL=ON`，验证核心库和 Metal，无需私有 SDK。手动选择其他分支或标签时执行相同检查。
- 每次推送或合并到 `main` 都会运行 `./build.sh` 和 `./tools/package_mac.sh`。解压后先加载效果，再加载控制台，检查两种加载顺序都能找到共享库。只有通过验证的 ZIP 才会上传。需要重新生成时，在 **Actions → macOS plug-ins → Run workflow** 选择 `main`。
- 如果运行器排队超时，可在对应记录中只重试失败的任务。CI 使用模拟 AE 套件，实际预览和导出仍需在 AE 内验收。

维护者只需为仓库配置一次 Mac SDK。确认拥有 SDK 使用权限后，用已登录的 GitHub CLI 和 Python 3.10 以上运行以下命令，将仓库名换成自己的目标仓库。

```sh
python3 tools/mac_sdk.py upload docs/AfterEffectsSDK_27.0_mac/Examples --repo OWNER/REPO
```

脚本校验 27.0.0 版头文件和 Rez 资源，将其写入五个加密的 Actions Secrets（`AE_MAC_SDK_1` 至 `AE_MAC_SDK_5`）。工作流仅在 `main` 构建时将 SDK 还原到临时目录并复核 SHA-256。SDK 不进入 Git、依赖缓存或分发镜像。

### Windows x64

#### 1. 准备构建环境

- **Visual Studio 2022 或更高版本**（安装「使用 C++ 的桌面开发」、`x64` 生成工具以及 `vcpkg` 组件）
- **CMake**（>= 3.23）、**Ninja**、**Python 3**、**Git**
- **Adobe After Effects SDK**：从 [Adobe 开发者网站](https://developer.adobe.com/after-effects/) 下载 Windows 版 After Effects SDK（推荐使用最新 AE SDK 以启用完整特性，旧版 SDK 会自动降级编译），解压到 `docs/AfterEffectsSDK_<版本>_win/`（CMake 会自动探测该目录及 `AE_SDK` 环境变量，也可在配置时通过 `-DAE_SDK="你的\SDK路径"` 指定）。

#### 2. 拉取官方 Spine 运行库与示例

运行脚本自动按 [tools/spine-snapshots.txt](tools/spine-snapshots.txt) 从 [EsotericSoftware/spine-runtimes](https://github.com/EsotericSoftware/spine-runtimes) 拉取 9 条版本线的官方运行库与 Spineboy 样例（不会覆盖已有目录）：

```powershell
python tools/fetch_spine.py
```

脚本会生成本地只读目录 `SpineOfficialRuntime/<版本>/` 与 `SpineSampleProject/<版本>/spineboy__export/`（均已加入 `.gitignore`）。

#### 3. 准备 CUDA 编译工具（可选）

- 若本机已安装 **CUDA 12.8 Toolkit**，可直接跳过本步。
- 若未安装完整 CUDA Toolkit 但希望启用 CUDA 渲染，可下载仅构建期使用的 NVRTC 与头文件：
  ```powershell
  python -m pip install --no-deps --require-hashes -r tools/cuda-requirements.txt --target build/cuda
  ```
- 默认构建同时启用 CUDA 与 OpenCL。CMake 自动下载 Khronos OpenCL 头文件，插件在 AE 提供 OpenCL 设备时加载系统驱动，无需单独安装 OpenCL SDK。
- 只构建 OpenCL 和 CPU 时传入 `-DSAE_CUDA=OFF`。纯 CPU 构建还需传入 `-DSAE_OPENCL=OFF`。

#### 4. 编译与运行测试

在 **x64 Native Tools Command Prompt for VS** 或 PowerShell 中执行（首次构建会自动下载并静态编译 `libwebp`、`Little CMS` 与 `OpenColorIO`）：

```powershell
# 使用自动探测的 AE SDK（docs/AfterEffectsSDK_*/Examples 或 AE_SDK 环境变量）一键构建
.\build.cmd

# 运行全部单元测试与集成测试
ctest --test-dir build --output-on-failure
```

如需自定义 AE SDK 路径或关闭 CUDA，请先在 VS x64 开发者终端执行一次 CMake 配置，再执行构建：

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DAE_SDK="C:\path\to\AfterEffectsSDK\Examples"
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

仓库提供以下构建产物。独立 EXE 安装程序的源码不包含在仓库中。

- `dist/SpineAE.aex` — 单文件 AE 插件（所有 Spine 运行库与图像/色彩库均静态链接）
- `dist/licenses/` — 自动收集的第三方开源与运行时许可文件
- `build/bin/spinecheck.exe` — 离线骨架检查与 CPU 渲染命令行工具

---

## 项目结构

```text
SpineAE/
├── include/sae/          # 跨模块公共头文件与纯 C 运行时 ABI 契约
├── src/
│   ├── assets/           # 按内容探测骨架/图集/散图、图像解码与文件指纹
│   ├── time/             # 变速曲线积分、多轨时间轴与事件求值
│   ├── runtime/          # 按版本符号隔离的 Spine 3.5–5.0 静态适配器
│   ├── engine/           # 版本路由、只读资产缓存、并发求值上下文与几何变换
│   ├── render/           # 统一三角形绘制管线（多线程 CPU、CUDA、OpenCL、Metal）
│   └── ae/
│       ├── model/        # 参数表、名称持久化绑定与面板视图状态（无 AE SDK 依赖）
│       ├── shared/       # AE 套件封装、编码与内存句柄工具
│       ├── effect/       # SmartFX 渲染、合成视图 Gizmo 绘制与拾取、帧缓存
│       ├── project/      # 工程写入、关键帧 / 撤销组、拆层、贴图替换与音效排布
│       ├── panel/        # Win32 和 AppKit 原生面板、时间轴与弹窗
│       └── console/      # AEGP 插件入口、AEIO 素材导入器与命令分派
├── tests/                # 离线单元测试、模块边界检查（architecture.py）与宿主回归驱动
├── tools/                # 依赖拉取、构建辅助脚本、spinecheck CLI 与渲染节点脚本
├── third_party/          # nlohmann/json 头文件
├── docs/                 # 用户使用手册（中 / 英）
├── CMakeLists.txt        # 根构建配置
├── build.sh              # macOS 构建与测试
└── build.cmd             # Windows 一键构建脚本
```

---

## 参与贡献

欢迎提交 Issue 与 Pull Request！

1. Fork 本仓库并创建功能或修复分支。
2. 遵循仓库的模块分层边界——`ctest` 中的 `architecture` 用例会自动校验头文件与模块依赖规则。
3. 为新功能或 Bug 修复补充对应的回归测试，并确保 `ctest --test-dir build --output-on-failure` 全部通过。
4. 请勿在代码、文档或测试中提交任何第三方商业素材、私有工程路径或个人环境配置。

---

## 许可协议

- 本项目源代码采用 [MIT License](LICENSE) 开源。
- 构建期拉取并静态链接的 Spine 官方运行库遵循 Esoteric Software 的 [Spine Runtimes License](https://esotericsoftware.com/spine-runtimes-license) 与 [Spine Editor License（第 2 条）](https://esotericsoftware.com/spine-editor-license)。使用或再分发包含 Spine 运行库的编译产物时，请随附构建生成的 `dist/licenses/` 或 macOS ZIP 中的 `LICENSE.txt` 并确保符合相应的 Spine Editor 许可要求。
