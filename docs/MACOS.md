# macOS 版说明

适用于 RenderMesh 0.4.1，Apple 芯片，macOS 14 或更高版本。提交、测试、渲染和收回结果的流程与 Windows 版相同，见[使用指南](USER_GUIDE.md)。本页只写 Mac 上不同的地方。

## 1. 安装和首次打开

1. 下载 [RenderMesh.dmg](https://github.com/FELIXDAD/RenderMesh/releases/latest/download/RenderMesh.dmg) 并双击打开，把 `RenderMesh.app` 拖到旁边的“应用程序”文件夹。不要直接在安装窗口里运行，登录时打开会失效。
2. 在“应用程序”文件夹双击 RenderMesh。当前版本没有 Apple 公证，macOS 会提示无法验证开发者。
3. 打开“系统设置 → 隐私与安全性”，在页面下方找到 RenderMesh，点按“仍要打开”，再输入登录密码。只需要做一次。

只从项目的 [Releases](https://github.com/FELIXDAD/RenderMesh/releases) 下载。来源不明的副本不要放行。

### 系统权限

| 提示 | 用途 | 拒绝后的现象 |
| --- | --- | --- |
| 查找本地网络上的设备 | 发现其他电脑、传输工程和结果 | 列表中只有本机，手动连接也会失败 |
| 接受传入网络连接（开启防火墙时） | 让其他电脑连接本机 | 其他电脑看不到本机 |
| 访问网络宗卷上的文件 | 使用 NAS：打开共享库、工程和素材，写入图像 | 提示 macOS 不允许访问网络宗卷，NAS 模式不能用 |
| 访问桌面、文稿、下载或外接磁盘 | 读取工程和素材，写入图像 | 工程读取失败，或帧完成后无法写入输出 |

以后可以在“系统设置 → 隐私与安全性”的“本地网络”和“文件与文件夹”中更改。Blender 由 RenderMesh 启动，它访问文件时使用 RenderMesh 的权限。

当前版本使用临时（ad hoc）签名。更换新版本后，macOS 可能再次询问这些权限。

## 2. Blender

RenderMesh 依次查找：设置中选定的 Blender、`RenderMesh.app` 旁边的 `Blender.app`、“应用程序”文件夹、系统登记的其他 Blender、Steam 版和 `PATH`。

没有找到时会打开“设置 Blender”窗口：

- **选择 Blender…**：指定已有的 `Blender.app`。
- **从 blender.org 下载**：读取官方镜像的 Apple 芯片版本。下载支持断点续传；校验官方 SHA-256 和 Blender Foundation 的代码签名后，放入“应用程序”文件夹。已有其他版本时，新版本以 `Blender 5.2.app` 这样的名称并存。

各台电脑请使用相同的 Blender 主、次版本。本地模式要求相同；公司 NAS 模式中，不同版本能正常打开工程时也会参与。Mac 上的 5.2.x 与 Windows 上的 5.2.x 可以一起使用。

### GPU

- Cycles GPU 工程在 Mac 上使用 **Metal**。RenderMesh 只启用 Metal 设备并关闭 CPU 设备；没有可用的 Metal 设备时拒绝任务，不会改用 CPU。每帧日志中的 `RenderMesh Cycles GPU:` 一行列出实际设备。
- 设为 CPU 的 Cycles 工程仍用 CPU 渲染。
- Eevee 使用 Mac 的图形处理器。
- **第一次使用 Cycles GPU 时，Blender 要编译 Metal 内核，可能需要几分钟**，期间第一帧显示“渲染中”。每个 Blender 版本只编译一次。可以先在这台 Mac 上用 Blender 渲染一帧 GPU 图像，再加入任务。

## 3. Mac 与 Windows 一起渲染

两种系统使用相同的网络协议和端口，填写相同的六位匹配 ID 即可互相发现、互相派发任务。Mac 的 CPU 型号后带有“(macOS)”，在 Windows 版的列表中也能看到。

### 画面差异

**同一段动画由 Mac 和 Windows 混合渲染时，帧与帧之间可能有细微差异。** Metal、OptiX、CUDA、HIP 等后端的浮点运算、采样噪点和降噪结果不完全相同；Eevee 的阴影、反射和抗锯齿也与显卡及驱动有关。静帧难以看出，连续播放时可能出现闪动。

- 参与电脑同时包含两种系统时，任务页和“渲染主机”窗口会显示提醒。
- 对一致性要求高的镜头，在“渲染主机”里只保留同一种系统。
- 提交电脑没有可用的其他电脑时会自己渲染。由 Mac 提交、又要求全部由 Windows 渲染时，改从 Windows 电脑提交。
- 混合渲染前，让两种系统各渲染同一个测试帧并对比。
- 依赖系统字体的文字、只有 Windows 版的插件和 OptiX 专用降噪设置，也会造成差异。

### 路径

本节写本地模式。公司 NAS 模式见[第 4 节](#4-公司-nas-模式)。

工作电脑只接收工程副本，图像总是先写到它的临时文件夹，再传回提交电脑。因此工作电脑使用哪种系统，都不影响输出位置。输出位置由**提交电脑**决定：

| 工程里的输出路径 | 在 Mac 上提交 | 在 Windows 上提交 |
| --- | --- | --- |
| `//render/…`（相对路径） | 工程旁的对应文件夹 | 工程旁的对应文件夹 |
| `C:\renders\…`、`\\server\…` | 工程旁的 `RenderMesh Output/C/renders/…` | 原位置 |
| `/Users/…`、`/tmp/…` | 原位置 | 当前磁盘根目录下的同名文件夹 |

File Output 节点使用相同规则。位置改变时，添加工程后的参数窗口会列出新位置，命令行在 `summary` 和 `warnings` 中列出。原始 `.blend` 不会被修改。跨系统使用的工程，建议主输出和 File Output 都用 `//` 相对路径。

素材：

- `//tex\wood.png` 这种 Windows 写法在 Mac 上可以正常读取。
- `D:\assets\wood.png` 这样的盘符路径在 Mac 上不存在，会报告为缺失。请在 Blender 中改为相对路径，或在 Windows 上打包后保存。
- `tex` 文件夹中的文件名统一按组合形式（NFC）传输，带重音符号、日文浊点的名称在两种系统间保持一致。`.DS_Store` 等访达文件不传输。
- Windows 不允许的文件名（例如含 `:` 或 `?`）在 Mac 上提交时也会被拒绝，避免部分电脑无法还原。
- Mac 默认不区分文件名大小写。使用区分大小写的磁盘时，请让工程中的名称与文件完全一致。

## 4. 公司 NAS 模式

工程和成片都放在 NAS 上，每台电脑直接从 NAS 打开渲染，不复制到本机。用法与 Windows 版相同，见[使用指南第 11 节](USER_GUIDE.md#11-公司-nas-模式)；Mac 和 Windows 可以使用同一个共享库。

### 开始使用

1. 在访达中选择“前往 → 连接服务器”，填写 `smb://服务器/共享`，登录时勾选“在我的钥匙串中记住此密码”。
2. 打开 RenderMesh。新安装的 Mac 会询问工程放在哪里，点按“选择 NAS 文件夹…”；以后在“设置 → 存储”里更改。
3. 选择其他电脑正在使用的同一个文件夹，例如 `/Volumes/Projects/RenderMesh`。第一次会询问是否允许访问网络宗卷，点按“允许”。

命令行可以直接写 Windows 电脑使用的地址：

```bash
rendermesh storage nas '\\服务器\Projects\RenderMesh'
rendermesh storage nas smb://服务器/Projects/RenderMesh
```

新电脑自动连接：把 `RenderMesh.company.ini` 放在 `RenderMesh.app` 旁边（“应用程序”文件夹），内容与 Windows 相同。共享库要写服务器地址，不能写 `Z:` 这样的盘符。

### 共享断开时

RenderMesh 不保存 NAS 密码，使用 macOS 已登录的连接。Mac 重新启动或网络中断后，共享可能没有连接：任务会等待，不会把帧算作失败，也不会改写到本机。钥匙串里有登录信息时，RenderMesh 每 30 秒自动重连一次；没有时，在访达中重新连接即可。共享换成 `/Volumes/Projects-1` 这样的位置时，任务和设置会自动跟过去。

### Windows 工程里的路径

| 工程里的路径 | Mac 上的处理 |
| --- | --- |
| `//tex\wood.png`（相对路径） | 直接读取 |
| `\\服务器\共享\…` | 读取已连接的同名共享。服务器写成 IP、名称或 Bonjour 名称都可以 |
| `Z:\Projects\…`（C 盘除外） | 盘符里没有服务器名称，因此在共享库所在的共享里找同样的文件夹和文件 |
| 其他盘符、没有连接的共享 | 报告为缺失 |

在 Mac 上提交时，共享库所在共享里的素材留在原处，工程副本中的引用改为相对路径，Windows 电脑可以直接使用；其他位置的素材复制进共享库。链接的 `.blend` 文件内部写着盘符或服务器地址的素材，在 Mac 上无法读取，会报告为缺失。原始工程不会被修改。

## 5. 窗口、菜单栏和睡眠

- 关闭窗口后，RenderMesh 在菜单栏继续运行，程序坞图标会隐藏。点按菜单栏图标可以重新打开窗口、开关共享或退出。也可以在设置中改为关闭窗口时退出。
- “登录时打开”使用系统的登录项，在“系统设置 → 通用 → 登录项与扩展”中也能关闭。
- 左下角的“共享本机算力”关闭时，立即停止本机的所有渲染，没做完的帧交还原任务。命令行用 `rendermesh pause` 和 `rendermesh unpause`。
- 空闲时间按键盘、鼠标、触控板以及屏幕共享的操作计算。恢复操作后，本机完成当前帧，再交回其余帧。
- 任务进行中，Mac 不会自动睡眠。开启共享并接通电源时默认也不会，可以在设置中关闭。显示器仍会按系统设置关闭。合上笔记本的盖子仍会睡眠。

## 6. 数据位置

```text
~/Library/Application Support/RenderMesh/
```

配置、任务记录、日志和默认工程存储都在这里。该文件夹和含有凭证的 `config.json` 只有当前用户可以读取。工程存储可以在“设置 → 存储”中移到其他位置；公司 NAS 模式中这一项叫“本机文件”，只放渲染时的临时文件和日志。环境变量 `RENDERMESH_DATA_DIR` 可以指定另一个数据目录。

## 7. 命令行

程序本身就是命令行工具，命令和退出码与 [CLI 指南](CLI.md)相同，没有 `.exe` 后缀：

```bash
alias rendermesh="/Applications/RenderMesh.app/Contents/MacOS/RenderMesh"
rendermesh status --json
rendermesh submit ~/Projects/shot.blend --wait --json
rendermesh serve            # 无窗口节点，Ctrl+C 停止
```

`serve` 另有 `--discovery-port <端口>`，用于隔离的测试节点。从“终端”运行时，网络和文件权限属于“终端”。

## 8. 更新

Mac 版不接收局域网更新，也不向其他电脑提供程序文件。Windows 节点的更新包是 EXE，Mac 节点会忽略；Windows 节点向 Mac 请求更新包时得到 404。列表中有电脑运行更高版本时，窗口会提示去发布页下载。

更新时退出 RenderMesh，打开新的 `RenderMesh.dmg`，把 `RenderMesh.app` 拖到“应用程序”并选择“替换”，数据保留。从 0.3.0 升级的 Mac 保持本地模式，要使用 NAS 时在“设置 → 存储”里切换。

## 9. 排错

| 现象 | 处理 |
| --- | --- |
| 只看到本机 | 检查匹配 ID；检查“本地网络”权限；确认不在访客 Wi-Fi；再试手动连接 |
| 开关过“本地网络”权限后仍无法连接 | 退出并重新打开 RenderMesh；仍无效时重启 Mac |
| 第一帧长时间停在“渲染中” | Cycles 可能在编译 Metal 内核。活动监视器中的 `MTLCompilerService` 占用 CPU 时属于正常情况 |
| 提示 macOS 不允许此操作 | 在“文件与文件夹”中允许 RenderMesh，或把输出改到其他位置 |
| 提示没有连接这个 NAS 共享 | 在访达中选择“前往 → 连接服务器”打开共享；勾选“在我的钥匙串中记住此密码”后可以自动重连 |
| 提示 macOS 没有允许访问网络宗卷 | “系统设置 → 隐私与安全性 → 文件与文件夹 → RenderMesh”中打开“网络宗卷” |
| 无法设置登录时打开 | 先把 `RenderMesh.app` 移到“应用程序”文件夹 |
| Mac 总是显示“使用中” | 是否有程序持续产生输入，例如远程控制或自动点击工具 |

## 10. 目前没有的功能

- 局域网自动更新。
- Intel Mac。Blender 5.0 起也不再提供 Intel Mac 版本。
- Apple 公证。有开发者证书时可自行签名，见[开发指南](DEVELOPMENT.md)。
