# 开发与构建

RenderMesh 使用 C++20。构建目标为 Windows x64 和 Apple 芯片 macOS；第 1–5 节说明 Windows，第 6 节说明 macOS。

## 1. 准备环境

需要：

- Windows 10/11 x64。
- Git。
- Windows PowerShell 5.1 或更新版本。
- 便携版 llvm-mingw UCRT x86_64 工具链。
- 运行 Python 回归脚本时需要 Python 3；它不是程序运行依赖。
- 运行真实渲染测试时需要 Blender。

已用于此项目的工具链为 [llvm-mingw 20260616](https://github.com/mstorsjo/llvm-mingw/releases/tag/20260616)。使用 Windows 的 `ucrt-x86_64.zip` 包。源码内已包含 nlohmann/json 3.12.0，无需安装包管理器。

```powershell
git clone https://github.com/FELIXDAD/RenderMesh.git
cd RenderMesh
New-Item -ItemType Directory -Force tools | Out-Null
Invoke-WebRequest -Uri "https://github.com/mstorsjo/llvm-mingw/releases/download/20260616/llvm-mingw-20260616-ucrt-x86_64.zip" -OutFile tools\llvm-mingw.zip
Expand-Archive -LiteralPath tools\llvm-mingw.zip -DestinationPath tools
```

确认以下文件存在：

```text
tools/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe
tools/llvm-mingw-20260616-ucrt-x86_64/bin/llvm-windres.exe
```

构建脚本从 `tools/llvm-mingw-*-ucrt-x86_64` 中按名称倒序选择第一个目录。保留一个所需工具链即可。

## 2. 构建程序

在仓库根目录运行：

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\native\build.ps1 -Configuration Release
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\native\build.ps1 -Configuration Release -DevTools
```

| 文件 | 用途 |
| --- | --- |
| `native/build/Release/RenderMesh.exe` | 分发程序，含桌面、节点与用户 CLI |
| `native/build/Release/RenderMesh-dev.exe` | 开发程序，另含内置自检和 UI 测试入口 |

使用 `-Configuration Debug` 可生成调试构建。使用 `-OutputDirectory` 可更改输出目录；目录必须位于仓库内。

## 3. 内置自检

```powershell
$exe = (Resolve-Path .\native\build\Release\RenderMesh-dev.exe).Path
$report = Join-Path (Split-Path $exe) "self-test.txt"
$process = Start-Process -FilePath $exe -ArgumentList "--self-test", "--no-dialog", "--report", ('"{0}"' -f $report) -WindowStyle Hidden -Wait -PassThru
Get-Content -LiteralPath $report
if ($process.ExitCode -ne 0) { throw "Self-test failed: $($process.ExitCode)" }
```

自检覆盖配置、任务状态、包调度、缓存、HTTP 传输、结果和日志回传等逻辑。渲染部分使用测试桩；真实 Blender 测试见下一节。

UI 回归需要开发版：

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\native\verify-ui.ps1 -SkipBuild -Executable .\native\build\Release\RenderMesh-dev.exe
```

## 4. 真实 Blender 与 CLI 测试

下面测试会在临时目录创建小型工程、启动独立节点，并执行工程检查、素材打包、测试帧和完整渲染。第二个参数改为本机实际路径。

```powershell
python .\native\test-cli-import.py .\native\build\Release\RenderMesh.exe "C:\Program Files\Blender Foundation\Blender 5.2\blender.exe"
```

成功输出 `CLI_IMPORT_OK`。测试使用单独的数据目录和可用端口，不需要手动准备工程。

更多专项脚本位于 `native/test-*.ps1` 和 `native/test-*.py`。真实跨电脑渲染还需要在目标 LAN 和硬件上验证；本机回环测试不代替这一步。

公司 NAS 模式需要真实的网络共享。下面的脚本只在给定的 NAS 文件夹里新建自己的子文件夹，完成后删除：

```powershell
python .\native\test-nas-library.py .\native\build\Release\RenderMesh-dev.exe "C:\Program Files\Blender Foundation\Blender 5.2\blender.exe" Z:\_RenderMesh_test D:\RenderMeshTest main
```

最后一个参数为 `main`、`changed`（素材被修改）或 `outage`（NAS 断开），三项可以同时运行。`native/test-nas-windows.ps1` 一次运行全部后台检查，不打开窗口；加 `-Desktop` 才运行会弹出窗口的界面检查，不要在有人使用的电脑上加。

`native/test-cli-manual.py` 按顺序执行 [CLI 指南](CLI.md) 里的每段示例，并核对手册与 `help` 是否一致。它需要两个数字版本号的构建来真正安装一次局域网更新，用 `native/build-mac.sh --dev-tools --test-version 0.3.901 --output-dir native/build/test-901` 生成。这些测试使用开发版，因为只有开发版支持环境变量 `RENDERMESH_TEST_IDLE`：设置后把电脑当作空闲，有人在用电脑时也能测试。`docs/CLI.md` 作为资源编进 EXE，`-help` 直接显示它，所以改手册后要重新编译。修改命令行时要同时更新手册和 `Cli.cpp` 的帮助文本。

`native/take-manual-screenshots.py` 用真实窗口和一次真实渲染生成使用手册的截图。它启动两个隔离的节点，使用自己的共享库、端口和示例匹配 ID，结束后删除自己建立的文件夹；每张图旁边的 `.json` 记录各控件的位置，方便标注。默认发送鼠标消息；加 `--automation` 时用 `BM_CLICK` 点按钮，用来检查无障碍工具和自动化程序的操作：

```powershell
python .\native\take-manual-screenshots.py .\native\build\Release\RenderMesh-dev.exe "C:\Program Files\Blender Foundation\Blender 5.2\blender.exe" \\nas\media\_RenderMesh_test D:\RenderMeshTest D:\RenderMeshTest\shots
```

成功输出 `MANUAL_SCREENSHOTS_OK`。

### 在 macOS 上编译

macOS 只能交叉编译，自检、界面和渲染仍要在 Windows 上运行。把 [llvm-mingw 20260616](https://github.com/mstorsjo/llvm-mingw/releases/tag/20260616) 的 `ucrt-macos-universal` 包解压到 `tools/`，再运行：

```bash
native/build-mac.sh
native/build-mac.sh --dev-tools
```

## 5. 打包

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\native\package.ps1
```

打包脚本会：

1. 构建分发版和开发版。
2. 运行内置自检、UI 回归及传输、发现、更新等专项检查。
3. 有 Python 时执行历史任务导入测试。
4. 生成分发文件 `dist/<版本>/RenderMesh.exe`。

分发文件的名字固定是 `RenderMesh.exe`，不带版本号，这样每次更新都替换同一个文件，防火墙和开机启动的设置继续有效。Blender、工具链和开发 EXE 不分发。

已有对应构建时可用 `-SkipBuild`。已有同版本 EXE 且内容不同时，脚本拒绝覆盖；发布不同二进制前先更新版本。版本涉及：

- `native/src/Core.hpp`
- `native/RenderMesh.rc` 和 `native/app.manifest`
- README、使用指南和快速指南中的版本

把 `RenderMesh.exe` 上传到 GitHub Releases，不放入源码提交。`releases/latest/download/RenderMesh.exe` 始终指向最新的正式版。

## 6. macOS

### 构建

需要 Apple 芯片 Mac 和 Xcode Command Line Tools，不需要完整的 Xcode。macOS 27 SDK 中的 SwiftUI 使用只随 Xcode 提供的宏插件；Command Line Tools 环境下，构建脚本自动选用其中的 macOS 26 SDK 编译 Swift 部分。

```bash
native/mac/build.sh              # native/build/mac/Release/RenderMesh.app
native/mac/build.sh --dev-tools  # Release-dev，含内置自检
native/mac/build.sh --dist       # 另外生成 dist/<版本>/RenderMesh.dmg
```

安装包的名字固定是 `RenderMesh.dmg`，上传到同一个 Release，`releases/latest/download/RenderMesh.dmg` 始终指向最新的正式版。`docs/CLI.md` 由 `mac/Makefile` 链接进程序，`-help` 直接显示它。

默认使用 ad hoc 签名。有 Developer ID 证书时设置 `RENDERMESH_SIGN_IDENTITY`，脚本会启用 hardened runtime 和时间戳；公证需要另行使用 `notarytool` 提交。

### 测试

```bash
app=native/build/mac/Release-dev/RenderMesh.app/Contents/MacOS/RenderMesh
RENDERMESH_TEST_IDLE=1 $app --self-test                     # 核心、NAS 模式与平台层自检，约 2 分钟
python3 native/test-cli-import.py $app <Blender.app>/Contents/MacOS/Blender
python3 native/test-mac-farm.py $app <Blender.app> render   # 双节点真实渲染
python3 native/test-mac-farm.py $app <Blender.app> recovery # 恢复使用、节点崩溃
```

NAS 模式用 `native/test-nas-library.py`。有真实的 NAS 时，把第三个参数写成已连接的共享里的文件夹；没有 NAS 时，开发版可以把本机文件夹当作共享：

```bash
mkdir -p /tmp/nas/Work /tmp/nas-local
export RENDERMESH_TEST_SHARES=/tmp/nas=nas/media     # <文件夹>=<服务器>/<共享>，多个用 ; 分隔
python3 native/test-nas-library.py $app <Blender.app>/Contents/MacOS/Blender /tmp/nas/Work /tmp/nas-local main
```

最后一个参数是测试项：`main`、`changed`、`queue`、`retry`、`local`、`stop`、`outage`，以及只在 Mac 上有的 `foreign`（Windows 工程里的盘符和 `\\服务器\共享` 路径）。

`test-mac-farm.py` 使用临时数据目录、随机端口和随机匹配 ID，不会加入真实集群。两个场景互不依赖，可以同时运行。第一次使用 Cycles GPU 前先在 Blender 中渲染一帧，等 Metal 内核编译完成。

开发版支持 `RENDERMESH_TEST_IDLE_SECONDS`（秒数或文件路径）、`RENDERMESH_TEST_IDLE`、`RENDERMESH_TEST_SHARES`、`RENDERMESH_TEST_CPU`、`RENDERMESH_TEST_LOGIN` 和 `--open-view`，用于自动化检查；发布版不包含这些入口。

### 在 Mac 上检查 Windows 目标

修改 `native/src` 后，两种系统都要能编译。把 llvm-mingw 20260616 的 `ucrt-macos-universal` 包解压到 `tools/`，然后运行：

```bash
native/build-mac.sh --dev-tools
```

这个脚本在 Mac 上交叉编译 **Windows EXE**。它只证明能够编译，自检和界面测试仍需在 Windows 上运行。

系统调用只写在 `Platform.hpp` 的两份实现中，不要在共用文件里直接调用 Win32 或 macOS API。

## 7. 代码目录

| 路径 | 职责 |
| --- | --- |
| `native/src/Core.*` | 配置、数据类型和公共逻辑 |
| `native/src/Library.*` | 公司 NAS 模式：路径引用、共享库标识、素材清单和清理 |
| `native/src/LibrarySelfTest.cpp` | NAS 模式自检，只编入开发版 |
| `native/src/Platform.hpp`、`Sockets.hpp` | 系统服务接口 |
| `native/src/PlatformWindows.cpp`、`SharedFoldersWindows.cpp` | 上述接口的 Windows 实现；后者是服务器路径和网络文件 |
| `native/mac/PlatformMac.mm`、`SharedFoldersMac.mm` | 上述接口的 macOS 实现 |
| `native/mac/app/`、`Bridge.*`、`LocalFiles.*` | macOS 界面及其与核心的连接 |
| `native/src/BlenderCatalog.*` | 官方 Blender 版本目录解析 |
| `native/src/Http.*` | HTTP/1.1 客户端与服务端 |
| `native/src/Node.cpp` | 节点发现、任务调度、传输、缓存、持久化和更新 |
| `native/src/Render.hpp` | 渲染软件适配器接口 |
| `native/src/BlenderAdapter.cpp` | Blender 检查、打包、渲染和预览 |
| `native/src/BlenderInstaller.*` | Windows 的 MSI 下载和安装 |
| `native/src/Cli.*` | 用户命令行和本机控制请求 |
| `native/src/Manual.*` | `-help`：显示编进程序的命令行手册 |
| `native/src/UiModel.*` | 界面状态投影 |
| `native/src/WinMain.cpp` | 原生窗口、交互、托盘和程序入口 |
| `native/src/LegacyJobs.cpp` | 读取历史任务记录 |
| `native/third_party/` | 随源码分发的第三方依赖 |

实现细节见 [架构](ARCHITECTURE.md)。

## 8. 提交改动

先确认要修复的行为和复现条件。保持改动聚焦，更新受影响的说明，并运行与改动有关的检查。PR 说明应包含最终行为、复现或使用步骤和验证结果。

只提交源代码、测试、资源和文档。不要提交编译器、EXE、ZIP、运行时配置、日志、工程、渲染结果或凭证。示例工程优先由测试脚本生成。

项目使用 Apache-2.0；引入依赖时保留上游许可，并更新 [第三方声明](../THIRD_PARTY_NOTICES.md)。
