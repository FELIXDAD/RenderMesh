# 命令行指南

适用于 RenderMesh 0.4.1。桌面界面里和渲染、设置有关的操作，命令行都能做；主题、托盘、关闭行为这些纯界面选项除外。

这份手册已经编进程序，不用联网：`RenderMesh.exe -help` 显示全文，`RenderMesh.exe submit -help` 只看一个命令。

示例可以直接照抄，把路径、匹配 ID 和电脑名称换成自己的。

- [启动方式](#启动方式)
- [流程一：无界面电脑首次配置](#流程一无界面电脑首次配置)
- [流程二：NAS 模式，从提交到出图](#流程二nas-模式从提交到出图)
- [流程三：批量提交一个文件夹](#流程三批量提交一个文件夹)
- [流程四：排查失败帧](#流程四排查失败帧)
- [流程五：任务不动时怎么恢复](#流程五任务不动时怎么恢复)
- [命令参考](#命令参考)
- [JSON 字段](#json-字段)
- [退出码和常见错误](#退出码和常见错误)

macOS 版的命令相同，调用方式见 [macOS 版说明](MACOS.md#6-命令行)。

## 启动方式

在 PowerShell 中切换到程序目录。先执行第一行，中文才能正确显示：

```powershell
[Console]::OutputEncoding = [Text.UTF8Encoding]::new()
.\RenderMesh.exe -help | Out-Host
.\RenderMesh.exe submit -help | Out-Host
.\RenderMesh.exe version | Out-Host
```

EXE 使用 Windows GUI 子系统。PowerShell 命令后要接 `| Out-Host` 或 `| ConvertFrom-Json`，PowerShell 才会等它结束并取得退出码；只写 `$x = .\RenderMesh.exe ...` 不会等待，也拿不到内容。在 cmd.exe 中使用 `start /wait RenderMesh.exe <command>`。

`help`、`version`、`inspect` 和 `serve` 可以单独运行。其余命令把操作交给本机正在运行的 RenderMesh：桌面程序或 `serve`，两者用同一套接口。

### 所有命令都能用的选项

| 选项 | 含义 | 默认值 |
| --- | --- | --- |
| `--json` | 只输出一行 JSON。`ok` 表示命令是否成功，失败时 `error` 给出原因 | 输出文字 |
| `--data-dir <folder>` | 数据目录。命令和节点必须使用同一个目录 | 环境变量 `RENDERMESH_DATA_DIR`；没有设置时为 `%LOCALAPPDATA%\RenderMesh` |
| `--port <port>` | 节点以 `serve --port` 启动、又没有保存过设置时，用它指定同一个端口 | 设置中的端口 |

命令从数据目录读取本机控制凭证，不需要写在命令里。

## 流程一：无界面电脑首次配置

适合机房里只负责渲染的电脑。先安装好 Blender，再把 `RenderMesh.exe` 放到固定文件夹。

启动节点。它在后台持续运行，不显示窗口：

```powershell
Start-Process .\RenderMesh.exe -ArgumentList 'serve'
Start-Sleep -Seconds 5
```

一条命令写好全部设置。`--matching-id` 要和其他电脑一致：

```powershell
.\RenderMesh.exe settings set --name RENDER-01 --blender "C:\Program Files\Blender Foundation\Blender 5.2\blender.exe" --matching-id 246810 --idle 300 --share on | Out-Host
```

选择公司的 NAS 共享库。先检查能否读写，再切换：

```powershell
.\RenderMesh.exe storage check "\\nas\media\RenderMesh" | Out-Host
.\RenderMesh.exe storage nas "\\nas\media\RenderMesh" | Out-Host
```

程序旁边有公司配置文件 `RenderMesh.company.ini` 时，新电脑启动后自动连接其中的共享库，可以跳过上一步。不用 NAS 时也跳过，保持本地模式即可。最后确认设置，并看看能否发现其他电脑：

```powershell
.\RenderMesh.exe settings | Out-Host
.\RenderMesh.exe peers | Out-Host
```

要让它在开机后自动运行，用 Windows 任务计划程序新建一个任务，操作填 `RenderMesh.exe`，参数填 `serve`。任务要用能访问 NAS 的 Windows 账号运行。`settings set --auto-start on` 启动的是桌面程序，只在用户登录后生效。

## 流程二：NAS 模式，从提交到出图

提交工程，等各台电脑确认能读到它，记下任务 ID：

<!-- check: wait-for-peer -->
```powershell
$submitted = .\RenderMesh.exe submit "\\nas\media\Projects\shot010\shot.blend" --name shot010 --wait --json | ConvertFrom-Json
if (-not $submitted.ok) { throw $submitted.error }
$jobId = $submitted.job.id
```

渲染测试帧。`--output` 指定这个任务的成片放在哪里，程序会在里面新建一个任务文件夹；不写就用默认位置：

```powershell
.\RenderMesh.exe test $jobId --frames 1-12 --package 4 --test-frames "1,12" --output "\\nas\media\Renders" --wait | Out-Host
.\RenderMesh.exe output $jobId | Out-Host
```

看过测试图后渲染全部帧，等到完成：

```powershell
.\RenderMesh.exe start $jobId --wait | Out-Host
if ($LASTEXITCODE -ne 0) { throw "渲染没有完成，见流程四" }
.\RenderMesh.exe output $jobId | Out-Host
```

`test` 之后任务停在 `test_completed`，**没有人执行 `start` 就不会继续**，等多久都一样。不需要人看测试图时，用 `--then-start` 代替上面的 `test` 和 `start`。测试帧全部成功后，RenderMesh 自己开始渲染全部帧，提交任务的脚本或终端关掉了也不影响：

```powershell
$unattended = (.\RenderMesh.exe submit "\\nas\media\Projects\shot010\shot.blend" --name unattended --wait --json | ConvertFrom-Json).job.id
.\RenderMesh.exe test $unattended --frames 1-6 --test-frames 1 --then-start | Out-Host
.\RenderMesh.exe wait $unattended | Out-Host
```

本地模式的步骤完全相同，只是不写 `--output`：成片写到工程自己设置的输出位置。

## 流程三：批量提交一个文件夹

逐个提交，测试帧成功的自动开始正式渲染。任务会排队，不必等前一个完成；提交完就可以关掉终端：

```powershell
foreach ($file in Get-ChildItem "\\nas\media\Projects\batch" -Filter *.blend) {
    $job = .\RenderMesh.exe submit $file.FullName --wait --json | ConvertFrom-Json
    if (-not $job.ok) { Write-Warning "$($file.Name): $($job.error)"; continue }
    $test = .\RenderMesh.exe test $job.job.id --then-start --json | ConvertFrom-Json
    if (-not $test.ok) { Write-Warning "$($file.Name): $($test.error)"; continue }
    "$($file.Name) -> $($test.job.id) $($test.job.stage)"
}
```

要等全部任务结束再列出结果时：

```powershell
$jobs = (.\RenderMesh.exe jobs --json | ConvertFrom-Json).jobs
foreach ($job in $jobs | Where-Object stage -in 'testing', 'rendering') { .\RenderMesh.exe wait $job.id | Out-Host }
(.\RenderMesh.exe jobs --json | ConvertFrom-Json).jobs | Format-Table name, stage, frames_completed, frames_failed | Out-Host
```

## 流程四：排查失败帧

失败的帧不用马上处理。其余的帧都渲染完以后，RenderMesh 自动把失败的帧重新渲染，每帧最多 3 次，并优先换一台电脑。3 次都不成功，帧才变成 `failed`，任务才变成 `failed` 或 `test_failed`。提交时的素材被人修改是例外：重试没有意义，任务直接停下。

每次重试和最后的失败都写进提交电脑的日志 `%LOCALAPPDATA%\RenderMesh\logs\RenderMesh-<日期>.log`，包括任务、帧号、电脑和原因：

```text
[WARN] failed frame is rendered again; job=…; frame=12; try=1 of 3; node=RENDER-02; error=…
[ERROR] frame failed; job=…; frame=12; automatic retries=3; node=RENDER-03; error=…
```

任务已经 `failed` 时，列出失败帧和原因，再看其中一帧的 Blender 日志：

<!-- check: failed-job -->
```powershell
$job = (.\RenderMesh.exe job $jobId --json | ConvertFrom-Json).job
$failed = @($job.frames | Where-Object state -eq 'failed')
$failed | Format-Table frame, node, error -Wrap | Out-Host
.\RenderMesh.exe log $jobId --frame $failed[0].frame --tail 40 | Out-Host
```

修好原因后，先重试一帧，确认没问题再重试其余的：

<!-- check: repair-job -->
```powershell
.\RenderMesh.exe retry $jobId --frame $failed[0].frame --wait | Out-Host
.\RenderMesh.exe retry $jobId --wait | Out-Host
```

如果只在某一台电脑上失败，用 `workers` 把它移出这个任务，再重试。

## 流程五：任务不动时怎么恢复

任务停在 `testing` 或 `rendering`，帧一直是 `pending` 时，先看原因。`Waiting:` 一行说明每台电脑为什么没有接单，`workers` 列出每台电脑的状态：

```powershell
.\RenderMesh.exe jobs | Out-Host
.\RenderMesh.exe job $jobId | Out-Host
.\RenderMesh.exe workers $jobId | Out-Host
```

| `dispatch` | 意思 | 怎么恢复 |
| --- | --- | --- |
| `ready` | 可以接单，马上会分配 | 不用处理 |
| `busy` | 正在渲染其他任务 | 等待；急的任务用 `priority <任务 ID> high` |
| `in_use` | 有人在使用这台电脑 | 空闲后自动接单；需要时在那台电脑上用 `settings set --idle` 调小等待时间 |
| `offline` | 离线，或 RenderMesh 没有运行 | 打开那台电脑上的 RenderMesh |
| `unavailable` | 没有共享、没有 Blender、没有连上同一个 NAS 共享库 | 按说明在那台电脑上处理，之后自动继续 |
| `not_ready` | 还没有确认能读取工程 | 看说明，处理后用 `workers <任务 ID> --retry <电脑>` |
| `retry_later` | 刚才连接失败，或剩下的帧刚在这台电脑上渲染失败 | 自动重试；渲染失败的帧先换其他电脑，10 分钟内没有电脑接手才回到这一台 |
| `rejected` | 这台电脑渲染不了这个任务，说明里有原因 | 10 分钟后自动重试。处理好以后用 `workers <任务 ID> --retry <电脑>` 立即重试，或用 `--remove` 移出 |

一个任务在等待时，不影响排在它后面的任务。测试帧会等参与的电脑来渲染；不想等时，把参与的电脑全部移出，由提交电脑自己渲染，之后再加回：

<!-- check: wait-for-peer -->
```powershell
$waiting = (.\RenderMesh.exe submit "\\nas\media\Projects\shot010\shot.blend" --name waiting --wait --json | ConvertFrom-Json).job.id
$workers = ((.\RenderMesh.exe workers $waiting --json | ConvertFrom-Json).workers | Where-Object selected).node_id -join ','
.\RenderMesh.exe workers $waiting --remove "$workers" | Out-Host
.\RenderMesh.exe test $waiting --frames 1-4 --test-frames 1 --wait | Out-Host
.\RenderMesh.exe workers $waiting --add "$workers" | Out-Host
.\RenderMesh.exe start $waiting --wait | Out-Host
```

### 0.3.0-nas.2 和更早的版本

这些版本里，排在最前的任务派不出去时，后面的任务全部停在 `pending`，也没有日志。测试帧里有第 0 帧、又有参与电脑的任务一定会这样。更新**提交电脑**就能解决。暂时不能更新时，用下面的方法恢复，任务和成片都不会丢：

1. 找到堵住的任务：`jobs` 里 `testing` 或 `rendering`、创建最早（有 `high` 时先看 `high`）的那一个。
2. `stop <任务 ID>`。排在后面的任务立即开始。
3. 要继续渲染它：先用 `workers <任务 ID> --remove "<全部参与电脑>"` 移出参与电脑，再 `resume <任务 ID>`。第 0 帧由提交电脑渲染。
4. 第 0 帧完成后，用 `workers <任务 ID> --add "<这些电脑>"` 加回。不要提前加回，否则又会停住。

## 命令参考

方括号里的是可选项，`|` 表示二选一。

### help、version：手册和版本

```text
-help [<command>]
<command> -help
help [<command>]
version
```

`-help` 显示这份手册的全文，写上命令名就只显示那一节。`--help`、`-h`、`/help` 和 `/?` 作用相同。全文较长，可以接 `| more` 翻页，或用 `> cli.txt` 存成文件。`help` 显示简短的英文命令列表，`help <command>` 显示一个命令的英文说明。

```powershell
.\RenderMesh.exe help | Out-Host
.\RenderMesh.exe help submit | Out-Host
.\RenderMesh.exe retry -help | Out-Host
.\RenderMesh.exe version --json | Out-Host
```

### inspect：检查工程

```text
inspect <project> [--ignore-warnings]
```

读取工程并检查外部素材，不创建任务，也不改动工程。不需要节点运行。退出码 0 表示可以提交。

| 参数 | 含义 | 默认值 |
| --- | --- | --- |
| `--ignore-warnings` | 接受缺失或无法打包的素材。不会补齐缺失的文件 | 有警告时失败 |

```powershell
.\RenderMesh.exe inspect "D:\Projects\shot.blend" | Out-Host
```

### submit：提交工程

```text
submit <project> [--name <name>] [--ignore-warnings] [--wait]
```

检查工程、保存一份提交时的版本并创建任务。NAS 模式下这一份存在共享库里，已经在 NAS 上的素材原地使用，只有本机硬盘上的素材会复制过去；本地模式下工程会传到每台参与的电脑。

| 参数 | 含义 | 默认值 |
| --- | --- | --- |
| `--name <name>` | 任务名称 | 工程文件名 |
| `--ignore-warnings` | 有缺失素材也创建任务 | 有警告时失败 |
| `--wait` | 等参与的电脑全部就绪 | 创建后立即返回 |

```powershell
$second = (.\RenderMesh.exe submit "D:\Projects\shot.blend" --name shot020 --wait --json | ConvertFrom-Json).job.id
```

### workers：参与渲染的电脑

```text
workers <job-id> [--add <list>] [--remove <list>] [--retry <list>]
```

不带选项时列出每台电脑、状态，以及不能参与或暂时没有接单的原因。列表用逗号分隔，可以写电脑名称或节点 ID，在 PowerShell 里要加引号，例如 `"RENDER-02,RENDER-03"`；名称重复时要写节点 ID。已完成的任务不能修改。

| 参数 | 含义 |
| --- | --- |
| `--add <list>` | 让这些电脑参与 |
| `--remove <list>` | 不再给这些电脑派新的帧；正在渲染的当前帧会完成 |
| `--retry <list>` | 失败后重新检查或同步；也结束“渲染不了这个任务”的等待，立即再试 |

```powershell
.\RenderMesh.exe workers $second | Out-Host
.\RenderMesh.exe workers $second --remove RENDER-02 | Out-Host
.\RenderMesh.exe workers $second --add RENDER-02 | Out-Host
.\RenderMesh.exe wait $second | Out-Host
```

### priority：优先级

```text
priority <job-id> high|normal
```

优先的任务先分到电脑。正在渲染的帧不受影响。新任务默认是 `normal`。

```powershell
.\RenderMesh.exe priority $second high | Out-Host
```

### test：测试帧

```text
test <job-id> [--frames <first>-<last>] [--step <n>] [--package <n>]
              [--test-frames <list>] [--output <folder>] [--then-start]
              [--wait] [--timeout <seconds>]
```

设置帧范围并渲染测试帧。任务处于 `ready` 时使用。测试帧完成后任务停在 `test_completed`，等你执行 `start`；写了 `--then-start` 就不停。

| 参数 | 含义 | 默认值 |
| --- | --- | --- |
| `--frames <first>-<last>` | 帧范围，不能超出工程的范围 | 工程的帧范围 |
| `--step <n>` | 每隔几帧渲染一帧 | 工程的步长 |
| `--package <n>` | 一次派给一台电脑的帧数，1–20。同一包只打开一次工程，数值大一些可以减少从 NAS 读取的次数 | 5 |
| `--test-frames <list>` | 先渲染的帧，例如 `"1,50,100"` 或 `1-3`。在 PowerShell 里，带逗号的列表要加引号 | 第一帧 |
| `--output <folder>` | 仅 NAS 模式。成片放在这个文件夹里新建的任务文件夹中 | `storage` 里的默认输出位置 |
| `--then-start` | 测试帧全部成功后自动渲染全部帧。由 RenderMesh 执行，不需要命令或脚本一直等着 | 停在 `test_completed` |
| `--wait` | 等测试帧渲染完；和 `--then-start` 一起用时等到任务结束。有帧失败时退出码为 1 | 立即返回 |
| `--timeout <seconds>` | 最多等多久。超时后任务继续 | 不限时间 |

```powershell
.\RenderMesh.exe test $second --frames 1-12 --step 1 --test-frames 1 --wait --timeout 900 | Out-Host
```

### start、stop、resume：开始、停止、恢复

```text
start <job-id> [--wait] [--timeout <seconds>]
stop <job-id>|all [--now]
resume <job-id> [--wait] [--timeout <seconds>]
```

`start` 在任务处于 `test_completed` 时渲染全部帧。任务还在 `testing` 时也可以执行，测试帧全部成功后自动开始，效果和 `test --then-start` 相同。`stop` 等正在渲染的那一帧完成后停止，已完成的帧保留；加 `--now` 就立即停止，见[立即停止渲染](#pauseunpause立即停止渲染)。`resume` 渲染被停止的帧。`--wait` 等到任务结束，全部完成时退出码为 0。

NAS 模式下，如果原工程在提交后又保存过，`start` 会给出 `notice` 提示；任务仍渲染提交时的版本。

```powershell
.\RenderMesh.exe start $second | Out-Host
.\RenderMesh.exe stop $second | Out-Host
.\RenderMesh.exe resume $second --wait | Out-Host
```

### pause、unpause：立即停止渲染

```text
pause
unpause
```

| 要做的事 | 命令 | 影响 |
| --- | --- | --- |
| 这台电脑马上空出来 | `pause` | 只停本机。没渲完的帧放回队列，由其他电脑渲染 |
| 这台电脑恢复渲染 | `unpause` | 恢复成 `pause` 之前的共享设置 |
| 马上停掉一个任务 | `stop <job-id> --now` | 停掉这个任务在所有电脑上的渲染 |
| 马上停掉本机提交的全部任务 | `stop all --now` | 停掉所有正在渲染或等待电脑的任务，用 `resume <job-id>` 继续 |

`pause` 不等当前帧渲完，直接结束 Blender，通常不到一秒，命令返回时本机已经空闲。没渲完的帧不算失败，也不占用自动重试的次数；已经渲完的帧保留。之后本机不接任何帧，包括自己提交的任务，重启程序后也一样，直到 `unpause` 或打开窗口左上角的开关。关掉那个开关和 `pause` 完全相同。`status` 的 `node.paused` 是 `true` 时表示本机已停止渲染。

`stop` 不加 `--now` 时，各台电脑先渲完当前帧。加了 `--now`，本机和 0.4.1 以上版本的电脑立即停止，更早版本的电脑仍会渲完当前帧。

```powershell
.\RenderMesh.exe pause | Out-Host
.\RenderMesh.exe unpause | Out-Host
.\RenderMesh.exe stop all --now | Out-Host
```

### wait：等待

```text
wait <job-id> [--timeout <seconds>]
```

任务处于 `uploading`、`testing` 或 `rendering` 时等待。最后停在 `ready`、`test_completed` 或 `completed` 时退出码为 0；停在 `upload_failed`、`test_failed`、`failed` 或 `stopped`，或者超时，退出码为 1。`--timeout` 默认不限时间。

```powershell
.\RenderMesh.exe wait $second --timeout 600 --json | Out-Host
```

### jobs、job、log、output：查看任务

```text
jobs
job <job-id>
log <job-id> --frame <n> [--tail <lines>]
output <job-id>
```

`jobs` 列出全部任务，新的在前。`job` 显示一个任务和每一帧的状态。`log` 显示一帧的 Blender 日志，渲染过程中也能看，`--tail` 只看最后几行。`output` 显示输出文件夹和每个已完成帧的文件，包括合成器 File Output 节点的输出。

```powershell
.\RenderMesh.exe jobs | Out-Host
.\RenderMesh.exe job $second | Out-Host
.\RenderMesh.exe log $second --frame 1 --tail 20 | Out-Host
.\RenderMesh.exe output $second --json | Out-Host
```

### retry：重试失败帧

```text
retry <job-id> [--frame <n>] [--wait] [--timeout <seconds>]
```

重新渲染全部失败帧，或只重试一帧。这些帧已经自动重试过 3 次，先看原因再执行；执行后重新获得 3 次自动重试。`--frame` 和 `--wait` 一起用时，退出码只看这一帧的结果。示例见[流程四](#流程四排查失败帧)。

### save、delete：另存和删除

```text
save <job-id> <folder>
delete <job-id>
```

`save` 把已完成任务的成片复制到指定文件夹里新建的任务文件夹，原来的成片不动。`delete` 停止任务，删除任务记录和程序保存的工程副本；原工程、素材和成片都保留。

```powershell
.\RenderMesh.exe save $second "D:\Deliveries" | Out-Host
.\RenderMesh.exe delete $second | Out-Host
```

### serve：无窗口运行

```text
serve [--port <port>]
```

持续运行节点，Ctrl+C 停止。同一个数据目录同时只能有一个 RenderMesh。`--port` 默认使用设置中的端口，首次运行是 8391。示例见[流程一](#流程一无界面电脑首次配置)。

### status、peers：本机和其他电脑

```text
status
peers
peers connect <address>:<port>
```

`status` 显示本机和其他电脑的状态。`peers` 只列其他电脑。自动发现不了时用 `peers connect` 按 IPv4 地址连接，双方匹配 ID 要一致，默认端口是 8391。文字输出不显示匹配 ID。

```powershell
.\RenderMesh.exe status | Out-Host
.\RenderMesh.exe peers connect 192.168.1.20:8391 | Out-Host
.\RenderMesh.exe peers --json | Out-Host
```

### settings：设置

```text
settings [--show-matching-id]
settings set [<options>]
```

查看或修改本机设置，校验规则与桌面设置页相同。一次可以改多项；有一项不合格就全部不改。桌面窗口开着时会立刻显示新值。

| 选项 | 含义 | 首次运行的值 |
| --- | --- | --- |
| `--name <name>` | 其他电脑看到的名称 | Windows 电脑名 |
| `--share on\|off` | 是否为其他电脑渲染。从 `on` 改成 `off` 时，本机立即停止渲染，效果和 `pause` 相同 | `off` |
| `--idle <seconds>` | 键盘鼠标闲置多久后才接单，1–86400 | 180 |
| `--matching-id <id>\|new` | 6 位匹配 ID；`new` 随机生成并显示。修改后要在每台电脑上改成同一个 | 随机生成 |
| `--blender <path>` | 当前软件配置使用的 `blender.exe` | 自动查找 |
| `--auto-start on\|off` | 登录 Windows 时启动桌面程序 | `off` |
| `--silent-start on\|off` | 自动启动时只显示在通知区域，需要先开启 `--auto-start` | `off` |

匹配 ID 默认只显示“已设置”，加 `--show-matching-id` 才显示内容。

```powershell
.\RenderMesh.exe settings set --idle 600 --auto-start off | Out-Host
.\RenderMesh.exe settings --show-matching-id --json | Out-Host
```

### profiles：渲染软件配置

```text
profiles
profiles add --name <name> --path <blender.exe>
profiles edit <id> [--name <name>] [--path <blender.exe>]
profiles use <id>
profiles delete <id>
```

一台电脑装了多个 Blender 时使用。新任务用当前配置，前面标 `*`。`add` 会把新配置设为当前配置。至少要保留一个配置。首次运行自带的配置 ID 是 `default-blender`。

```powershell
$added = .\RenderMesh.exe profiles add --name "Blender 5.2" --path "C:\Program Files\Blender Foundation\Blender 5.2\blender.exe" --json | ConvertFrom-Json
.\RenderMesh.exe profiles edit $added.id --name "Blender 5.2 LTS" | Out-Host
.\RenderMesh.exe profiles use default-blender | Out-Host
.\RenderMesh.exe profiles delete $added.id | Out-Host
.\RenderMesh.exe profiles | Out-Host
```

### storage：存储位置

```text
storage
storage nas [<folder>]
storage local
storage output [<folder>]
storage check [<folder>]
storage move <folder>
```

| 子命令 | 作用 |
| --- | --- |
| 不带子命令 | 显示当前模式、共享库状态、剩余空间和默认输出位置 |
| `nas <folder>` | 使用 NAS 上的文件夹作为共享库。公司里每台电脑选同一个。可以写盘符或 `\\服务器\共享\文件夹`；文件夹里已有其他内容时，使用其中的 `RenderMesh` 子文件夹 |
| `nas` | 使用程序旁边的 `RenderMesh.company.ini` 里写的共享库。只连接已有的共享库，不会新建 |
| `local` | 切换到本地模式。NAS 上的任务和成片保留 |
| `output [<folder>]` | 新任务的默认输出位置，必须在 NAS 上。不写文件夹则恢复为共享库的 `outputs` |
| `check [<folder>]` | 立即检查共享库的连接、读写权限和剩余空间，并列出用过它的电脑。写了文件夹就检查那个文件夹，不改设置 |
| `move <folder>` | 选择本机文件放在哪里，例如从 C 盘换到其他盘。要用本机硬盘上的空文件夹 |

`move` 移动的内容取决于模式：

- **NAS 模式**：Blender 渲染时的临时文件、帧日志和控制文件。工程和成片在 NAS 上，不会复制到本机。
- **本地模式**：还包括工程副本和缓存。

本机正在渲染时也可以执行。NAS 任务等当前帧渲完，本地模式的任务等当前任务包渲完，然后节点短暂停止、移动文件、自动继续。期间本机不接新任务，已有任务不受影响。`storage` 输出里的 `Local` 是现在的位置，JSON 里是 `project_storage`。设置和任务记录仍在数据目录里。

```powershell
.\RenderMesh.exe storage | Out-Host
.\RenderMesh.exe storage check --json | Out-Host
.\RenderMesh.exe storage output "\\nas\media\Renders" | Out-Host
.\RenderMesh.exe storage output | Out-Host
New-Item -ItemType Directory -Force "D:\RenderMeshStorage" | Out-Null
.\RenderMesh.exe storage move "D:\RenderMeshStorage" | Out-Host
.\RenderMesh.exe storage local | Out-Host
.\RenderMesh.exe storage nas "\\nas\media\RenderMesh" | Out-Host
```

### contributions：本机贡献

```text
contributions
contributions clear <package-id>|all
```

列出本机为其他电脑渲染的任务包，或清理记录。清理不会删除成片。

```powershell
.\RenderMesh.exe contributions | Out-Host
.\RenderMesh.exe contributions clear all | Out-Host
```

### update：局域网更新

```text
update
update install
```

`update` 在同组电脑上查找更新的版本。`update install` 下载、校验、替换程序并按原来的方式重新启动，数据目录和 `serve` 方式不变；新版本启动失败会自动换回旧版本。安装前先让本机的渲染停下来。

带后缀的版本（例如 `0.3.0-nas.4`）不参与局域网更新，要手动替换一次 `RenderMesh.exe`。

```powershell
.\RenderMesh.exe update | Out-Host
.\RenderMesh.exe update install | Out-Host
```

## JSON 字段

成功时每个命令都有 `"ok": true`。失败时 `"ok": false`，并有 `error`（原因）和 `exit_code`。以后的版本可能增加字段，脚本应忽略不认识的字段。时间都是 Unix 毫秒，0 表示没有。

| 命令 | 主要字段 |
| --- | --- |
| `-help`、`help` | `help`：文字内容 |
| `version` | `version` |
| `inspect` | `pass`、`frame_start`、`frame_end`、`frame_step`、`render_engine`、`version`（Blender 版本）、`missing`、`unpacked`、`warnings`、`can_ignore_asset_warnings`、`summary` |
| `submit` | `job`、`report`（同 `inspect`） |
| `jobs` | `jobs`：`job` 对象数组 |
| `job` | `job`，另有 `job.frames` |
| `test`、`start`、`stop`、`resume`、`retry`、`priority`、`save` | `job`；`start` 可能有 `notice` |
| `wait` 及 `--wait` | `job`；`retry --frame --wait` 另有 `frame` |
| `log` | `frame`、`state`、`node`、`error`、`output`、`log_file`、`log` |
| `output` | `job_id`、`stage`、`output_directory`、`frames`：`frame`、`output`、`artifacts` |
| `workers` | `workers`：`node_id`、`name`、`selected`、`state`、`detail`、`dispatch`、`dispatch_detail`（见[流程五](#流程五任务不动时怎么恢复)） |
| `delete` | `deleted` |
| `stop all` | `stopped`：停止的任务 ID |
| `pause`、`unpause` | `paused`、`share`、`rendering`（还没停下时为 `true`，这时 `pause` 的退出码为 1） |
| `status` | `node`、`peers` |
| `peers` | `peers`；`connect` 返回 `message` |
| `settings` | `settings`：`name`、`share`、`idle_after_seconds`、`matching_id_set`、`pairing_pending`、`blender_path`、`active_profile`、`auto_start`、`silent_auto_start`、`project_storage`、`storage_mode`、`http_port`、`discovery_port`；加 `--show-matching-id` 时有 `matching_id` |
| `profiles` | `profiles`：`id`、`name`、`software`、`path`、`active`；`add` 等操作另有 `id` |
| `storage` | `storage_mode`（`nas` 或 `local`）、`project_storage`（本机文件的位置）、`company_library`（公司配置文件里的路径，没有时为空）、`company_library_error`（新电脑没有连上的原因）、`library`：`path`、`id`、`state`、`message`、`free_bytes`、`default_output` |
| `storage check` | `path`、`library_id`、`free_bytes`、`computers`：`node_id`、`name`、`version`、`seen_at` |
| `storage move` | `project_storage`、`message` |
| `contributions` | `contributions`：`package_id`、`job_id`、`job_name`、`origin`、`frames`、`completed_frames`、`state`、`error`、`started_at`、`ended_at` |
| `update` | `current_version`、`available`、`version`、`from`、`size`；安装后有 `installed` |

`status --json` 的 `node.matching_id` 为兼容已有脚本而保留明文，转发输出前先去掉它。

### job 对象

| 字段 | 含义 |
| --- | --- |
| `id`、`name`、`stage`、`priority` | 任务 ID、名称、状态、优先级（0 普通，100 优先） |
| `storage` | `nas` 或 `local` |
| `source`、`project_file` | 原工程；实际渲染的那一份 |
| `output_directory` | 输出文件夹 |
| `frame_first`、`frame_last`、`package_size`、`test_frames` | 帧范围、每包帧数、测试帧 |
| `frames_total`、`frames_completed`、`frames_failed`、`frames_active`、`frames_stopped` | 各状态的帧数 |
| `render_engine`、`version`、`output_format` | 渲染引擎、Blender 版本、输出格式 |
| `start_after_test` | 测试帧全部成功后是否自动渲染全部帧 |
| `waiting` | 已经开始的任务为什么没有帧在渲染；正在渲染或不需要等待时为空 |
| `created_at`、`finished_at` | 创建和结束时间 |
| `transfers` | 参与的电脑：`node_id`、`node_name`、`state`、`error` |
| `frames` | 只在 `job` 命令里：`frame`、`state`、`node`、`error`、`retries`（失败后自动重试了几次）、`started_at`、`ended_at`、`output`、`artifacts` |

### 任务和帧状态

```text
uploading → ready → testing → test_completed → rendering → completed
```

`test_completed` 要等人执行 `start`，除非用了 `--then-start`。出错时进入 `upload_failed`、`test_failed` 或 `failed`，停止后进入 `stopped`。帧状态有 `pending`、`dispatching`、`queued`、`rendering`、`completed`、`failed` 和 `stopped`。

NAS 断开时任务保持原来的状态，帧停在 `pending`，恢复后自动继续。`storage` 的 `library.state` 有 `checking`（正在连接）、`online`、`offline`（NAS 或网络不可用）、`missing`（NAS 正常，但共享库文件夹被移动或改名）、`read_only`、`low_space`（不足 1 GB）和 `wrong_library`（那里换成了另一个共享库），`message` 是中文说明。

## 退出码和常见错误

| 退出码 | 含义 |
| --- | --- |
| 0 | 命令执行成功 |
| 1 | 操作失败，读取错误信息 |
| 2 | 命令或参数错误 |
| 3 | 无法连接本机 RenderMesh 节点 |

没有 `--wait` 时，退出码 0 只表示操作已接受，不表示渲染已完成。

| 现象 | 处理 |
| --- | --- |
| 退出码 3 | 先打开桌面程序或运行 `serve`；确认 `--data-dir` 和 `--port` 与节点一致 |
| 没有任何输出，命令立即返回 | 在 PowerShell 命令后加 `\| Out-Host` |
| 提示命令需要一个参数，但参数看起来没写错 | 带逗号的列表没有加引号，PowerShell 把它拆成了几个参数。写成 `--test-frames "1,50,100"` |
| 中文显示为乱码 | 先执行 `[Console]::OutputEncoding = [Text.UTF8Encoding]::new()` |
| `工程尚未在所有参与电脑上传完成` | 用 `wait` 等到 `ready`；某台电脑一直失败时用 `workers --remove` 移出 |
| 任务一直停在 `test_completed`，只渲染了测试帧 | 正常状态，在等 `start`。不需要确认时，用 `test --then-start` |
| `测试帧全部成功后才能开始全速渲染` | 先执行 `test`。测试帧失败时，处理原因后执行 `retry` |
| `手动帧范围不能超出工程检测范围` | 在 Blender 里改帧范围，保存后重新提交 |
| `所选位置在本机硬盘上，其他电脑读不到` | NAS 共享库和输出位置要选 NAS 上的文件夹 |
| `Windows 还没有登录这台 NAS` | 在资源管理器里打开该共享并登录，勾选记住凭据；`serve` 要用同一个 Windows 账号运行 |
| `素材在提交后被修改` | 有人改了 NAS 上的素材，任务停下以免前后帧不一致。放回原文件（保留原来的修改时间）后 `retry`，或重新提交 |
| 帧一直是 `pending` | 看 `job` 的 `Waiting:` 和 `workers`，按[流程五](#流程五任务不动时怎么恢复)处理 |
| `本机的 Blender … 渲染不了这个 Blender … 工程` | 那台电脑的 Blender 版本不同，而且打不开工程，或缺少工程用到的节点、渲染引擎。其他电脑会继续渲染。给它装上工程所用的版本后运行 `workers <任务 ID> --retry <电脑>`，或用 `--remove` 移出 |
| `本机的 Blender 无法启动` | 那台电脑的 Blender 损坏或缺少系统组件。其他电脑会继续渲染。在那台电脑上打开一次 Blender 确认，修好后运行 `workers <任务 ID> --retry <电脑>` |
| `Blender 版本和工程不同，而且该电脑的 RenderMesh 较旧` | 把那台电脑更新到 0.3.0-nas.3 或更高版本。旧版本只接受与工程相同的 Blender |
| `本机正在渲染`（更新时） | 等当前任务包完成，或先 `pause` 本机，更新后再 `unpause` |
| `本机已停止渲染，打开左上角的开关后继续` | 有人关掉了开关或运行过 `pause`。用 `unpause` 恢复 |

控制接口只接受本机回环地址，并检查数据目录里的凭证。不要把 `config.json` 放进脚本仓库。网络权限边界见[安全说明](SECURITY.md)。
