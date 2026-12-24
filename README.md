<p align="center">
  <img src="native/assets/RenderMesh-icon.png" width="112" alt="RenderMesh">
</p>

# RenderMesh

**把局域网内空闲的 Windows 和 Mac 电脑用于 Blender 动画渲染。**

RenderMesh 把动画分成多个帧任务，交给其他电脑渲染，再把图像收回提交电脑。每台电脑都可以提交任务，也可以提供算力。无需部署中心服务器。

原生桌面程序，当前版本 **0.4.1**，有 Windows 版和 macOS 版。Windows 版只有一个约 2 MB 的 `RenderMesh.exe`，不用安装，下载后直接运行。macOS 版用于 Apple 芯片的 Mac。两个版本使用同一套节点核心和网络协议，可以在同一个匹配 ID 下互相派发任务。RenderMesh 本身不需要 Python 或 .NET；渲染需要单独安装 Blender。

[下载 Windows 版 RenderMesh.exe](https://github.com/FELIXDAD/RenderMesh/releases/latest/download/RenderMesh.exe) · [下载 Mac 版 RenderMesh.dmg](https://github.com/FELIXDAD/RenderMesh/releases/latest/download/RenderMesh.dmg) · [版本说明](https://github.com/FELIXDAD/RenderMesh/releases/latest) · [使用指南](docs/USER_GUIDE.md) · [macOS 版说明](docs/MACOS.md) · [命令行](docs/CLI.md) · [从源码构建](docs/DEVELOPMENT.md) · [反馈问题](https://github.com/FELIXDAD/RenderMesh/issues)

## 可以做什么

- **连接电脑**：输入相同的六位匹配 ID，自动发现同一局域网内的节点。也支持手动连接 IPv4 地址。
- **使用空闲算力**：共享默认关闭。开启后，电脑连续空闲达到设定时间才接收远端任务，默认 3 分钟。用户恢复操作时，完成当前帧后停止后续帧。
- **按帧分配任务**：每包 1–20 帧，默认 5 帧。每台工作电脑同时运行一个 Blender 渲染进程。
- **传输工程**：检查外部素材，按需打包。工程旁的 `tex` 文件夹随工程传输。大文件支持分块断点续传和缓存复用。
- **公司 NAS 模式**：工程在 NAS 上只存一份，各台电脑直接打开渲染，成片也写到 NAS，不占用本机硬盘。
- **检查结果**：先渲染测试帧，再启动完整任务。逐帧查看状态、时长、错误、日志和输出。
- **保留输出**：收回主图和合成器 File Output 节点产生的文件，并写入提交电脑上对应的输出目录。
- **管理任务**：停止、恢复、重试、删除任务，并调整参与渲染的电脑。
- **接入脚本**：命令行覆盖任务、设置、NAS、参与电脑和更新，支持 JSON 输出和等待渲染完成。没有显示器的电脑可以全程用命令行配置。

## 使用条件

| 项目 | 要求 |
| --- | --- |
| 系统 | Windows 10/11 x64；macOS 14 或更高版本，Apple 芯片 |
| 渲染软件 | Blender；建议各台电脑使用相同主、次版本，不同版本能渲染时也会参与 |
| 渲染引擎 | Eevee、Cycles CPU、Cycles GPU |
| GPU 任务 | 工作电脑须通过对应 GPU 检查；Cycles GPU 任务不会自动改用 CPU。Windows 使用 OptiX、CUDA、HIP 或 oneAPI，Mac 使用 Metal |
| 网络 | 可信局域网，默认 UDP 8390、TCP 8391 |
| 输出 | 使用逐帧图像序列，例如 PNG 或 OpenEXR |
| 磁盘 | 能容纳工程副本、传输缓存和渲染结果 |

Mac 与 Windows 混合渲染同一段动画时，画面可能有细微差异，见 [macOS 版说明](docs/MACOS.md#3-mac-与-windows-一起渲染)。

当前适配器只支持 Blender。RenderMesh 按帧分工，不把同一帧拆给多台电脑。第三方插件、模拟缓存和不可打包的外部文件需要自行准备一致的环境。

## 第一次渲染

以下为 Windows 步骤；Mac 的安装和首次打开见 [macOS 版说明](docs/MACOS.md)。

1. 在每台电脑下载 [RenderMesh.exe](https://github.com/FELIXDAD/RenderMesh/releases/latest/download/RenderMesh.exe)，放进固定的文件夹，双击运行。如果双击没有反应，或 Windows 提示“已保护你的电脑”：右键 `RenderMesh.exe`，选“属性”，勾选“解除锁定”，点“确定”，再双击。原因是程序没有商业代码签名，Windows 会拦截从网上下载的文件。每次手动下载后做一次；通过局域网更新装上的新版本通常不会被拦。
2. 安装 Blender。在设置页确认其可执行文件路径；自定义安装位置可用“手动指定…”选择。
3. 给各台电脑设置相同的六位匹配 ID。确认它们出现在服务器列表中。
4. 在提供算力的电脑上开启“共享本机算力”，等待电脑达到空闲时间。
5. 在提交电脑的“渲染任务”页添加 `.blend`。检查素材警告，等待工程同步。
6. 选择渲染配置、帧范围、每包帧数和测试帧。先完成测试帧。
7. 检查测试输出。任务显示“待全速渲染”后，右键选择“全速渲染”；不需要看测试图时，在第 6 步勾选自动全速渲染。

提交电脑负责调度和收集结果，渲染期间保持运行。没有可用的远端工作电脑时，任务可以使用本机渲染。完整步骤、输出位置和排错方法见 [使用指南](docs/USER_GUIDE.md)。

## 命令行示例

先打开桌面程序，或运行 `serve`。在 PowerShell 中提交工程、渲染测试帧，再渲染全部帧：

```powershell
$job = (.\RenderMesh.exe submit "D:\Projects\shot.blend" --name shot010 --wait --json | ConvertFrom-Json).job.id
.\RenderMesh.exe test $job --test-frames 1 --wait | Out-Host
.\RenderMesh.exe start $job --wait | Out-Host
.\RenderMesh.exe output $job | Out-Host
```

完整手册已编进程序：`.\RenderMesh.exe -help | Out-Host`。[命令行指南](docs/CLI.md)是同一份内容，有每个命令的说明，以及无界面电脑配置、NAS 模式、批量提交和排查失败帧的完整流程。

## 数据和网络

配置、日志和任务记录默认保存在 `%LOCALAPPDATA%\RenderMesh`，Mac 上为 `~/Library/Application Support/RenderMesh`。工程副本、缓存和 Blender 临时文件的位置可以在设置页更改（本地模式是“工程存储”，NAS 模式是“本机文件”）。原始工程与最终输出使用各自的文件路径。

RenderMesh 使用明文 HTTP 传输数据。六位匹配 ID 用于局域网配对，不是企业身份认证。只在可信 LAN/VLAN 内使用，不要把服务端口映射到互联网。运行时没有安装 Windows 服务；开机自启由用户在设置页选择。详见 [安全说明](docs/SECURITY.md)。

## 构建

使用 Windows、PowerShell 和便携版 [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases/tag/20260616)。把工具链解压到 `tools/llvm-mingw-20260616-ucrt-x86_64/`，从仓库根目录运行：

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\native\build.ps1 -Configuration Release
```

产物为 `native/build/Release/RenderMesh.exe`。macOS 版在 Mac 上运行 `native/mac/build.sh`，产物为 `native/build/mac/Release/RenderMesh.app`。[开发指南](docs/DEVELOPMENT.md) 包含工具链安装、自检、真实 Blender 测试及打包步骤。

## 项目文档

| 文档 | 内容 |
| --- | --- |
| [使用指南](docs/USER_GUIDE.md) | 安装、组网、提交任务、输出、设置和排错 |
| [macOS 版说明](docs/MACOS.md) | Mac 的安装、权限、GPU、跨系统渲染和差异 |
| [命令行](docs/CLI.md) | 命令、参数、JSON、状态与退出码 |
| [开发指南](docs/DEVELOPMENT.md) | 构建、测试、打包和贡献说明 |
| [架构](docs/ARCHITECTURE.md) | 调度、传输、缓存、持久化和适配器 |
| [安全说明](docs/SECURITY.md) | 配对、权限、数据传输和信任边界 |
| [验证记录](docs/VERIFICATION.md) | 各版本的验证范围及历史结果 |

## 许可证与致谢

项目采用 [Apache-2.0](LICENSE) 许可证，Copyright 2026 RenderMesh contributors。第三方组件及其许可证见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

使用 [nlohmann/json](https://github.com/nlohmann/json) 处理 JSON，Windows 版部分托盘状态图标源自 Microsoft Fluent UI System Icons。调度设计参考 OpenCue 的帧任务模型和工作站自愿接单方式。Blender 需单独安装，未包含在下载包中。
