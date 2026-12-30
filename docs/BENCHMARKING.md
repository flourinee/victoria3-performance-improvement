# 基准测试与复现

**简体中文** | [English](en/BENCHMARKING.md)

[测试结果](RESULTS.md) · [构建与部署](CONTRIBUTING.md) · [返回首页](../README.md)

## 用自己的存档跑一组对照

自选存档无需历史场景的 `warm/` 目录。先按[贡献指南](CONTRIBUTING.md)构建并部署标准版，保留与安装文件匹配的 `dist/`。关闭游戏并保持 Steam 运行。使用与存档匹配的 Mod 播放集启动过一次游戏后，确认游戏用户目录中有 `pdx_settings.json` 和 `content_load.json`。在仓库根目录运行以下命令，替换尖括号内的占位符。

```powershell
$game = '<Victoria 3>'
$save = '<path-to-save.v3>'
python -B scripts/benchmark.py base  --game-dir "$game" --save "$save"
python -B scripts/benchmark.py tuned --game-dir "$game" --save "$save"
python -B scripts/compare.py ".local/<base_run>" ".local/<tuned_run>"
```

- `--game-dir` 接受游戏根目录、`binaries` 或 `victoria3.exe`。脚本默认读取 Windows 文档目录下的游戏设置。可在两组命令中指定同一 `--user-dir "<Victoria 3 user directory>"` 或加上 `--visible` 显示窗口。运行中不要操作游戏。自选存档不能与固定场景参数混用。
- 安装补丁后，两组都会对照 `dist/` 逐个校验文件的 SHA-256。新版将许可声明嵌入 `Play.exe`，共校验六个文件。旧版另有 `V3Performance/MinHook-LICENSE.txt`，安装目录与 `dist/` 中的这份文件也必须匹配。`scripts/compare.py` 可读取这两种历史记录。若原版组也安装了补丁，两轮的文件清单和哈希必须一致。
- `--save` 支持含有效日期的 `SAV0100` 文本存档和 `SAV0103` 二进制存档。脚本在独立目录内复制存档、设置和播放集，直接读取已安装的 Mod。工作区与输入目录应分开。两组按顺序运行，复用独立着色器缓存。准备输入及启动前会检查安装文件和 `.launch_armed`，发现待用凭证就中止并保留凭证。工作区锁不约束 `Play.exe`，测试期间请勿同时启动游戏。自选档两组都须保留 `run.json` 的 `error_log_sha256` 清单及对应日志。
- 从存档日期的下月 1 日起计时 120 个游戏日，每年 365 天。测量结束后继续运行至下一个半年自动存档日的次日，以便校验状态。比如 1843 年 1 月档从 2 月 1 日计到 6 月 1 日，比较 7 月 1 日的存档。
- 自选档分别核对 DLC 清单与实际挂载。每轮调试日志中应有且仅有一段由 `DLC:` 开始、到 `Mod:` 结束的清单。两行紧邻表示明确的空清单。缺失、重复、截断或混入非法行都会使比较失败。`dlc` 列出清单中的描述文件，`mounted_dlc` 只记录游戏目录下由 `Mounted Data` 确认的 DLC 子目录。缺少游戏挂载证据、出现商店查询错误或两轮挂载不同，均不能据此报告提速。
- 排查清单与挂载不一致时，先看同一轮的 `debug*.log`。1.15.3 的单机回放中，18 个描述文件可以只对应 2 个实际挂载。关闭所有 Mod 也不能替代这一步。更换启动环境后应重新核对各轮，不要修改存档或放宽模拟校验。
- 比较时使用两轮打印的目录，核对输入哈希、Mod、DLC、工作线程、渲染后端、窗口和引擎记录。自选档不会套用同年份历史档的海战令牌特例。个别优化可能没有触发，零命中不能证明其有效。原始存档、设置副本、绝对 Mod 路径和日志只留在本机 `.local/`，分享结果前请脱敏。

离线验证可运行 `python -B -m unittest tests.test_benchmark_save tests.test_benchmark_install tests.test_benchmark_custom tests.test_compare_custom`。这些测试使用合成数据，不启动游戏。

## 实机 CUDA 市场计算

`-LiveMarket` 实验只对 Windows x64 1.15.3 单机自选存档的显式基准生效。正常 Play.exe 不加载 CUDA。只在市场需求原生快路径的已有签名、调用点和单机检查通过后尝试新路径。保留原有 27 项掩码，未新增游戏钩子。见[当前实机结果](RESULTS.md#实机-cuda-与显存对照)。

### 编译和离线检查

使用 UCRT64 GCC、MSVC x64 和支持 C++20 的 CUDA Toolkit。开发配置为 CUDA 13.3 和 Tesla T10。编译目标 compute_75，驱动须支持生成的 PTX。构建将 PTX 内嵌到任务 DLL，运行时从系统目录解析 NVIDIA 驱动。标准构建不需要 CUDA 工具链。

~~~powershell
./build.ps1 -LiveMarket -Toolchain "<UCRT64 bin>"
python -B -m unittest tests.bootstrap
python -B scripts/test_live.py --capture .local/cuda/engine.csv.market
python -B scripts/market_reuse.py .local/cuda/engine.csv.market
~~~

驱动自测使用设备 0，可重复传入 --capture。自测覆盖基础输入、完整订单、目标变化、哈希相同但上下限不同、多人旁路、会话失效和并发访问。build.ps1 的普通 CPU 单测不要求本机有 NVIDIA 显卡。LiveMarket 不与 TaskTiming 或两项队列实验混编。切换版本前保留匹配的 dist，按[贡献指南](CONTRIBUTING.md)卸载旧测试版本，不要覆盖第三方 version.dll。

### 工作方式

同一份 `-LiveMarket` 构建可以比较串行提交、三缓冲、CUDA Graphs 与自动分配。使用同一份无 Mod 自选档和隔离的游戏目录。先用对应的旁路参数复核原生结果，再换成计时参数。市场流水线和人口任务单独测试。

| `--live-market` 旁路 | 计时 | 工作线程如何处理订单 |
|---|---|---|
| `full-verify` | `full-gpu` | 每批发送完整的有效行，等待流完成 |
| `pipe-verify` | `pipe-gpu` | 三条流独立保存固定行，每批只补充新行，事件完成后发布 |
| `graph-verify` | `graph-gpu` | 按传输大小复用上传、更新、计算和回传组成的图 |
| `auto-verify` | `auto-gpu` | 按批量和平均行数实测两种后端的耗时，保留周期性探测 |

~~~powershell
python -B scripts/benchmark.py tuned --game-dir "<隔离游戏目录>" --user-dir "<设置目录>" --save "<自选存档>" --live-market graph-verify --market-device 0
python -B scripts/benchmark.py tuned --game-dir "<隔离游戏目录>" --user-dir "<设置目录>" --save "<自选存档>" --live-market graph-gpu --market-device 0
~~~

使用 `compare_patches.py abba` 或 `baab` 的同包比较。选 `--backend-pair pipe` 比较 full-gpu 和 pipe-gpu，`graph` 比较 pipe-gpu 和 graph-gpu，`auto` 比较 graph-gpu 和 auto-gpu。也可分别用 `serial-graph`、`serial-auto` 直接和 full-gpu 比较。同一设备、同一候选包、相同输入及有效的 CUDA 记录缺一不可。正式速度比较排除所有 verify 模式。

从 `engine.csv.live` 取计时窗的计数增量。`refs` 是 GPU 批次引用的总行数，`updates` 是其中发送的完整固定行数。`graphs`、`replays` 分别记录首次建图和复用。`peak` 是截至该采样点的最高在途批数。`submit_us` 包含打包与主机提交，`total_us` 统计每个 GPU 批次从打包至主机取回结果的累计时间，多个批次可重叠。自动模式的 `cpu_items`、`cpu_batches` 和 `cpu_us` 单列。用 `device_hits` 区分 GPU 实际命中和其他缓存命中，不能把 `applied` 全部算给 GPU。

- [键与计算](../native/cuda/live_basis.hpp)保存请求内的有效行数、除数、逐行原始订单、州数量、权重、上下界和基价。哈希仅用于选槽，命中必须逐字节匹配有效字段。目标商品属于本次请求，不跨调用保留其指针。目标重复时按本次掩码求和。
- [游戏线程](../native/cuda/live_market.cpp)只尝试立即获取缓存。未命中时复制数值并标记待算，即刻交回当前 CPU 路径。冲突、越界、缓存未就绪、会话切换或进入联机都不能使用过期结果。热路径不分配堆内存，不等待 CUDA。
- [独立工作线程](../native/cuda/live_driver.hpp)从 8,192 个槽中分批取出最多 256 个请求，异步传输并执行[定点数内核](../native/cuda/live_basis.cu)。同步仅发生在该线程。驱动或计算错误使本次进程停用实验，继续 CPU 计算。驱动、缓存和线程均由该游戏进程持有，验证结束后退出进程释放资源。
- 基础模式 gpu 复用 GPU 计算的需求差、原始权重、裁剪结果和总量。订单变化由 CPU 补算，分母变更时重新归一化所有相关行。full-gpu 将每行订单变化也放入键，GPU 同时计算新旧分母和裁剪值，CPU 只按当前目标选取结果并提交。命中率和设备工作量应一起观察。
- verify 与 full-verify 保持主线 CPU 输出，逐批核对所有 GPU 中间量并逐次比对命中时的六个输出字段。gpu 与 full-gpu 每批抽查第一项中间量，只有就绪且输入完全匹配的结果才供游戏使用。cpu 与 full-cpu 用相同键在未命中时同步准备，作为缓存对照，不使用 CUDA 计算。

在 full-gpu 中，第二版只传输有效行。未就绪时可直接在当前数值副本上完成计算，计入 cold。旁路模式下 cold 也核对全部六个输出。h2d 和 d2h 为累积上行与下行字节，旧版没有这两列时按任务数与固定结构大小估算。设备批次耗时可与游戏线程重叠，不能从整窗耗时中直接相减。

### 上游数值实验

本实验随 `-OrderedBatch` 编译，未指定 `--upstream` 时不安装上游数值挂钩。以单机、跟踪开启、无其他进程的隔离副本运行。[计算规划](GPU_TASK_PLAN.md)列出原生消费者与限制。构建前确认 UCRT64、CUDA Toolkit、MSVC 及设备 0。各后端使用同一份游戏、输入、渲染设置和显存采样。

~~~powershell
./build.ps1 -OrderedBatch -Toolchain "<UCRT64 bin>"
./.local/upstream_driver_test.exe
./.local/ordered_driver_test.exe
python -B -m unittest
python -B tests/bootstrap.py
# 游戏关闭时部署到单独的基准目录，以下命令分别启动独立进程
$fixture = @('--game-dir','<隔离游戏目录>','--save','<存档副本.v3>','--user-dir','<设置只读来源>','--vram-stats')
python -B scripts/benchmark.py tuned @fixture --upstream verify
python -B scripts/benchmark.py tuned @fixture --upstream cpu
python -B scripts/benchmark.py tuned @fixture --upstream gpu --upstream-mask 3
python -B scripts/benchmark.py tuned @fixture --upstream adaptive --upstream-mask 11
~~~

`--upstream-mask` 按下表相加，默认 63。只开启需要核对的路径。投资仍由 `--ordered-batch` 单独控制，合测时先配 `verify`，实际交付才使用 `gpu`。两条路径的工作各自计数。

| 位值 | 任务 | 开始和恢复 RVA | 原生行为 |
|---:|---|---|---|
| 1 | 市场归约 | `0x1050e07 → 0x1050e93` | 原生调整长度后按州收集，定义编号不连续、句柄失效或值域无法覆盖就走原循环。 |
| 2 | 海军目标 | `0x16a07e1 → 0x16a0cb1` | 原生取得保留系数后按键构造候选表，逐行写回原选择字段。同分保留最早项，旧选择仍受阈值保护。 |
| 4 | 国家合入州统计 | `0xe9609a → 0xe962f7` | 处理前 21 个标量和 5 组向量。原生州统计、特殊映射合并与国家标记保留。 |
| 8 | 世界市场 | `0xd17965 → 0xd179d1` | 只合入非负、无附加记录的两组商品数。通过原生商品插入例程发布，混合情况走原逻辑。 |
| 16 | 人口增长 | `0xe7cebe → 0xe7d803` | 十项输入求四项结果、两个累计增量。再次核对规模，保留原行中的余数和通知。 |
| 32 | 消费修正 | `0xe714aa → 0xe71547` | 使用当前实际读到的规模、类型与州修正值，原生节点清表、传播、登记不变。 |

`verify` 保留原生写入，对已接收的输入逐项比较 CPU 结果。后台再将已完成的纯数值样本交给 GPU。标量每 128 行提交一次。槽位拥塞时放弃该批核对，不能把全局调用次数当作 GPU 核对次数。`cpu` 使用相同定点运算写回。`gpu` 是强制矩阵传输的诊断档，`adaptive` 按工作量筛选，统计合并保留原生。GPU 未启动、超时、会话变化或联机时，对尚未处理的部分走原程序，禁止重放已提交动作。

`engine.csv.upstream` 按进程累计采样，`run.json` 中的 `upstream_metrics` 保存最后一条。每项依次为进入、原生核对、拒绝或未采集、CPU 写回、GPU 写回、设备核对批次、差异、行数、行列乘积、复用、超时。核对档不计入速度比较。比较脚本需要相同的 `--vram-stats` 条件。若 `overlap.txt` 出现、时间点合并、模拟或检查点不符、错误多重集有变化，则该轮不作为提速证据。

### 作者主线与五项纯 CPU 对照

[准备脚本](../scripts/cpu_suite.py)固定 `NoFires/main` 的 `cfef1359c6fa78662150a8bee0addb010c4887fe`。在本地已有该提交的前提下，从 Git 对象创建两份独立源码树，不切换工作分支。author 保留该版本，candidate 仅额外编译[纯 CPU 分项](../native/cpu_trials/trials.cpp)和 AI 动作收集器，其他生产模块与调度设置沿用作者实现。复用的定点函数是普通 C++ 头文件，不编译 PTX，也不链接 CUDA。

需准备干净的隔离游戏副本、同一份无 Mod 存档和只读设置目录。以下命令在工作树根目录执行，首次运行时 `.local/cpu-suite` 必须为空或不存在。两份构建完全结束且入口自测通过后再计时。不要在游戏计时期间运行同名的入口测试宿主。

```powershell
python -B scripts/cpu_suite.py
$suite = (Resolve-Path .local/cpu-suite).Path
foreach ($name in 'author','candidate') {
    Push-Location (Join-Path $suite $name)
    try {
        ./build.ps1
        python -B -m unittest discover -s tests -p bootstrap.py
        if ($LASTEXITCODE) { throw '入口自测失败' }
    } finally { Pop-Location }
}
python -B .local/cpu-suite/author/scripts/benchmark.py base --game-dir $root --user-dir $user --save $save
if ($LASTEXITCODE) { throw '无补丁参考失败' }
$ref = (Get-ChildItem .local/cpu-suite/author/.local -Directory -Filter 'base_*' |
    Sort-Object Name | Select-Object -Last 1).FullName
Copy-Item -LiteralPath .local/cpu-suite/author/.local/custom-cache -Destination .local/cpu-suite/candidate/.local -Recurse
$opts = @{GameDir=$root; Save=$save; UserDir=$user; Reference=$ref}
./scripts/cpu_matrix.ps1 @opts -Masks 31 -Audit
./scripts/cpu_matrix.ps1 @opts -Masks 31
./scripts/cpu_matrix.ps1 @opts -Masks 0,1,2,4,8,16,16,8,4,2,1,0,16,8,4,2,1,0,0,1,2,4,8,16
```

0 运行未经修改的作者包。其余按位相加，1 为动作周期表与地区目标预筛选，2 为修正节点的空来源调用，4 为人口统计资格循环，8 为增长定点尾段，16 为消费修正乘法。31 旁路与 31 实写预检都不计入筛选。脚本按包切换安装，退出时卸载本轮文件。仅使用标准入口和独立的空白安装位置。除任务 DLL 外的五个文件都必须相同。

[复算器](../scripts/cpu_report.py)使用完整精度的起止时间和逐项运行回执。传入 `python -B scripts/cpu_report.py <无补丁参考目录> <按时间排列的24个正式目录>`。核对每个启动的状态、安装摘要、模拟、存档、错误多重集、线程、实际渲染设备和 481 个计时点，不接受旁路、重复采样或无实际命中的运行。各分项共享四轮主线数据，不能把它们当作完全独立的重复实验。

四对倍率中位数大于 1 即列入暂定正收益组，方向、胜率和 10% 目标单独报告。将这些位按或合并，以 0、按位逐个移除的候选、完整组构成新列表，去重后用 `cpu_report.order` 生成镜像顺序。用新进程完成全组复测，调用复算器时加 `--arms <新列表，逗号分隔>`。移除对照的倍率是缺少该项的时间除以完整组时间，大于 1 才表示保留它有利。已通过的慢轮也必须计入。

本次正收益位只有 1，复测使用 `-Masks 0,1,1,0,1,0,0,1`，复算用 `--arms 0,1`。另外一组将五项强制合开，使用 `-Masks 0,31,31,0,31,0,0,31` 和 `--arms 0,31`。若要直接比较另四项叠加到 AI 上的增量，使用 `-Masks 1,31,31,1,31,1,1,31` 和 `--arms 1,31`。各自仅传入该组的目录。运行证据与存档只保留在本地，原始记录不得提交到仓库。

如果同时有其他程序运行，可将 `-MonitorLoad` 用于整组重测。启动前按 3 秒区间观察系统 CPU，低于或等于 20% 时开始，最多等 90 秒。计时期间每 250 毫秒采集系统累计 CPU，按同一时钟与游戏进程累计 CPU 时间对齐。游戏外占用估算为总忙碌时间扣除游戏 CPU 时间，再除以所有逻辑处理器的总时间。仅记录整体计数，不采集其他程序名称。启动前低负载无法保证计时期间持续空闲，应同时查看每轮的负载记录。重测组与原组应分别复算，不拼接样本。

覆盖五个开关的附加移除实验使用 `--arms 0,30,29,27,23,15,31`，分别对应主线、去掉 AI、去掉修正节点、去掉人口统计、去掉增长、去掉消费修正、五项全开。用镜像次序启动 28 个进程。若在两局之间暂停去完成其他整组复测，按原先次序恢复，只传入该组的目录，记录中断及可能的负载变化。复算器中 `leave_one_out` 按删减版时间除以全开时间，反映保留该项的收益。`removal` 按全开时间除以删减版时间，反映移除收益。两者逐对计算后取中位数，不对已汇总的中位数求倒数。

**AI、人口统计与增长。** 掩码 `13 = 1 + 4 + 8` 同时关闭修正节点和消费修正。复现时可将上方无补丁参考命令和参考目录中的 `author` 都换为 `candidate`，跳过缓存复制。此时游戏仍未安装补丁。准备好 `$opts` 后，先做原生旁路核对，再启动正式计时。

```powershell
./scripts/cpu_matrix.ps1 @opts -Masks 13 -MonitorLoad -Audit
./scripts/cpu_matrix.ps1 @opts -Masks 0,1,13,13,1,0,13,1,0,0,1,13 -MonitorLoad
```

排除旁路后，将 12 个正式目录按时间顺序传给复算器并加 `--arms 0,1,13`，得到两种配置相对作者主线的倍率。再保持顺序只取掩码 1 和 13 的八个目录，以 `--arms 1,13` 复算人口统计与增长相对单开 AI 的合计增量。这两项一起变化，无法据此拆分各自贡献。

### 人口、市场和投资的显存常驻对照

使用独立的 Windows 1.15.3 游戏副本、无 Mod 的 1836 年存档和 DX11。在游戏退出时用 `./build.ps1 -OrderedBatch -AiSchedule` 构建，执行 `python -B -m unittest tests.bootstrap tests.test_resident` 并运行 `./.local/resident_driver_test.exe 0`。用 `compare_patches.py pin` 固定对照和候选的六个安装文件，若工作树含未提交改动，另记实测任务 DLL 的摘要。正式速度比较的所有组只安装这一种候选包。

`--market-device 0 --render-on-cuda` 是显式的单机测试选项，在自选档的 tuned 进程内选择与 CUDA 序号对应的 DXGI 适配器，自动开启 `--verify-adapter`。启动前用 `nvidia-smi --query-gpu=index,pci.bus_id,driver_model.current,pcie.link.gen.current,pcie.link.width.current --format=csv` 确认实际链路，在游戏负载下重复核对。序号可能重排，应按 PCI 地址匹配。选卡仅在带 `-OrderedBatch` 的追踪会话中生效，退出不改变系统或玩家设置。无补丁参考可使用系统选定的渲染卡，需单独核对设备，仅作正确性参考。

在下列示例中将变量设置为隔离游戏根目录、输入存档和只读设置目录。先用 `base` 在没有安装补丁的副本上建立独立参考，确保模拟与存档检查都已成功。部署测试包后运行下列独立进程。

```powershell
$opts = @('--game-dir', $root, '--save', $save, '--user-dir', $user, '--market-device', 0, '--render-on-cuda')
python -B scripts/benchmark.py tuned @opts --upstream resident-check --upstream-mask 5
python -B scripts/benchmark.py tuned @opts --upstream resident-full --upstream-mask 5
```

先检查 `resident-check`，各消费点必须有原生对照结果，误差为零后再运行其他模式。`resident-full` 强制重新上传本轮全部观察到的数值并重算相关结果，用于核对增量策略，不参与下面的速度配对。两条数值链使用掩码 5，常驻模式始终使用显存和显式复制，不需要 `--upstream-copy`。

| 组 | 在 `python -B scripts/benchmark.py tuned @opts` 后追加 | 用途 |
|---|---|---|
| S | 无 | 同包默认路径 |
| C | `--upstream resident-cpu --upstream-mask 5` | 同算法 CPU，保留镜像、索引和消费校验 |
| G | `--upstream resident-gpu --upstream-mask 5` | 独立测量常驻 CUDA |
| A | `--ai-schedule region-cpu` | 仅 CPU 动作周期表和地区筛选 |
| X | `--upstream resident-gpu --upstream-mask 5 --ai-schedule region-cpu` | 两条数值链与 CPU AI 同开 |

按 `S C G A X X A G C S` 和 `X A G C S S C G A X` 运行两组镜像顺序。任取两种模式，按原顺序抽出八轮即得到 ABBA、BAAB。每轮都要保留通过质量检查的慢样本。运行 `python -B scripts/resident_compare.py <清单> <无补丁目录> <20个按时间排序的目录>`。复算器核对进程、启动时钟、构建、设置、输入、设备、工作线程、有效 DLC、检查点、错误增减和计时点。SG 是常驻路径相对默认的收益，CG 对比同算法 CPU，AX 只看 AI 优化基础上加 CUDA 的增量。各组共享测量，不能相乘。

在 `upstream_metrics` 中，`words_seen` 是主机读到的候选数值字数，`patches` 是变化字数，`upload` 另含地址、作业和包头。`download` 只含实际返回的数值。`batches` 为设备批数，`launches` 包括更新、生产、消费三个阶段，空阶段不发射。`blend_jobs` 为投资预计算项数，`ai_reused` 只计直接读旧市场列的预计算项，均不能当作实用次数。最终看 `need/market/statistics/investment` 各自的 `checked`、`used`、`fallback`。同一结果可在不同决策中多次使用。计时窗取完整的 120 游戏日，工作量在窗内完整采样之间差分。退出并卸载的操作同下方双链实验。

### 多州异步提交与任务级发布

**增量旁路。** 使用 `-OrderedBatch` 版本，在同一隔离游戏副本运行无补丁参考和 `--upstream phase-check --upstream-mask 5 --market-device 0 --render-on-cuda`。不加 AI 选项。显卡校验合并同一进程的 `debug.log` 和按编号轮转的调试日志，要求唯一适配器名称与进程实际运行的 3D 引擎 LUID 一致。用以下命令复核，不输出加速倍率。

```powershell
python -B scripts/phase_stats.py <无补丁参考目录> <分页旁路目录>
```

- `captured_rows` 与 `captured_terms` 是实际成功构造的州内人口行和展开项。与原生返回值一致的州次数用 `validated`，采集失败单独列 `uncaptured`。设备入队的 `state_rows` 不能视为实际优化写回。首次增长发生前的拒收也需另报。
- `row_pairs` 是同州相邻有效快照中可按完整句柄匹配的行。位置、规模、权重的变化可以重叠。按相同输入免算的理论贡献数为 `kept_terms`。若实际选择整州重建，`rebuilt_terms` 也包含这些贡献。不能将理论可复用量视为实际节省量。
- `ww21`、`ww22`、`ww121`、`ww122` 为控制线程从开工至实际汇合结束的纳秒累计，包含旁路、核验与等待，不包括未进入该区间的外部依赖。生产、采集、增量参考和原人口循环的分片耗时存在并发或包含关系，不得求和为整局时间。报告按完整采样间隔估计这四个区间占比，仅用于筛查。
- `missed_writes` 比较上轮已经收集的规模对与登记后当前值。零遗漏不证明所有生产路径已覆盖。若检查点、错误多重集或实际加载内容不符，脚本返回 1。记录不完整返回 2。

**Mod 适用范围。** 普通启动不启用这套实验，游戏脚本没有可直接提交 GPU 作业的接口。带 Mod 的单机自选档可先单独检查 `--upstream phase-check --upstream-mask 5`，省略 `--ai-schedule`。这只覆盖数值链和投资加权。含 `region-cpu` 或 `region-check-cpu` 的组合要求 `enabledMods` 为空并核对原版脚本，纯界面 Mod 也会被这一检查拒绝。当前五组复算器仅接受无 Mod 记录。测试具体播放集时，先固定加载顺序与内容摘要，两次无补丁回放确认可重复，再逐项核对旁路、实写和停用回读。若 Mod 改动需求定义、州或人口规模、AI 触发器或读取时点，须另核对容量、实际命中和首读边界。仅通过参数检查不能证明兼容。

使用同一 1.15.3 隔离副本、无 Mod 输入、DX11 和 `-OrderedBatch -AiSchedule` 测试包。按上面的同卡方法指定 CUDA 0 与 `--render-on-cuda`，对照进程也使用同一渲染卡。无补丁参考使用 `base --vram-stats` 和相同的游戏副本、存档与设置目录。参考仅读取正确性。

```powershell
python -B -m unittest tests.bootstrap tests.test_phase_stats tests.test_upstream tests.test_resident tests.test_need_stats
./.local/phase_driver_test.exe 0
python -B -c "from pathlib import Path; import json,sys; sys.path.insert(0,'scripts'); import compare_patches as p; print(json.dumps(dict(candidate=p.manifest(Path('dist'),sys.argv[1]))))" (git rev-parse HEAD) |
    Set-Content -Encoding UTF8 .local/phases-final.json
```

离线设备测试包含 2,048 个州、32,768 行人口、重复成员、变更刷新、国家前缀、AI 双周期表和命令槽复用。市场分派前将主机端的州输出置零，市场与投资结果仍须和 CPU 一致。这个检查区分了引用设备页和误用主机回传值。

部署到隔离目录后，每轮用 `python -B scripts/benchmark.py tuned @opts` 独立启动，按下表追加参数。先做 V 和 W。对照无补丁参考核验输入、线程数、DLC、适配器、错误多重集、检查点和模拟摘要。V 使用 `compare.inspect_run`，不能作为性能证据。V 和 W 均不参加正式计时。

| 标记 | 追加参数 | 计算范围 |
|---|---|---|
| V | `--upstream phase-check --upstream-mask 5 --ai-schedule region-check-cpu` | GPU、CPU 及原生旁路 |
| W | 同 F | 实写预检 |
| S | 无 | 同包默认 |
| A | `--ai-schedule region-cpu` | 仅 CPU 动作表与地区筛选 |
| H | `--upstream phase-cpu --upstream-mask 5 --ai-schedule region-cpu` | 同算法 CPU 任务链与 CPU AI |
| B | `--upstream phase-gpu --upstream-mask 5` | GPU 任务链，含投资加权，不启用动作表或地区筛选 |
| F | `--upstream phase-gpu --upstream-mask 5 --ai-schedule region-cpu` | GPU 任务链，附加 GPU 生成的动作表和 CPU 地区筛选 |

正式组依次运行 `S A H B F F B H A S` 和 `F B H A S S A H B F`。用 `python -B scripts/resident_compare.py --phases .local/phases-final.json <无补丁参考> <按时间排序的20个正式目录>` 复算。只比较相同构建。SB 估计不加动作表和地区筛选的任务链效果，AF 在已有 AI 组合上测新增效果，HF 在保留任务组织与 AI 的情况下比较计算设备。SF 包含 AI 与其他改动，不单独归给 GPU。

**验收。** `early` 记录对受监测未发布向量的提前访问，`missing_join` 检查真实回调和汇合位置，`stale`、`mismatch`、`timeouts` 任一非零均拒绝。四个任务都须真实到达汇合位置，生产、实写、人口、投资及国家累计均须有对应覆盖。用于速度的状态变更和市场变更数量须在完整采样点一致。AI 动作表只在首次见到新布局时建立，`session_tables` 统计含预热的进程记录，不能用窗口内新建表的次数推算 AI 命中量。使用 `action_counters` 检查实际查表和地区应用次数。

### 任务 21 整州需求

复用上节的 `-OrderedBatch -AiSchedule` 包和同卡参数 `$opts`，不启用 AI 实验。无补丁参考使用相同输入、DX11 和 `base --vram-stats`。正式测速仅装一套包，在部署前固定六个文件。运行时使用 `--market-device 0 --render-on-cuda`，同时确认负载时的 PCIe 链路。完整对照基于同一组原生任务，未同时开启常驻人口、市场或投资选项。

```powershell
python -B -m unittest tests.bootstrap tests.test_need_stats tests.test_upstream
./.local/need_driver_test.exe 0 0
./.local/need_driver_test.exe 0 1
python -B -c "from pathlib import Path; import json,sys; sys.path.insert(0,'scripts'); import compare_patches as p; print(json.dumps(dict(candidate=p.manifest(Path('dist'),sys.argv[1]))))" (git rev-parse HEAD) |
    Set-Content -Encoding UTF8 .local/needs-build.json
```

两个离线用例分别请求映射和显式复制。部署到隔离游戏副本后，先运行 `python -B scripts/benchmark.py tuned @opts --upstream needs-check --upstream-mask 1`。每个州先对照 CPU 与设备的全部输出，再让原生循环写回，退出该州时核对原版最终向量。用 `compare.inspect_run` 将旁路与无补丁参考逐项核对，旁路不参与测速。数值差异、缺少真实计算、跨会话结果和不完整回执均不得用来报告提速。

正式顺序为 `S N P P N S`、`P N S S N P`。每轮以单独进程执行 `python -B scripts/benchmark.py tuned @opts`。S 不加参数。N 加 `--upstream needs-cpu --upstream-mask 1`，P 加 `--upstream needs-gpu --upstream-mask 1`。默认允许映射，无法映射时驱动改用拷贝。若选用 `--upstream-copy`，在旁路及所有 P 轮保持一致。复算命令为 `python -B scripts/resident_compare.py --needs .local/needs-build.json <无补丁参考> <按时间排列的12个正式目录>`。SN、SP 分别以 S 为基准，NP 衡量同算法下 P 相对 N 的增量。

在 `upstream_metrics` 中，`calls` 是到达已核实数值区间的州数，`checked` 与 `applied` 区分核对和实写。`rows` 是人口行数，`items` 是同州复用权重范围后打包的项数，`terms` 是逐人口展开后的逐项乘法数。每次发射有 1,536 字节描述区，每行 40 字节，每个权重项 16 字节。无超时的设备回执必须满足 `download = columns × 8`。映射模式的字节数是逻辑缓冲长度。单独统计 `combined`（包含多州的发射数）、`peak_states`、`peak_rows` 和 `peak_terms`，三个峰值可能来自不同发射。参见[实测与适用范围](RESULTS.md#任务-21-整州需求乘法与归约)。

#### 连续运行的任务 21 线程束

使用上面的同包清单生成方法，清单另存为 `.local/persist-build.json`。设备必须能映射锁页内存。先执行 `./.local/need_driver_test.exe 0 0`，确认实际输出 `mapped=1`，并且出现同一线程束连续回复和内核轮换测试的通过记录。离线测试覆盖 16 个通道、同一通道上重复提交和在交接时尚未处理的请求。再以 `--upstream persistent-check --upstream-mask 1` 做独立原生旁路，核对每次退出州回调时的完整向量。此模式不接受强制复制。

正式顺序为 `S N P R R P N S` 和 `R P N S S N P R`。S、N、P 沿用上节的同包默认、CPU 和映射合批 GPU，R 选择 `--upstream persistent-gpu --upstream-mask 1`。保持 GPU、渲染、存档和六个安装文件不变。用 `python -B scripts/resident_compare.py --persistent .local/persist-build.json <无补丁参考> <16个按时间排序的正式目录>` 复算。PR 比较合批与连续服务，NR 比较相同算法的 CPU 和连续服务，SR 比较默认和连续服务。此处 R 同时改变了设备服务与写回位置，不能单独归因。

- `posted` 是发出的请求数，`repeated` 只统计同一线程束在同一次内核执行中处理第二个及以后请求的有效回执。`peak_serial` 是截至采样末的进程峰值。`ready_at_return` 是原生函数清理结束、调用线程首次检查时已到达的结果数，不能用旁路的这一比率推断实际采用模式。
- `flight_ns` 包括主机拷贝、清理与首次读取之后的等待，`wait_ns` 仅为清理后的等待，两个累计量有重叠。多个分片可以并行等待。`service_ns` 在连续模式中包括空闲轮询和内核交接，不能拿它当作有效计算时间。计数 `late_cpu` 单列越过清理后用安全副本补算的次数。
- 评估功耗时用相同采样周期覆盖所有配置。按 PCI 地址通过 NVML 取整卡功耗、温度和设备利用率，以 `data.csv` 中落入计时段的首末主机时间戳截取。每轮独立求均值，再对四轮等权平均。忙碌率包含空闲轮询及渲染，不能解释成计算单元占用率。测量不替代交互帧时间和真实家用显卡复测。

### 写入变更驱动的常驻计算

沿用上节的标准实验包、CUDA 0 同卡选项和 `$opts`。无补丁参考须使用 `benchmark.py base --vram-stats` 并指定同样的游戏副本、输入存档和设置目录。正式轮次的选卡选项会自动开启显存采样，若参考缺少采样，整组复算会拒绝比较。先运行 `python -B -m unittest tests.bootstrap tests.test_resident tests.test_upstream` 和 `./.local/resident_driver_test.exe 0`。后者用相同上传包逐项比较 CPU 与显卡输出，覆盖位图重复登记、并发写入、跨字边界、单次 131,072 行和常驻页复用。

在部署前保存这一套包的六个文件摘要。以下命令从仓库根目录运行，提交号用于定位源码基点，未提交改动下须另记实测任务 DLL 摘要。

```powershell
python -B -c "from pathlib import Path; import json,sys; sys.path.insert(0,'scripts'); import compare_patches as p; print(json.dumps(dict(candidate=p.manifest(Path('dist'),sys.argv[1]))))" (git rev-parse HEAD) |
    Set-Content -Encoding UTF8 .local/change-build.json
```

在干净的隔离副本部署该包。先运行 `python -B scripts/benchmark.py tuned @opts --upstream change-check --upstream-mask 5` 核对人口消费、统计、市场和投资四个读点。旁路使用原生结果，读取 `compare.inspect_run` 逐项对照无补丁参考的输入、检查点、模拟摘要、错误多重集和设备，禁止用它计算加速比。

正式轮次顺序为 `S G D J J D G S`、`J D G S S G D J`。每轮以新进程执行 `python -B scripts/benchmark.py tuned @opts`。S 不加选项，G、D、J 均加 `--upstream-mask 5` 和 `--upstream`，后者分别选择 `resident-gpu`、`change-cpu`、`change-gpu`。本组不打开额外的 AI 动作表或地区筛选。使用 `python -B scripts/resident_compare.py --changes .local/change-build.json <无补丁目录> <按时间排列的16个正式目录>` 复算。GJ 检查重构相对旧常驻 GPU 的增量，DJ 检查设备相对同算法 CPU 的增量，SJ 检查整局收益。

| 计数 | 含义 |
|---|---|
| `intents / merged` | 已登记人口可写请求和登记时已有待处理位的次数。一个登记可能没有净变化。 |
| `repairs / seeds` | 首读核验不符而重新登记的人口行数，以及完整构表次数。首次构表可发生在预热时。 |
| `delta_rows / delta_jobs / delta_batches` | 扫到的待处理槽、确有变化的作业、非空人口增量包。每包上传 `32 + 16 × N + 16 × ceil(N / 4)` 字节，回传 `16 × N` 字节。CPU 对照不产生设备流量。 |
| `state_marks / state_rows / state_skip` | 州写入登记、去重后的州槽和免于构包时比较的需求列单元数。 |
| `deferred / blocked / peak_wait_ns` | 分片首次读取次数、首次读取时结果尚未发布的次数、截至采样末端的进程等待峰值。多个分片可同时等待，不将等待总和计入整局墙钟。 |
| `publish_ns` | 设备或主机计算完成后更新主机镜像的耗时，未包含原生消费点复核和写回。 |

### 任务 121 整批人口统计

沿用下方双链的隔离目录、构建和同卡参数。关闭其他实验开关，掩码固定为 4。每轮启动新进程，用同一份 120 日无补丁参考检查模拟和存档摘要、错误增减和时点合并。先运行 `census-check`，核验正常后才运行实写对照。

```powershell
./.local/census_driver_test.exe $card
./.local/census_driver_test.exe $card copy
python -B scripts/benchmark.py tuned @opts --upstream census-check --upstream-mask 4
python -B scripts/benchmark.py tuned @opts
python -B scripts/benchmark.py tuned @opts --upstream census-local --upstream-mask 4
python -B scripts/benchmark.py tuned @opts --upstream census-cpu --upstream-mask 4
python -B scripts/benchmark.py tuned @opts --upstream census-gpu --upstream-mask 4
python -B scripts/benchmark.py tuned @opts --upstream census-gpu --upstream-mask 4 --upstream-copy
```

无开关为同包默认路径。`census-local` 只在资格循环复用阈值，不组装全表。`census-cpu` 使用与 GPU 一样的整表输入并在 CPU 生成前缀。`census-gpu` 使用 CUDA 服务线程并复核实际传输方式。原有 `chain-prefer --upstream-mask 4` 还替换任务 122 和更多细粒度加法，适合对照调度规模，不能当作相同算法的设备对照。

[统计脚本](../scripts/census_stats.py)按进程与 QPC 对应的共同窗口读取回执。检查 `packs`、`rows`、`waves` 和 `wide`，其中 `wide` 只计实际人口行严格大于 4,096 的 CUDA 发射。`process_peak_state` 与 `process_peak_rows` 是进程峰值。`seen` 为到达五项加法区间的人口行，`checked` 是原生旁路核对通过的行，`prefix` 是实际发布的前缀行。`classified` 为比较的资格列数，`selected` 是选中的列数，`rounded` 是其中复用了整批取整的列数。旁路所有数值只作验证，CPU 整表使用量不计 GPU。`vectors` 是循环入口经过次数，原生回边也经过此处，不能直接比较旁路和替换模式的入口次数。`waits` 为等待共享结果的分片数。

用 `compare_patches.py` 的 `--backend-pair census-local` 比较同包默认与本地阈值复用，`--backend-pair census-cpu-gpu` 比较同输入 CPU 与自动选择传输的 GPU。`census-stock-gpu` 和 `census-stock-copy` 分别比较同包默认与 GPU 自动传输、强制复制。保持同一构建、存档、画质和适配器。

### 替代品求和的独立 CPU 实验

仅限 `-OrderedBatch` 的隔离自选档。两个选项均要求 `--upstream-mask 1`，不得同时启用 AI、投资批次和强制拷贝。普通启动不加载这些额外挂钩。

```powershell
python -B scripts/benchmark.py tuned @opts --upstream weight-check --upstream-mask 1
python -B scripts/benchmark.py tuned @opts --upstream weight-cpu --upstream-mask 1
```

先用 `weight-check` 在非空列表入口计算，在实际循环出口复核累计与末位置，单独验收后再用 `weight-cpu` 测替换。按 `queries` 记录等级内实际管理器解析次数，`edges` 是接纳的原始替代品项，`visited` 是新算法实际检查的项，`present` 为实际命中存在位的项。`attempts` 必须等于 `checked + applied + fallback`。并行生产组的累计纳秒不能当作墙钟，旁路时长不作为速度对照。

### 动态显存页和权重生产的核对

构建 `-OrderedBatch` 后先运行 `./.local/census_driver_test.exe 0` 和 `./.local/census_driver_test.exe 0 copy`。两种传输方式都必须通过动态州目录、超过原容量的行和资格分量、超过 64 种类型、单列修改、重排、缩放、换档和有符号边界测试。主机掩码用同算法 CPU 作为参照。GPU 数值仍要与真实原生读点逐项比较。

- **人口统计。** 沿用下方 `census-mask-check`。主机侧保留每州独立的动态行段，显存分配和回传方式见[动态常驻路径](GPU_DATA_FLOW.md#资格筛选与分片协作)。`checked / seen` 为旁路前缀覆盖率，正式替换另看 `prefix / seen`。`rounded / (rounded + repair)` 仅衡量实际有资格且取整非零的分量。手工核对时同时检查预热期和计时窗，不能将整局峰值或累计超时混入窗口差分。
- **增量通信。** 从新回执读取 `sent_states`（实际作业数）、`patched`（更新的原始字数）、`reused`（显存复用的输入字数）、`retained`（主机保留的结果字数）。`saved_in` 和 `saved_out` 只计无损打包节省的 64 位字数。上行字节为 `40 × sent_states + 8 × (patched − saved_in)`，下行为 `8 × (4 × rows + values − retained − saved_out)`。映射模式只报告逻辑长度。整批不变时 `cached` 增加，不产生发射。`device_peak` 只包含州常驻页，不含收发区、驱动、渲染和主机内存。
- **权重生产。** 同环境另跑 `phase-check`，掩码 5，不叠加 AI 筛选。`w_groups`、`w_levels` 计真实组调用和等级调用。`w_source_terms`、`w_alternatives` 计定义项与替代品结构访问。`w_repeat_terms`、`w_repeat_edges` 是同一次组生产中定义与表长重复的部分，`w_untracked` 非零时不可视作完整。两级耗时 `w_group_ns`、`w_level_ns` 存在包含关系且分片并发。`w_table_hits`、`w_table_misses` 和 `w_copied` 则属于后续人口采集，不能当作生产者已省的工作。

### CPU 与 GPU 的同算法对照和短报告

同一个 `-OrderedBatch` 构建使用三组。A 是同包默认 CPU，B 是 `census-mask-cpu`，C 是强制普通拷贝的 `census-mask-gpu`。B、C 的掩码为 4，三组均开启同卡渲染核验。先在单独的进程运行 `census-mask-check`。固定相同输入、脚本和挂载内容，按 `ABCCBA CBAABC` 执行，每次独立启动并预热，计时 120 游戏日。只比较同算法的两组也可预先指定 `BCCB CBBC`。禁止从失败的十二轮里挑选八轮。

```powershell
python -B scripts/census_pairs.py --brief <无补丁目录> <按时间顺序的运行目录...>
```

脚本逐个复核进程记录和设备回执。加 `--brief` 只输出六行摘要，省略该参数可获取每轮用时、逐对倍率和异常轮次的 JSON。分组后以相邻 CPU 用时除以 GPU 用时，保留四对倍率、两种次序的中位数及胜出次数。实际发布比例取 `prefix / seen`，超时接管保留在分母。状态或错误差异时输出 `timing_only` 并返回 1，只能描述这些进程的耗时。测量缺失、次序错误、条件不匹配或重复运行时返回 2。合格报告也只代表单场景筛查。

**新回执。** `read_rows` 是采集到的行数，`spans` 是非空人口段数，`type_hits` 是段内命中上一次类型定义的次数。`delta_words` 为采集时记录的变化字数，`patched` 还计入合并间隙、密集发送和重新播种。一个 `run_count` 区间占用一个 64 位描述符。每个已发送州的作业头为 72 字节。上行按 `72 × sent_states + 8 × (patched + run_count − saved_in)` 结算。下行继续按有效结果字数扣除留用字和压缩量。旧的 40 字节布局按原协议独立校验。`suffix_rows` 统计从最早变化的位置到州末尾的行数，`qual_changed` 只计发生变化的资格输入位置。

**跨等级依赖。** `weight-cpu` 另作 CPU 侧优化，不能并入这组三臂对照。新版 `shared` 记录通过索引命中的原始项数，`visited` 是实际重新解析的项数，`edges − shared − visited` 是空集合直接排除的部分。命中索引不代表跳过读取当前值。

### 任务 121 压缩资格列的三组对照

沿用同一实验构建和上方的 `$opts`。先独立运行下列旁路，和无补丁参考核对模拟、存档和错误集合。资格位、前缀或向量结果有差异时停止实写。无 CUDA 工具链的离线构建会编译 CPU 差分测试，实机对照使用同一份 `-OrderedBatch` 包。

```powershell
python -B scripts/benchmark.py tuned @opts --upstream census-mask-check --upstream-mask 4
```

共用一组基线可以同时比较 CPU、GPU 和二者的增量。按下表配置，依次执行 `A B C C B A` 和 `C B A A B C`，每轮独立进程并保持输入、设置、构建、适配器相同。任取两种模式，按原顺序选出其八轮就是 ABBA 和 BAAB。三个比较共享样本，不能视为三次独立重复。

| 组 | 在 `python -B scripts/benchmark.py tuned @opts` 后追加 | 计算范围 |
|---|---|---|
| A | 无 | 同包默认任务 |
| B | `--upstream census-mask-cpu --upstream-mask 4` | 多个游戏分片构表，各自在 CPU 生成前缀与保留分量 |
| C | `--upstream census-mask-gpu --upstream-mask 4` | 相同的构表与消费校验，最后一个工作组触发一次 CUDA 发射 |

将 `compare_patches.py pin` 的清单与所有运行目录仅保存在本地，候选清单必须覆盖本组使用的六个安装文件。用 `python -B scripts/census_compare.py <清单> <无补丁参考目录> <按时间排序的12个运行目录>` 复算。脚本检查时钟顺序、重复测量、适配器、工作线程、画质、DLC、输入、模拟、错误和合并采样点。还可用 `compare_patches.py` 的 `census-stock-mask-cpu`、`census-stock-mask-gpu` 和 `census-mask-cpu-gpu` 分别复算每一组四轮。原始整表对照可用 `census-dense-mask-cpu`、`census-dense-mask-gpu`。普通复制通过 `--upstream-copy` 单列，不混入自动传输的配对。

压缩模式额外记录以下计数。

- `candidates = trimmed + zero + values`。依次为完整候选分量、按类型或历史掩码去掉的分量、其余候选中必然取整为零的分量和真正打包的分量。历史缺失不会改变当轮资格。CPU 补算和超时轮必须保留。
- `selected` 包含取整为零的命中列。`rounded` 只统计实际使用的整批非零结果，`repair` 是当前需要、但整批未覆盖或源值已经改变的非零结果。不要用旧整表版本中包含零值的 `rounded` 作为压缩后的分母。
- `helpers` 为各批成功领取任务的分片数之和，`parallel` 为至少两个分片参与的批数。`directory_ns` 已包含在 `pack_ns` 内。CPU 版的 `pack_ns` 还包含分片内的前缀与取整。GPU 版的 `driver_ns` 单列，等待时间在工作线程间重叠。
- `dense_in`、`dense_out` 是按本轮同一批人口重算的旧版布局字节数。`bytes_in`、`bytes_out` 为实际发射的逻辑收发范围。映射时不把它们换算为实测总线带宽。

### 人口需求市场与国家统计双链

Windows x64 1.15.3，单人自选档，保留 DX11、原分辨率和 WDDM。实验包使用 `compute_75`，CPU 参照的离线测试不需要 CUDA。使用独立游戏副本，先跑无补丁参考，再部署。不要在普通玩家安装上执行。下面的 `$root` 是隔离游戏根目录，`$user` 只提供设置和播放集，`$save` 是原始 .v3 的只读来源，`$floor` 是预先固定的空闲显存门槛（MiB）。

```powershell
./build.ps1 -OrderedBatch -AiSchedule
python -B -m unittest tests.bootstrap tests.test_dual
$card = 0
./.local/dual_driver_test.exe $card
./.local/dual_driver_test.exe $card copy
$opts = @('--game-dir', $root, '--user-dir', $user, '--save', $save,
          '--market-device', $card, '--verify-adapter', '--min-free-vram-mib', $floor)
python -B scripts/benchmark.py base @opts
./deploy.ps1 -GameDir (Join-Path $root 'binaries')
python -B scripts/benchmark.py tuned @opts --upstream chain-trace --upstream-mask 5
python -B scripts/benchmark.py tuned @opts --upstream chain-cpu --upstream-mask 5
python -B scripts/benchmark.py tuned @opts --upstream chain-check --upstream-mask 5
python -B scripts/benchmark.py tuned @opts --upstream chain-prefer --upstream-mask 1
python -B scripts/benchmark.py tuned @opts --upstream chain-prefer --upstream-mask 4
python -B scripts/benchmark.py tuned @opts --upstream chain-prefer --upstream-mask 5
```

每次用新进程。逐轮核对原版参考的模拟、存档和错误集合，异常时停止实写。显卡序号按本机设定。先在同档同画质建立渲染峰值，再把预检的 `$floor` 固定为覆盖渲染、计算和波动余量的 MiB 数。6,144 MiB 是旧实验的预检参数，标称 6 GB 显卡不能直接照搬。指定 `--verify-adapter` 后，按 PCI 地址匹配 CUDA 与 NVIDIA 工具，预检选中卡并记录其他卡占用。采集游戏进程的 3D 引擎时间，按实际 DX11 选择的型号匹配 DXGI 设备，再与 CUDA LUID 核对。多个同名设备同时活动或采样缺失时拒绝该轮。仅观察显存增长不足以证明同卡。

| 模式 | 用途 |
|---|---|
| `chain-trace`、`chain-check` | 前者只对照 CPU 与原生出口，后者增加 CUDA 核对。都不替换游戏结果，不可测速 |
| `chain-cpu` | 采用同列布局 CPU 结果。无 CUDA 任务提交 |
| `chain-nowait`、`chain-short`、`chain-prefer` | 分别立即检查、预算 50 微秒、预算 2 毫秒。预算是拒收迟到结果的条件，线程恢复时可能已超过预算 |
| `chain-auto` | 按线程、任务、工作量档和会话代维护历史。先采集 8 个 CPU 样本，失败后每 1,024 次尝试一次探测。拥塞、不可用或不划算时执行本地路径，探测结果不算设备采用 |

掩码 1 为 21→22，4 为 121→122，5 为两链同开。不要同时开启其他上游、投资或 AI 实验。GPU 模式可加 `--upstream-copy` 单独验证复制。记录 `uses_mapping` 的实际值。结束后退出游戏，把本次隔离目录生成的日志移至本地测试目录，执行 `./deploy.ps1 -GameDir (Join-Path $root 'binaries') -Uninstall`，核对安装恢复后再换构建。

**读数。** `run.json` 的 `upstream_metrics` 由 [dual_stats.py](../scripts/dual_stats.py) 从同进程、计时窗内的累积采样差分得到。完整推进用时仍取 120 日的两端。主对照取四项同时结清的采样边界，分别记录实际覆盖毫秒。每次需求乘加或统计加法计一项。`total` 是选定原生区间的 T，`eligible` 是本次构包验证通过的 E，`g0` 和 `g1` 是即时与等待后采用的项数。CPU 承担 T 减两项之和，包含提前旁路和超时接管。`host` 只计列式 CPU 实写。`reused` 只计消费时确实采用的设备页引用。检查、探测、提交和迟到均不能单独证明加速。等待分位数给出直方图桶上界，溢出或无样本时为空，峰值取整个进程。不可把各线程的等待求和当作关键路径。

**复算工具。** 同包按 `compare_patches.py` 的 `chain-nowait-prefer`、`chain-short-prefer` 和 `chain-cpu-auto` 比较，固定设备和参数。正式验证另用 `python -B scripts/dual_acceptance.py <本地矩阵.json>`。顶层 `builds` 使用 `compare_patches.py pin` 的完整输出，另保留未提交源码摘要。顶层 `cases` 以[五档解压后 SHA-256](save/README.md)为键。每档包含冻结的 `mod_names` 列表和 `mods_sha256`、无补丁 `base` 目录、双链优先 `joint` 目录，以及 `main`、`cpu` 两个各 8 个目录的数组。次序均为 ABBA、BAAB，A 分别为作者主线或同算法 CPU，B 为动态分流。路径相对命令运行目录，不能重复使用同一轮。仅在本地保留矩阵、原始输入与记录。

每档按未舍入的 A/B 取四对中位数。单档筛查要求至少 1.03×、三对以上更快且两组中位数均大于 1。仅传五档矩阵时输出历史回归结果，`regression_only=true`，不能通过独立验收。

**独立战局。** 在看到运行结果前另存一份冻结清单。其 `builds` 与评测矩阵相同。`cases` 逐项列出同一组存档摘要、`role`（`regression` 或 `holdout`）、独立战局标识 `campaign`、`mod_names` 和 `mods_sha256`。五个已知公开战局均列为回归。独立集另含未参与开发的原版和模组战局。同一战局的多个日期只能归入同一回归组，禁止在独立集中重复。轨迹来源和冻结时间由实验者核实，脚本无法从存档摘要推断二者。

使用 `python -B scripts/dual_acceptance.py <结果矩阵> --frozen <冻结清单>`。每个 `main`、`cpu` 数组分别提供两套 ABBA 加 BAAB，共 16 个不同进程。每个独立战局的八对主线倍率取中位数，跨战局等权几何平均须严格大于 1.03，按原始整数纳秒的分数乘积比较。回归组不参与均值，但同样可以否决。若某场景两套四对中位数和按正反顺序合并的两个中位数均小于 1，判稳定退化。总体中位数小于 1 但方向不一致则证据不足。两种情况均不通过。CPU 回退轮不得删除。无效证据退出码为 2，未达门槛为 1。该入口只核验真实的 `chain-auto` 两链矩阵，不能把 `phase-check` 诊断套用为速度结果。

正式发布另需真实家用卡、不同场景稳定性、周结算和镜头移动帧时间、暂停恢复与停用补丁后读档证据。脚本不会自动批准发布。

### 与动作周期表和地区筛选合测

`-OrderedBatch -AiSchedule` 同时编译两套实验。CPU 动作周期表与地区过滤沿用 `experiment/ai-region-cost` 的思路和 `87f696b` 的 CPU 实现。仅在原版脚本、无 Mod 的单机固定输入中允许地区筛选。启动和退出均核对脚本哈希。`--ai-schedule region-check-cpu` 保留原判断，`region-cpu` 应用两项优化，`cpu` 只使用动作周期表。部署到隔离目录后可沿用上面的 `$fixture` 参数。

~~~powershell
./build.ps1 -OrderedBatch -AiSchedule -Toolchain "<UCRT64 bin>"
# 先将新包部署到独立基准目录。下列各行是互相独立的进程。
python -B scripts/benchmark.py tuned @fixture --ai-schedule region-check-cpu --upstream verify
python -B scripts/benchmark.py tuned @fixture --upstream gpu --upstream-mask 49
python -B scripts/benchmark.py tuned @fixture --ai-schedule region-cpu --upstream cpu --upstream-mask 51
python -B scripts/benchmark.py tuned @fixture --ai-schedule region-cpu
~~~

人口增长和消费修正在 `gpu` 档对完整输入和会话代都匹配的就绪结果才写回。未命中时 CPU 当行计算并异步收集数值副本。设备按类型量、州修正量完整匹配常驻槽。不同键撞槽时使用批内临时区。`factor_hits` 统计设备侧基础量引用命中，标量的 `gpu` 才是使用了 GPU 回复的实际行数。`adaptive` 不为标量项等待设备。与其他选项组合时仍须单独核对每个启用项的调用和命中。

### 单卡合批、同步和回退

使用默认 WDDM，不需要切换驱动模式、第二张计算卡、长时间驻留的轮询内核或主机与 GPU 共享的原子门铃。此实现仍由 CUDA 驱动执行，构建目标为 `compute_75`。使用 `--market-device` 指定上游计算设备，单张可见 CUDA 卡通常为 0，务必按实际设备枚举和显存采样确认。普通 CPU 组合不依赖第二张卡。

~~~powershell
./build.ps1 -OrderedBatch -AiSchedule -Toolchain "<UCRT64 bin>"
./.local/upstream_driver_test.exe
./.local/upstream_cost.exe
# 部署到同一隔离副本后，使用上文定义的 $fixture
python -B scripts/benchmark.py tuned @fixture --upstream fused-verify --market-device 0
python -B scripts/benchmark.py tuned @fixture --upstream fused-verify --upstream-mask 15 --upstream-copy --market-device 0
python -B scripts/benchmark.py tuned @fixture --upstream fused --upstream-mask 15 --market-device 0
python -B scripts/benchmark.py tuned @fixture --upstream fused --upstream-mask 15 --upstream-copy --market-device 0
python -B scripts/benchmark.py tuned @fixture --upstream gated --upstream-mask 15 --market-device 0
~~~

1. `fused-verify` 先按原生结果核对。`fused` 将一次唤醒时收集到的就绪数值任务合在一次发射内，各块独立计算，不为凑满批次等待。最多 24 个槽，输入上限为 4,096 个 64 位数。海军首步中间表限 1,024 项。超出合批上限的任务沿用单包路径。
2. 合批优先使用可映射的锁页内存。能力检测或映射失败时，或指定 `--upstream-copy` 时，合并到一个连续缓冲区，统一上传和回传。内核只接收数值包和输出区的设备可见地址。时序权属由主机维护，完成同步后才释放数据。
3. 对相互独立且列数至少为 8 的合批归约，CPU 负责尾部四分之一列，GPU 处理前缀。主机用 QPC 计时，短暂等待中使用处理器暂停指令，约 50 微秒仍未就绪就用 CPU 续算缺少的前缀。操作系统抢占可能延长实测等待。迟到的 GPU 结果不能再提交，设备使用结束之前禁止复用该槽。选择、通知和写回仍依赖原生顺序。
4. `gated` 在申请工作区和打包之前检查规模和忙碌状态，按任务维护提交至完成的时延指数移动平均。初始值来自本机微基准量级。只有估算 CPU 用时超过时延的 1.3 倍才尝试设备路径。当前两操作数的统计合并和同步标量直接留在主机。门槛是待校准的实验值，不能作为各型号 GPU 的通用阈值。
5. `waves` 为完成的合批发射数，`grouped` 为其覆盖的请求数，`largest` 为单波最大请求数，`tail` 为 CPU 负责的尾列数，`skipped` 为打包前放弃的次数。`mapped` 是逻辑载荷估计，不能代替 PCIe 流量。各 `*_ns` 字段为最后的时延平滑值。普通整包试验使用独立的 250 微秒限时。计时和取样设置不同于历史版，比较时应固定构建。

#### 同卡复核与检查点分组

`fec2b40` 在 Tesla T10 的 WDDM 设备 1 同时运行 DX11 和上游 CUDA，`--market-device 1`。显存采样显示该卡的专用显存峰值约为 5.14 GiB，其他设备都不足 1 MiB。这里只能说明单卡运行方式可行，未使用 TCC，尚未在家用显卡、AMD 或 Intel 设备上验证。构建使用 NVIDIA CUDA 驱动，CPU 动作和地区组合可单独以 `-AiSchedule` 构建。

同一 1836 年早期存档和 120 日计时窗，关闭投资和 AI 实验。映射与普通传输先分别旁路核对，未发现数值差异。下表为随后三次单轮筛查。两次实际交付用 `fused` 和掩码 15。主线为 `48a90a7`。这三轮与其无补丁基线均为 `7c0094e3`，检查点相同、错误增减为零、计时点无合并。

| 路径 | 秒 | 合并请求 / 发射 | 及时交付 / 超时接管 | CPU 尾列数 |
|---|---:|---:|---:|---:|
| 作者主线 | 16.748 | — | — | — |
| 映射 | 16.993 | 25,461 / 7,473 | 12,852 / 21,078 | 503,304 |
| 合并拷贝 | 22.356 | 9,913 / 2,989 | 74 / 35,665 | 529,176 |

发射数仅计小包，交付和接管还包括单包处理及排队时已超时的请求。两路径超时比例分别为 62.12% 和 99.79%。映射改善等待，但单轮仍慢于主线。完整基准还需反序对照。

**遇到存档头变化时。** 随后 `gated` 和主线复测出现 `3409494f`，存档头增加 `achievement_eligibility=no`，沿用旧参考时两项一致性检查均失败。保留原校验和这两轮的排除记录。重新生成无补丁参考也得到 `3409494f`。用该参考独立检查主线、筛选档及其复跑，`same_simulation` 和 `same_save_state` 均为真，错误增减为零，计时点无合并。未确认环境变化的原因。筛选档两次都在打包前放弃 39,322 次请求，设备实际交付为零，不能计为 GPU 提速。

### AI 评分、立场索引和跨任务合批

使用上面的隔离副本和 `$fixture`，构建 `-OrderedBatch -AiSchedule`。保持单机、五速、原版脚本和完整显存采样。先跑无补丁参考并固定六个部署文件，先核对再写回。下例用可见的 0 号设备，同卡测试要按实际渲染适配器调整。下列命令各自启动新进程。

~~~powershell
./.local/hot_batch_test.exe
./.local/hot_driver_test.exe
python -B scripts/benchmark.py tuned @fixture --upstream hot-profile
python -B scripts/benchmark.py tuned @fixture --upstream mod-profile
python -B scripts/benchmark.py tuned @fixture --upstream wide-verify --upstream-mask 61 --ai-schedule region-check-cpu --market-device 0
python -B scripts/benchmark.py tuned @fixture --ai-schedule region-cpu
python -B scripts/benchmark.py tuned @fixture --ai-schedule region-cpu --upstream stance
python -B scripts/benchmark.py tuned @fixture --upstream cpu --upstream-mask 61
python -B scripts/benchmark.py tuned @fixture --upstream reply-cpu --upstream-mask 61
python -B scripts/benchmark.py tuned @fixture --upstream ready --upstream-mask 61 --market-device 0
python -B scripts/benchmark.py tuned @fixture --upstream nowait --upstream-mask 61 --market-device 0
~~~

| 实验 | 工作范围与读数 |
|---|---|
| P0 `hot-profile` | 保留原生结果。按两个调用点读取 `site0/1`，依次为次数、输入行、通过筛选的行、最大行数、原生微秒数以及五档宽度的调用数。分界为 512、1,024、2,048、4,096。`actions39` 是动作分派数，只有进入具体评分函数才计为一次选择。`bound_us` 估算固定分片调度下删去评分后的末片差值，出现 `outside` 或 `overflow` 时不作完整上限。 |
| P1 `stance` | 仅可配合 `region-cpu`。按完全相同的定义和立场列表复用有序索引。比较未加索引和加索引的同包结果。`defs` 与 `matches` 是缩减前后候选量，`index_used` 是实际缩减调用。 |
| P2 `wide-verify` | 仅配合 `region-check-cpu`，先按原生顺序验证，再将数值副本送入不同掩码的分段。原生已经消费的行可以跨调用攒批。`large_mixed` 才表示同一次发射既超过 4,096 行又使用多类计算。`dropped` 为容量或争用等原因放弃采集的行，不含未凑满的线程局部尾包。`peak_pending` 是已观察到的原生计算区间重叠行数，受采样范围和插桩成本影响。 |
| P2 `ready` | 只接收当次扫描已就绪的矩阵与异步人口包，按原包各自交付。矩阵超出 50 微秒预算由 CPU 接管，人口未命中当行算完。独立预留 64 个人口槽，每槽 128 行。检查 `ready_peak`、`ready_large`、`ready_mixed` 和各类实际 `gpu`，不把后台验证行计作即时交付。 |
| `nowait` | 市场逐州解析时在 CPU 直接累加，全部通过后一次写回。国家统计、世界市场在打包前回到原生。仅人口增长和消费修正使用异步回复，查不到立即本地计算。检查矩阵项 `gpu=timeout=0`、市场 `cpu>0` 和人口实际命中。只测市场可用掩码 1，不启动 CUDA。 |
| 人口 `reply-cpu` | 要求选中增长或消费修正。在相同的 8,192 槽表中，CPU 当行完成后立即按完整输入及会话代发布。复用记录在相应人口项的 `reuse`，全部计入 `cpu`，不启动 CUDA。 |
| P2 `score-cpu`、`score-gpu` | 独立评分对照。设备仅尝试单次 4,096–8,192 行的选择，含打包的等待预算为 100 微秒。未命中条件回到原生或本地计算。没有实际采用结果的运行不能报告对应后端速度。 |
| P3 `mod-profile`、`mod-empty` | 先核对空来源路径的计数是否保持不变。非空来源按线程每 256 次取连续 16 次，比较八槽内同一小段、同地址和完整有序键值。`node_*` 限于 `0x15d9f40` 工作项的调用树，包括其中的递归。独立的 `mod-empty` 只对已核对调用点且来源项数为零时跳过空扫描。 |

外部 `--upstream-mask` 仍按任务选择。49 为市场、增长、消费修正，61 再含国家统计与世界市场。`wide-verify`、`ready`、`nowait` 不接受海军位 2。内部每块只执行一个运算，掩码 1、2、4、8、16 分别表示评分、按列求和、增长、消费系数和修正乘积。统计与两种市场共用求和逻辑，`market_rows` 汇总这三类输入行，不能当作市场调用数。全局 `families` 是历次掩码的并集，不保证五类同时到齐。`--upstream-copy` 可强制合并复制。

`run.json` 记录全程 `upstream_metrics`。有毫秒时间戳的热点实验另以 `hot_window` 报告 120 日计时窗内首末完整采样差。直方图差值不含峰值列。比较时用 `scripts/compare.py` 核对写回组。旁路和诊断只用 `inspect_run` 复核输入、错误与检查点，不能用于计时排名。

按[双补丁验证](#主线与候选的双补丁验证)固定安装清单。同包对照要求每个进程都匹配候选包的六个文件。下面的 A 为 `ready`，B 为 `nowait`，顺序参数对应各自独立的新进程。只用相同任务掩码、显卡、复制与映射方式。分别计算四个 A 用时除以配对 B 用时的倍率，汇总四对中位数，不能先取每组中位数再平均。

~~~powershell
python -B scripts/compare_patches.py abba <清单> --backend-pair ready-nowait <A1> <B1> <B2> <A2>
python -B scripts/compare_patches.py baab <清单> --backend-pair ready-nowait <B3> <A3> <A4> <B4>
~~~

其他同包组合可选 `cpu-reply`（CPU 直算与 CPU 立即发布）、`stance`（地区筛选与额外立场索引）、`mod-empty`（不启用上游实验与空来源捷径）。后两项控制组不能再叠加其他上游实验。

### 投资估价和市场差额的有序批处理

`-OrderedBatch` 单独构建，在投资评分内成批收集商品，按原顺序交付计算结果。[调用链和回退条件](ENGINE_RE_NOTES.md#市场计算的同步边界与可复用输入)列出了作用范围。该构建使用 CUDA 设备 0。实验开关只对有原生跟踪的单机自选存档生效，不能与 `--live-market`、人口任务或其他诊断组合使用。

~~~powershell
./build.ps1 -OrderedBatch -Toolchain "<UCRT64 bin>"
python -B -m unittest tests.bootstrap
./.local/ordered_driver_test.exe
# 游戏已退出，部署到隔离副本后运行
python -B scripts/benchmark.py tuned --game-dir "<隔离游戏目录>" --save "<存档副本.v3>" --user-dir "<只读设置来源>" --ordered-batch verify
~~~

| 参数值 | 提交时机 | 结果去向 |
|---|---|---|
| `verify`、`gpu` | 先根据州列表预取，评分入口再次预测，订单确定时补交 | 前者逐项核对，后者写回已就绪且输入相符的值 |
| `eager-verify`、`eager` | 仅在订单确定后提交 | 分别核对和写回，用于测量预测的贡献 |
| `cpu` | 订单确定后在调用线程计算相同数值副本 | 按相同消费顺序写回 |

同包对照使用 `scripts/compare_patches.py abba` 或 `baab`，清单中的候选包为 `-OrderedBatch` 产物。选 `--backend-pair ordered` 比较 `eager` 和 `gpu`，选 `--backend-pair ordered-cpu` 比较 `cpu` 和 `gpu`。四轮都要匹配同一份候选文件清单，按实际启动顺序传入。

先核对 `run.json` 的 `ordered_counters` 和原版模拟摘要、错误多重集。旁路须有两类有效核对、非零差额，两类写回均为零。确认 `error/mismatch/stale/bad_order` 全为零后再跑相应写回模式。比较工具排除旁路、缺少实际写回或计数与模式不符的记录。对照组同样开启 `--vram-stats`。

`ordered_counters` 覆盖整个进程，耗时只取预热后 120 天。`prefetch_sent` 仅计州列表入口新入队的商品，`prefetch_used` 是来源于这些槽的消费次数，一件商品可多次消费。`early` 也包括评分入口预测时命中已有结果的次数。两者可能重叠，均不能直接推算省时。`late` 包含未就绪和槽冲突。用 `1 - late / (price + market)` 衡量及时覆盖率。`h2d` 为实际上传字节，按 `queued × 1960` 估算同批输入固定长度的上传量。`device_us` 逐批累加，含打包、排队、传输和回收，各流可重叠。

#### 跨候选窗口与并发流

`--ordered-depth` 取 0、8、16、32、64。0 关闭跨候选窗口，保留逐州预取和评分入口预测。非零值只用于 `gpu` 或 `verify`。`--ordered-streams` 取 3、4、6、8，默认 3。流数是允许并行的批次数，预取深度是一次派发中向前查看的候选位置数。超过池长时只看完整个池。固定同一份 `-OrderedBatch` 发布文件，不需要按参数重新编译。

~~~powershell
python -B scripts/benchmark.py tuned --game-dir "<隔离游戏目录>" --save "<存档副本.v3>" --user-dir "<只读设置来源>" --ordered-batch verify --ordered-depth 64 --ordered-streams 8
python -B scripts/benchmark.py tuned --game-dir "<隔离游戏目录>" --save "<存档副本.v3>" --user-dir "<只读设置来源>" --ordered-batch gpu --ordered-depth 0 --ordered-streams 3
python -B scripts/benchmark.py tuned --game-dir "<隔离游戏目录>" --save "<存档副本.v3>" --user-dir "<只读设置来源>" --ordered-batch gpu --ordered-depth 8 --ordered-streams 3
python -B scripts/ordered_sweep.py "<清单.json>" "<对照目录>" "<实验目录>"
~~~

先用 `compare_patches.py pin` 生成主线与候选的清单。扫描中的每一组都要匹配清单的候选包。筛选后用 `ordered_sweep.py <清单.json> <B1> <A1> <A2> <B2> --paired baab` 反向验证。A 固定深度 0、3 条流，B 全程使用同一组参数。也支持 `--paired abba`。与上一版或主线比较时用独立构建及对应清单。

- `engine.csv.ordered` 随引擎采样。脚本核查进程、模式、配置、会话代、计数单调性和错误位。取 120 天窗口内首尾采样差，保存至 `run.json` 的 `ordered_window`。采样跨度 `span_ms` 可能短于完整计时，测速仍取原始 tick 端点。
- `timely` 分母是两次估价和可选市场差额的实际读取次数。`first_timely` 只看每件商品的第一次估价。`no_slot` 是未取得缓存槽的读取，计入 `late`，其他未命中包括结果未就绪、锁忙或票据已过期。
- `sent_cross` 只计跨候选预取新入队的商品。`used_cross` 计这些结果的全部有效读取，允许同一输入重复读取或供其他候选使用。`first_cross` 只计同一派发内目标候选对该商品的第一次估价命中。采样开始前提交的结果可能在窗内使用。三个数字不能直接相除来估算首次命中概率。
- `ahead`、`peak` 分别为整个进程最大预取范围和并发批数。`conflicts` 记录池登记冲突和候选计数不符。遇到覆盖缺口检查 `visited` 与 `candidates`，只为已登记的池计算覆盖率。

#### 市场基础量与订单增量

在同一个 `-OrderedBatch` 包里用 `--ordered-pipeline` 选择阶段。先用 `--ordered-batch verify` 做旁路核对，写回测试使用 `--ordered-batch gpu`。各阶段沿用上一级功能。深度和流数保持一致。

| 阶段 | 增加的工作 |
|---|---|
| `plain` | 对照。上传所有有效行，交付完整结果 |
| `resident` | 独立维护每条流的估价和需求基础量，复用原份额与分母，单独传订单增量 |
| `forecast` | 按商品匹配历史订单，并使用同州同商品的最近基础量更新预测 |
| `priority` | 预取与真实补交分队列，优先调度未来候选，按原生顺序交付 |
| `hybrid` | 将 GPU 计算的基础价格数据同时传回主机，完整结果迟到时尝试用实际订单完成估价 |

~~~powershell
python -B scripts/benchmark.py tuned --game-dir "<隔离游戏目录>" --save "<存档副本.v3>" --user-dir "<只读设置来源>" --ordered-batch verify --ordered-depth 64 --ordered-streams 4 --ordered-pipeline hybrid
python -B scripts/ordered_sweep.py "<清单.json>" "<对照目录>" "<实验目录>" --pipelines
python -B scripts/ordered_sweep.py "<清单.json>" "<B1>" "<A1>" "<A2>" "<B2>" --pipelines --paired baab
~~~

同包比较需要固定深度、流数及候选包的哈希。A 为 `plain`，B 为某一个固定实验档位。用首尾交换的独立进程抵消部分顺序影响。只看各阶段的最快一次会高估收益。

- `full_ready` 为完整结果及时覆盖率。`timely` 还包含混合估价。`mirror_before` 是直接采用变更前价格的次数，`mirror_after` 是用 GPU 基础量和 CPU 当前订单完成变更后估价的次数。两者均不计入 `full_ready`。
- `warm_prices`、`warm_needs` 只计跨批沿用的槽第一次被引用，不重复计算批内共享。`delta_only` 只计所有所需槽都来自更早批次且本批尚未引用的商品。同批其他商品仍可携带基础量补丁。`refs` 是需要用到的需求组数，`edits` 是发送的非零增量数。
- `h2d` 为实际上传量，包含基础量补丁、头和增量。`dense` 按相同任务数和行数估算 `plain` 的上传量。前四档每件回传 24 字节，混合档 48 字节。`d2h` 按完成件数估算，跨采样边界的在途任务可能造成小幅偏差。
- `rebase_hits` 是更新基础量后在评分入口完全匹配的商品次数，不代表全部及时完成。`urgent` 为预取队列新接收的请求，`mixed` 是同时从两条队列取数的批次，`reordered` 指在较晚提交批次之后才观察到完成的较早批次。核对 `bad_order`、`stale`、`mismatch` 和 `error` 均为零。

#### 按规模和命中率分流

使用同一个 `-OrderedBatch` 包，固定存档、渲染设置、预取深度和流数。下面四档都保留显存常驻和价格副本。先用 `verify` 对照原生输出，再使用 `gpu` 允许经校验的结果写回。这里的 `gpu` 表示允许消费 GPU 结果，仍允许 CPU 直算。

| `--ordered-pipeline` | 实验差异 |
|---|---|
| `hybrid` | 上一版对照。遍历州列表、更新历史基础量，全部商品组提取快照 |
| `lean` | 省去州列表预取、基础量刷新及预测副本复制，全部商品组仍进批处理 |
| `size` | 在轻量路径上将 1–2 件商品的组直接留给 CPU |
| `adaptive` | 在轻量路径上将单件商品直接留给 CPU，其余按分组近期命中率、及时率和流占用情况选择执行路径 |

~~~powershell
python -B scripts/benchmark.py tuned --game-dir "<隔离游戏目录>" --save "<存档副本.v3>" --user-dir "<只读设置来源>" --ordered-batch verify --ordered-pipeline adaptive --ordered-depth 64 --ordered-streams 3
python -B scripts/ordered_sweep.py "<清单.json>" "<上一版目录>" "<轻量目录>" "<按规模目录>" "<动态目录>" --pipelines --baseline hybrid
python -B scripts/ordered_sweep.py "<清单.json>" "<A1>" "<B1>" "<B2>" "<A2>" --pipelines --baseline size --paired abba
~~~

最后一条命令的 A 为固定规模，B 为动态分流。两边都使用新进程。与作者主线的比较使用 `compare_patches.py` 的独立构建清单。不要用同包速度代替主线结果。

- `small`、`cold`、`busy_cpu` 分别记录因规模、历史反馈、全部流占用而直接交给 CPU 的商品组。`gpu_vectors` 是进入批处理的组数，允许使用已有缓存或在结果迟到时回到原函数。投机提交的请求数与商品组数不能一一对应。
- `prediction_rate` 为评分时确认匹配的预测位置占比。轻量路径要求预测和实际请求都成功取得同一张有效票据，槽位竞争也可能造成未命中。`acc_stops`、`time_stops`、`reopen` 分别为因匹配率低、及时率低而关闭和重新打开的次数。两项同时不满足时归入匹配率低。`probes` 表示已转到 CPU 后再次试探 GPU 的次数。
- `selected_timely` 只统计进入批处理的读取。`timely` 和 `first_timely` 把原生 CPU 直算读取也计入分母，避免缩小覆盖范围造成虚假改善。`full_ready` 进一步排除价格副本。不把 CPU 直算算作设备命中。
- `gather_us` 累计实际订单入口的分流、快照、入队和训练。`snapshot_us`、`enqueue_us` 是它的子区间。`predict_us` 记录实际订单生成前的预测工作。`dispatch_us` 记录后台线程取得非空批次、打包和提交调用的耗时，与 `device_us` 有重叠。所有计时均为线程累计值，只能逐项比较。

### AI 同步后处理、修正值与写入端观察

两种测试包独立构建。每次安装前保存旧 dist 并按贡献指南卸载。游戏进程均使用隔离副本、无 Mod 设置、自选档和相同显存采样。普通启动不启用新实验。

- 使用 `./build.ps1 -PostStudy` 编译 CPU 候选。调用 `python -B scripts/benchmark.py tuned --save "<存档>" --game-dir "<隔离游戏目录>" --user-dir "<无 Mod 设置>" --post-study 0`。保持 DLL 不变，依次将末尾选项设为 0、1、2、3、3、2、1、0。0 为同构建关闭实验，1 仅跳过无待处理项的 AI 散列表，2 仅调整修正值分块，3 同时开启。检查退出记录的掩码、空处理数和转回原函数次数，并用原有 modifier_changes 核对分块触发。
- 使用 `./build.ps1 -ProducerWindow` 编译观察器。把上述命令的 `--post-study 0` 换为 `--producer-window clock` 和 `--producer-window values`，分别核对间隔及数值。退出摘要写入 run.json 的 study_counters。直方图分为小于 10 微秒、10 至不足 100 微秒和至少 100 微秒。诊断模式不能用于速度比较，未初始化 CUDA 或将数值写回游戏。

### 修正值、AI 查找和上层批量实验

`./build.ps1 -ScopeStudy` 生成独立测试包。与其他编译实验互斥。通过标准部署脚本装入无 Mod 隔离目录，保持相同 DLL，依次以 `--scope-study 4` 诊断和 `0 1 2 3 3 2 1 0` 测速。0 为同构建对照，1 为修正值登记首槽查找，2 为 AI 同步条目预检查，3 同时开启。每轮都要核对文件哈希、输入、会话、错误多重集和检查点，启用相同的显存记录。

~~~powershell
python -B scripts/benchmark.py tuned --save "<存档>" --game-dir "<隔离游戏目录>" --user-dir "<无 Mod 设置>" --scope-study 4
~~~

审计档中两层登记都调用原生插入函数，AI 也完整执行原同步函数。检查 run.json 中的 study_counters 和 scope_details。错误登记命中、可跳过的 AI 处理出现变更、记录溢出、任务归属冲突或工作量不符时，不能接受覆盖结论。审计档不能参与速度排名。计时档中的 direct 与 group_hits 采用每线程 256 项一批的计数，退出时不足一批的尾项不计入。不要用计时档计数替代审计档精确计数。

投资池必须按当前具体派发对象区分，并在原生汇合后结束。直接调用与工作线程回调都要覆盖，保留第五个参数，否则会改变模拟结果。若保存失败、记录不完整或检查点与基准不符，保留失败证据并重跑。详细结果见[本机审计](RESULTS.md#标脏登记同步查找和国家级批量)。

### 人口数值实验

`-LiveMarket` 构建可在完整订单模式下附加 `--pop-jobs`。默认值 0，只计算市场。选择职业资格用 1，迁移份额用 2，政治运动支持度用 4，组合时相加。7 同时启用三者。原版、普通启动、多人游戏、CPU 对照和基础订单模式均不启用人口 CUDA。单机自选档先验证再计时，两个命令各自启动一个进程。

~~~powershell
python -B scripts/test_live.py
./.local/pop_jobs_driver_test.exe --timing
python -B scripts/benchmark.py tuned --save "<存档>" --game-dir "<隔离游戏目录>" --user-dir "<无 Mod 设置>" --live-market full-verify --pop-jobs 7 --vram-stats
python -B scripts/benchmark.py tuned --save "<存档>" --game-dir "<隔离游戏目录>" --user-dir "<无 Mod 设置>" --live-market full-gpu --pop-jobs 7 --vram-stats
~~~

[数值测试](../native/cuda/pop_jobs_test.cpp)逐项对照现有 CPU 实现。每种任务检查 65,280 项，包括长度 1、255、256，覆盖特殊比例、零分母、符号及回绕边界。可选的 `--timing` 使用固定种子的合成数据，对每个批量取 9 组均值的中位数。CPU 为单线程打包数据上的相同算式，CUDA 包含上传、内核、回传和工作线程同步。两侧都不含游戏对象读取、排队或发布。此项仅用于判断延迟量级。

[实时计数](../scripts/live_stats.py)按掩码读取 `qual`、`mig`、`pol`。每组依次为请求、入队、发布、命中、旁路核对、实际采用、批数、批次累计微秒。资格按最多 8 个普通职业一组，迁移按来源与目的地配对，支持度按有正支持的单个人口组。每项上行 80 字节、下行 64 字节。市场的 `h2d` 和 `d2h` 单独统计。任务可跨越计数窗，发布量不能当作实际采用量。采样缺列、计数倒退、校验失败、组内掩码改变均拒绝比较。零命中保留作未获复用的证据。

### 显存余量与对照条件

采集显存或运行实时市场实验时，脚本在游戏启动前通过 nvidia-smi 读取各张 NVIDIA 卡的空闲 MiB。渲染器和计算设备可以不同。实验机测得仅渲染就可能使用 5 GiB 以上，因此默认要求每张卡至少空闲 6,144 MiB，支持按实测环境显式设置 --min-free-vram-mib。读数不可用或不足时本轮不启动。普通未开启这两项的启动流程不受影响。检查只反映启动当时的余量，不保证运行期间其他进程不会分配显存。

### 实测顺序与命令

在相同的无 Mod 输入上依次完成两个旁路验证，检查 mismatch、error、模拟摘要和错误差异。验证通过后分别用 gpu、full-gpu、cpu、full-cpu 运行相同命令。主线也开启 --vram-stats，省略 --live-market。每轮一个独立进程。选取的计算设备序号为 0 到 9，默认 0。自选档和两边对应的 dist 必须一致可核验。

~~~powershell
python -B scripts/benchmark.py tuned --save "<存档>" --game-dir "<隔离游戏目录>" --user-dir "<无 Mod 设置>" --live-market verify --market-device 0
python -B scripts/benchmark.py tuned --save "<存档>" --game-dir "<隔离游戏目录>" --user-dir "<无 Mod 设置>" --live-market full-verify --market-device 0
python -B scripts/benchmark.py tuned --save "<存档>" --game-dir "<隔离游戏目录>" --user-dir "<无 Mod 设置>" --vram-stats
python -B scripts/market_report.py "<运行目录一>" "<运行目录二>" > .local/market-memory.csv
~~~

- 时间结论使用 compare_patches.py 的 pin 和 abba。主线与各候选均须启用同样的显存采样设置。某一构建在组内不得切换计算模式和设备。旁路验证、离线采样与无法证明实际使用 CUDA 的轮次不能作为 GPU 性能证据。
- [实时计数](../scripts/live_stats.py)取 engine.csv.live 在 120 天时间窗内首末有效采样之差。计数约每秒一次，覆盖时间略短于完整 120 日。记录请求、基础行、变化行、零变化、未就绪、锁冲突、替换、实际采用、批量大小和设备耗时。累计计数可能在同一毫秒重复采样，按单调性和进程、会话核验。CPU 侧的 applied 也包含同步填入后立即采用的请求。不能把 CPU 的 applied 当成缓存命中率。
- [显存采样](../scripts/vram.py)每约 250 毫秒从 Windows PDH 的 GPU Process Memory 获取目标 PID 和适配器的 Dedicated Usage 与 Shared Usage，通过 CUDA LUID 映射到设备。记录 vram.csv 和 vram.json。分别报告加载及预热期、正式时间窗和整个进程的专用显存，系统共享内存单列。各设备峰值可能出现在不同时刻。未出现的设备不填零。采样峰值可能低于瞬时峰值，计时窗最大空隙超过 1 秒时不用于比较。计数器参考 [PdhAddEnglishCounterW](https://learn.microsoft.com/en-us/windows/win32/api/pdh/nf-pdh-pdhaddenglishcounterw) 和 [PdhGetFormattedCounterArrayW](https://learn.microsoft.com/en-us/windows/win32/api/pdh/nf-pdh-pdhgetformattedcounterarrayw)。

### 先内部比较，再与原版和主线对照

内部对比先使用 compare_patches.py pin 固定自己的上一版和新版，双方均为 full-gpu。用新版本的同一套 DLL 比较纯 CPU 和 CUDA 时加 --backend-pair full。对应的两档均采用同一套需求及订单逻辑，CPU 版的模拟计算不创建 CUDA 工作线程，渲染仍为 DX11。切换到外部对照前重新固定上游与新版本的构建清单。

~~~powershell
python -B scripts/compare_patches.py abba .local/internal.json "<旧1>" "<新1>" "<新2>" "<旧2>"
python -B scripts/compare_patches.py abba .local/internal.json --backend-pair full "<CPU1>" "<GPU1>" "<GPU2>" "<CPU2>"
python -B scripts/compare_patches.py baab .local/upstream.json "<新1>" "<主线1>" "<主线2>" "<新2>"
python -B scripts/compare_three.py .local/upstream.json "<原版1>" "<主线1>" "<新1>" "<原版2>" "<主线2>" "<新2>"
~~~

[三方对照工具](../scripts/compare_three.py) 每轮按原版、主线和候选目录传参。实际执行顺序可反转。原版用空安装清单、没有本项目的 DLL，执行 benchmark.py base --vram-stats --save。主线与候选用 tuned，在相应独立构建中各自核验。三方间均核对模拟摘要、错误多重集和测量条件。任何一步失败均不发布三方倍率。分别将候选换成 full-cpu 和 full-gpu，可共用完全相同的原版与主线测量。禁止把显存压力不同的历史结果作为同轮输入。

### 估算单次请求的 CPU 成本

[成本模型](../native/cuda/live_cost.cpp)接受一份或多份带单个目标的 .market 输入。不启动游戏或 CUDA。命令使用 UCRT64 编译器。记录中未保留游戏对象地址、完整稀疏位图与线程归属，因此只能用同一数值输入比较局部算法，不能用于整局性能声明。

~~~powershell
g++ -std=c++20 -O3 -Wall -Wextra -static native/cuda/live_cost.cpp -o .local/live_cost.exe
./.local/live_cost.exe .local/cuda/engine.csv.market
~~~

## CUDA 市场计算实验

本分支用独立进程复算单机市场需求。当前 [on_10434d0](../native/economy/market_delta_fast.cpp) 要在调用返回前写好六个结果，调用者可能立即使用。采样只复制已完成的数值。游戏继续使用 CPU 结果，正式版没有 GPU 依赖。请勿把回放吞吐量换算成游戏天数或帧率。参见[实测数据](RESULTS.md#cuda-市场批量回放)。

### 构建与自检

使用 Windows x64、支持 C++20 的 CUDA Toolkit、MSVC x64 和 NVIDIA 驱动。实测使用 CUDA 13.3 与 Visual Studio 2022。默认编译目标为 `sm_75`，可在调用前设置 `V3_CUDA_ARCH`。普通 `build.ps1` 不需要上述 CUDA 依赖。

~~~powershell
.\scripts\build_cuda.cmd
python -B scripts/test_cuda.py --device 0
~~~

自检覆盖 1 至 16 个替代品、零除数、重复目标、整数回绕、负价格、模拟改价和容量保护。集成测试还检查文件截断、损坏样本及篡改的期望值。失败返回非零退出码。CPU 批量算法另外在 [market_delta_fast_test.cpp](../native/economy/market_delta_fast_test.cpp) 与原有独立参考算法比较。

### 用自己的存档采样

按[贡献指南](CONTRIBUTING.md)构建 `./build.ps1 -TaskTiming`，核对启动测试并部署该诊断版。选择与存档匹配的播放集。不要覆盖第三方 version.dll。构建正式版会覆盖 dist，必须在此之前用匹配的 dist 卸载诊断版。对照测试禁止开启采样。

~~~powershell
python -B scripts/benchmark.py tuned --cuda-capture --game-dir "<Victoria 3>" --save "<input.v3>"
.\.local\market_replay.exe ".local\<tuned_run>\engine.csv.market" 0 8
~~~

第二条命令的参数依次为本次运行目录内的样本文件、CUDA 设备序号和 CPU 线程数。也可执行 `python -B scripts/test_cuda.py --capture "<engine.csv.market>"`。首次安装时先阅读本页自选存档说明。若缺少有效单机样本、文件格式不符、GPU 不可用或任何一项不一致，回放器会报告错误。

- 只有显式添加采样选项的 tuned 子进程会收到 `V3PERF_CUDA_CAPTURE=1`。诊断 DLL 复用原有市场入口，不增加第二个钩子。角色为单机、会话代稳定且 CPU 原路径已成功时才可复制数值。宽度超出范围或快照校验不通过时跳过。原版、普通测量和多人游戏不走采样分支。
- [样本结构](../native/cuda/market_sample.hpp) 只包括数值、目标标志和 CPU 输出。固定文件大小为 62,914,584 字节，最多 65,536 条记录，按写入线程领取的序号保存。没有对象地址、游戏内 ID 或路径。文件包含游戏经济数据，只保留在本机。采样自加载时开始，可能早于正式计时窗。先正常退出游戏，再运行回放。采样记录不能证明所有请求能在同一帧并行处理。
- [DeviceBatch](../native/cuda/market_gpu.cuh) 管理独立的 CUDA 流和复用缓冲区。每个请求由一个设备线程计算，定点数运算复用 [market_delta_fast.hpp](../native/economy/market_delta_fast.hpp)。调用上传后必须保持数据存活至同步完成，禁止同时从多个线程改动同一批次。GPU 对照失败时不发布结果。
- [回放器](../native/cuda/market_replay.cu) 分开统计 CPU、设备启动和同步、输入已驻留显存的计算及回传、完整往返。使用页锁定内存，单次比较不包含读盘、启动 CUDA 上下文、首次申请缓冲区、游戏对象提取和游戏状态提交。CPU 小于 128 项时用单线程。
- `unique` 对有效输入字节建立精确索引，哈希冲突仍逐字节比较，输出按原位展开。建表耗时单列。仅同一批次复用。
- `scenario` 保持每条请求的其余输入不变，仅在首个替代品原订单变化量和该值加 1.00000 两种情景之间切换。每条上行 8 字节，下行 48 字节，包含同步。计算前已准备好初始状态。真实游戏尚未证实能复用同样的批次和输入。

### 分批传输与固定输入复用

- `python -B scripts/test_live.py --capture "<样本>.market"` 会测试三条流，传入第二个 `--capture` 可单独验证另一份样本。每个后端先检查所有六个字段，按 32、128、256 项分批，轮换执行次序，预热 3 轮后取 7 轮中位数。首轮使用不同长度，另测换代和同批槽冲突。`upload`、`download` 是最后一轮实际提交的字节数，包含图的对齐空间。
- 用 `./scripts/build_cuda.cmd` 和 `python -B scripts/test_cuda.py --capture "<样本>.market"` 测试固定列回放。`sweep` 的每个槽预先指定第 `i % count` 行，交替更新该行的订单并还原，分别比较 CPU 全算、CPU 常驻、单流 GPU 和三段 CUDA Graph。每个方法先预热两轮，随后计时 16 轮更新与还原，取 32 次中位数。计入按行取数、传输、汇合及六字段恢复。每轮逐项比对，绑定与建图耗时另列。
- `valuation` 使用生成的投资估值输入，固定市场与本地分子、分母的混合结果。只改变两列订单增量，GPU 每项回传一个比值。对照组使用相同的已准备数据。分别测 49、1,024、16,384 和 65,536 个候选，前两轮预热，另 15 轮取中位数。它用于判断传输成本，不能替代游戏中的完整投资评分。
- 固定输入回放要求生产端能在首个结果被读取前交付整批独立数据。变更行号、发现变化、解析对象及维护外部依赖的成本须在接入时另测。

## 主线与候选的双补丁验证

这些实验以 NoFires 主线默认补丁为性能对照。先做离线正确性检查，再决定是否进入游戏测量。上游的未启用补丁对启用补丁流程继续用于默认配置的兼容性验证。所有原始输入、安装清单、程序、日志和样本保留在各自的 `.local/`。

### 五个存档的离线队列对照

1. 固定主线提交，用独立、干净的 Git 工作树保存源码。在两端使用相同的 UCRT64 C++20 编译器。按[存档说明](save/README.md)获取五份真实文件，133 字节的 LFS 指针不能作为输入。此步骤不需要安装 Mod。
2. [queue_fixtures.py](../scripts/queue_fixtures.py) 按年份校验 .v3 哈希。1894、1902 取 ZIP 中同名文件，另外三档使用本地 Rakaly CLI 0.8.29 转换。解析器仅接受这五份存档的队列布局。按国家区分政府和私人队列，保留条目次序，忽略 identity 内层的州。只有明确标记 valid_construction=yes 的条目被模型计入。这个近似不能替代运行时有效性证据。
3. [queue_bench.py](../scripts/queue_bench.py) 从两个工作树包含实际的队列头文件，编译同一份[独立驱动](../native/economy/queue_replay.cpp)。每个国家使用新一代索引，分别构造单队列和本国合计。先用朴素计数检查逐键结果。再分别测只建表和每 16 行查询一次、翻转再还原的混合负载。查询节奏是压力模型。没有从存档虚构海外引用关系。

~~~powershell
git worktree add --detach .local/upstream 5e9bb1567292f15cc8b0dba55f32b0c54b77f873
python -B scripts/queue_fixtures.py --saves docs/save --decoder "<Rakaly CLI 路径>"
python -B scripts/queue_bench.py --main .local/upstream --rounds 10
~~~

计时包含索引维护和实际执行的回退判断。按主线、候选、候选、主线交替，每档取配对加速比中位数，五档等权几何平均。control 使用同一个主线程序对测，runs 为连续计数，ranges 为区间复用，both 同时开启。报告保留在 `.local/queue-results.json`，包括各轮微秒数、输入摘要、编译器与头文件哈希。缺档或核对失败则中止。repeated 和 churn 单列模拟 64 段含重复引用的翻转，不参与五档得分。

### 队列实验开关

- `./build.ps1 -QueueRuns` 在 [QueueCountIndex 和 MultiOwnerCountIndex](../native/economy/queue_eval_fast.hpp) 首次扫描至少 256 项的队列时局部合并连续有效键。换键或结束时调用原有 add_count，不合并实体、不改变地址、建造顺序或状态翻转。
- `./build.ps1 -QueueRanges` 在至少 8 段时缓存上次查询所在的半开地址区间及所属国家和引用倍数。命中必须同时满足步长余数、代次、国家数与区间数。重建索引时失效。跨区间、不同对齐和新增国家均重新检查。
- 两个编译选项可组合。它们只替换已有 queue_eval_fast 内部实现，沿用 bit 61 的角色与作用域检查，不占用退役位，不改变默认构建。每次构建前先保存需要的 dist 副本。运行 `python -B -m unittest tests.bootstrap` 验证对应构建。
- 诊断版加上 `-TaskTiming` 后，在有引擎跟踪时额外生成 `engine.csv.queue`，原 75 列不变。检查进程 ID、单队列与国家扫描、翻转、失效、长扫描次数、减少的累加次数和区间复用次数。该文件用于诊断，不能用于正式计时。常规运行的诊断摘要也会标记实验计数。只看到旧队列总命中无法证明新路径运行过。

### 无 Mod 实机对照

[compare_patches.py](../scripts/compare_patches.py) 支持两个都启用补丁的自选存档运行。先在代码干净、来源可核验的工作树分别构建并记录两个完整提交，固定六个文件的哈希。提交号由操作者提供，脚本核验各自构建产物。默认只允许任务 DLL 发生变化。如确实需要其他差异，重复传入 `--allow` 声明全部变动模块。保留每次安装对应的 dist 与独立游戏目录，不覆盖已有的第三方入口。

~~~powershell
python -B scripts/compare_patches.py pin "<主线 dist>" "<主线完整提交号>" "<候选 dist>" "<候选完整提交号>" | Set-Content .local/pins.json -Encoding utf8
python -B scripts/compare_patches.py pair .local/pins.json "<A 目录>" "<B 目录>"
python -B scripts/compare_patches.py abba .local/pins.json "<A1>" "<B1>" "<B2>" "<A2>"
~~~

按本页自选存档方法，在每个工作树对自己的 dist 使用 tuned，A 为主线，B 为候选。选同一无 Mod 存档和设置，固定实际挂载 DLC、图形后端和线程数，有画面五速 120 日，关闭采样。测量时禁止启动其他游戏或并行运行 tests.bootstrap，它会创建同名测试进程。ABBA 支持多个四轮组，检查重复记录、跨轮条件、检查点模拟哈希和错误多重集。输入或运行证据不全时退出码 2，模拟或错误不符时退出码 1 且不输出有效倍率。

总耗时采用 481 个连续时点的首尾差。复用 mp_compare.pace 报告周结算 00 至 06 时和跨月 18 至 06 时区间，日志合并的时点单列。局部停顿已经包含在总耗时内。根据独立重复结果判定，配对方向不一致时报告证据不足。发布默认配置前，仍需通过原有 compare.py 的标准验证和保存后停用补丁读档检查。

### CPU 与 GPU 共用的增量结构

[Resident 与 Journal](../native/cuda/market_resident.hpp) 分离不变数据和订单变化。固定槽保存基价、权重、上下限、需求差、原始裁剪结果与当前权重。变化记录保存请求序号、紧凑值数组起点和行掩码，每个请求只出现一次。变化值是替换后的完整增量，按置位行号升序输入。分母变化后重新归一化整个请求。原始需求、商品顺序、目标、限制、除数或归属改变时必须重建。

[Hybrid](../native/cuda/market_hybrid.cuh) 把按序排列的请求分成 GPU 前缀和 CPU 后缀。固定分工贯穿同一代。GPU 异步接收变化行时 CPU 并行处理其余部分。两边完成、代号核验后才按原序发布输出。首次提交后，生产端若能保证下轮槽位、行掩码及次序完全相同，可以使用同代的 Pattern 重传数值。形状改变时建立新 Journal，旧令牌立即失效。该实验对象要求单一调用方串行管理，不能让其他线程无同步地更改代号。异常后丢弃未提交结果，重新绑定新一代。

运行本页 CUDA 自检和回放即可看到 resident 和 pattern 两组。one 表示每个请求改任意一行，sparse 每 16 个请求取一个并改其全部行，dense 改所有行。三组在原值和加一个定点单位之间交替。cpu、gpu、split 分别表示 CPU 全算、GPU 全算和前 75% 请求交 GPU。resident 包含每轮建立索引、打包和回传，pattern 单列连续数值准备成本 gather_us，另报初次绑定与首轮成本。CPU 和 GPU 均可复用同一份预计算。它们是独立进程的情景实验，游戏仍由 CPU 提交结果。

## 场景与输入

首页展示的是 **v0.4.1 在 DX11 下的五组 120 天实测**。[开发测试存档](save/README.md)通过 Git LFS 按需下载。仓库不提供游戏、Mod 副本或原始运行目录。只克隆仓库可以跑离线单测，无法直接重跑全部历史场景。

下表列出 [scripts/benchmark.py](../scripts/benchmark.py) 当前支持的参数。每个参数都要分别用于 `base` 和 `tuned`。指定年份不能代替匹配的输入文件。

| 首页场景 | 参数 | 当前测量窗口 | 额外输入或限制 |
|---|---|---|---|
| 1894 · 轻量档 | `--year 1894 --navy-copy` | 120 天 | `warm/save games/input.v3` 须匹配 `INPUT_HASH`，另需两份固定海军 Mod |
| 1902 · 多线战争档 | `--war 1` | 120 天 | 1 月战争存档、对应运行清单和海军 Mod 副本。7 月档是另一场景 |
| 1920 · 大型 Mod 后期档 | `--year 1920` | 120 天 | `iw1920` 下的存档、清单及匹配的 Mod |
| 1878 · 多人联机档 | `--year 1878` | **60 天** | 依赖 `vc1878` 存档、清单及 Mod。该命令不能复现首页的 120 天窗口 |
| 2009 · 现代剧本档 | 暂无入口 | 不适用 | 仅有历史结果 |

路径相对于本地 `.local/`。所有场景均需 `warm/pdx_settings.json` 和预热后的 `warm/shadercache`。海军场景还需 `warm/content_load.json` 和 `navy/` 下的对应副本。具体输入检查见 `fixture_save()` 和 `replay()`。当前脚本设置半年自动保存，历史 1878 和 2009 两组使用每月自动保存。

## 运行一组对照

1. 使用 Windows x64、Steam 游戏 1.15.3、Python 3.11+ 和 `psutil`。若游戏不在 [scripts/v3.py](../scripts/v3.py) 的默认路径，两组均加上 `--game-dir "<Victoria 3>"`。
2. 准备匹配的输入，按贡献指南部署正式版并保留相同的 `dist`。关闭游戏，确保没有未消费的启动凭证。脚本会移动并复用着色器缓存，依次运行各组，不要并发测试。
3. 以 1894 档为例，在仓库根目录执行以下命令。记录每轮打印的运行目录，比较时将占位符换成对应路径。

```powershell
python -B scripts/benchmark.py base --year 1894 --navy-copy
python -B scripts/benchmark.py tuned --year 1894 --navy-copy
python -B scripts/compare.py ".local/<base_run>" ".local/<tuned_run>"
```

一次 A/B 只能说明本轮差异。做 ABBA 时，再按 `tuned → base` 跑一对，两次比较均把原版目录放在前面。保留每轮结果、测试顺序和汇总方法。比较前固定硬件、渲染后端、Mod 内容及顺序、自动保存周期和工作线程数。预热首月，从次月 1 日起统计实际窗口。记录用时、天/秒、CPU 周期和周结算峰值，加速比为原版耗时除以优化版耗时。

**核对任务计时覆盖率**。在 `-TaskTiming` 构建中启用 `wall_profile`（bit 46）。核对窗口还需设置 `V3PERF_WALL_WIN`，否则只有全程明细。采样结束后，先看 `engine.csv.timings.wall_profile` 文件头的 `task_ovf`。零键会跳过明细且不计溢出。全程和窗口共用一张按任务注册对象分组的表，溢出值是全程未记入明细的调用次数。同一任务可多次漏记。逐段核对 `[window.tasks]` 的调用次数之和与 `[window.stages]` 中的 `task_sum_1480100`，两者的累计毫秒只应有逐行舍入差，不能相加。若有溢出或次数不符，不能把明细当作完整分布。

1.15.3 的一个 120 天单机样本有 267 个任务键。旧表只能记录 256 个，文件头报告 58 次溢出，统计窗口内漏记 38 次。扩至 512 后，原 256 项次数不变，新增 11 项，窗口明细和总计均为 30,853 次。换存档或版本后仍须检查。

### 逐 Tick 任务诊断

适用于 1.15.3 单机自选存档、独立游戏副本和 `-TaskTiming` 构建。先跑无补丁参考，按 `ticks.csv` 中仅含 `Processing Tick:` 的行从零计数，找出起止日期对应的序号。用 365 天历法，窗口左闭右开。不要把零点前后的两个日志时点都计为任务执行。

常规基准会清理实验变量。按下节的单项实验方式，仅在隔离副本的 tuned 子进程环境清理后设置以下参数，同时让诊断运行记录的 `task_mode` 与实际掩码一致。普通入口和正式比较器保持原样。

| 参数 | 主诊断 | 就业旁路复核 |
|---|---|---|
| `V3PERF_TASK_TEST` | `3816377782659745796`（player 加 wall_profile） | `8428063801087133700`（另加会话保护） |
| `V3PERF_WALL_ROWS` | 1 | 1 |
| `V3PERF_WALL_WIN` | 1904 档 `94,574`，1936 档 `123,603` | 同一输入同一窗口 |
| `V3PERF_INNER_HOOKS` | 1，启用投资评分细分 | 0 |
| `V3PERF_TEST_SCHEDULER`、`V3PERF_EMPLOYMENT` | 两项均不设置 | 两项均为 1 |

主诊断头应有 `w8_score=1 full_inner=0`，表示投资探针开启，互斥的整组内层钩子关闭。就业旁路另从对应进程的 `session_exit` 核对 `employment_candidates`，要求 `mode=1 role=0 native=calls applied=0`。该项是全进程统计。不要把两组诊断时长相除报告收益。

在[原生计时器](../native/profiling/wall_profile.cpp)中，只有显式给出有效窗口和逐行开关才在初始化时分配空间。最多 65,536 行，包含每个 Tick 的执行区间（键 0）和任务区间。到达窗口右端后由控制线程输出 `engine.csv.timings.wall_profile.rows`。至少继续运行到下一次控制线程采样。使用[复算器](../scripts/weekly_profile.py)分别处理两组。

```powershell
python -B scripts/weekly_profile.py <1904运行目录> <1936运行目录> --output .local/weekly
```

`tasks.csv` 含注册表的全部 272 项，未触发的任务保留零次数和空耗时。`week_ms` 是周结算 00 至 06 时调用总和，`daily_ms` 是其他日期同一时段，`other_ms` 是余下三个时段。`active_ms` 由外层减去让出和已计并行区得到，可能包含等待。`dtor_wait_ms` 与其他项重叠，不再相加。`ticks.csv` 逐 Tick 区分日志时长、执行段与任务和，`month_start` 标记月初。`stages.csv` 是各探针的累计值，父子或跨线程时间可能重叠。

复算器检查输入摘要、进程、掩码、时点、容量、任务键、计数、计时与区间重叠，并用州需求、就业和世界市场核对实际周相位。另核对挂载、错误多重集与检查点。复算成功只说明计时可解释，不能替代模拟一致性验收。见[两档实测](RESULTS.md#1904-与-1936-的逐任务实测)。

### 估价分段与三路常驻旁路

只在隔离的 Windows 1.15.3 单机副本运行。用 UCRT64、CUDA Toolkit 和 x64 MSVC 构建 `./build.ps1 -TaskTiming -ValueStudy`，按贡献指南核对入口及安装清单。单独运行 `.local/value_service_test.exe 1` 验证设备 1 的三批数值和冷热页，换卡时同步修改序号。启动前用 `nvidia-smi` 核对 WDDM、PCI 地址和余量。选取实际承担 DX11 的卡，本选项只核对设备，不改变系统显卡偏好。

各存档先独立跑无补丁参考。以下 `$opts` 复用自选档的 `--game-dir`、`--save` 和 `--user-dir` 参数，三个命令分别启动独立进程。

```powershell
python -B scripts/benchmark.py tuned @opts --market-device 1 --value-study timing
python -B scripts/benchmark.py tuned @opts --market-device 1 --value-study shadow
python -B scripts/benchmark.py tuned @opts --market-device 1 --value-study shared
python -B scripts/value_study.py <同构建的运行目录...> --output .local/value-report
```

命令启用上述主诊断掩码和评分计时，自动从输入日期推算下月首日的起始序号。若首个游戏时点或周相位不符，重新核对日志。只在明确指定时设置 `V3PERF_VALUE_STUDY`。复算器要求同一个任务 DLL，每档每模式一轮，不同构建或复跑用不同输出目录。原始记录只保存在本地。

- `timing`（1）按线程伪随机抽取约 1/16 的非空估价，分段计时。先看 `values.json` 的全量计数，再看 `segments.csv` 的样本占比。`calls` 是进入该计时区间的次数，初始化在内部报价返回后还会再次进入。宽度直方图最后一项为至少 9 件，首读直方图上界依次为 1、5、20、100 微秒，最后一项含 100 微秒及以上。
- `shadow`（2）保留相同的抽样点，在游戏使用结果后复算两次比值、约 1/64 的州商品成本以及世界市场第二段合入。用 `value.device` 的 LUID 核对渲染设备。检查队列首尾相等、零丢弃、三路均覆盖、CPU 与两种 GPU 输出对原生差异均为零。单列拒收，不能把跳过的输入当成已校验。
- `shared`（3）另测估价准备中的嵌套构造、交易查询和世界市场第三段。第三段抽取约 1/8 的非空合入，额外验证州句柄。查询计时抽约 1/128 次，顺序为市场未命中、市场命中、成本未命中、成本命中。止于查表返回或原生函数返回，不含后续缓存登记和旁路采集。

观测线程和控制线程分别计量。控制线程上的常驻组多一段精确目录比较，比较全量时须加回 `pack_ms`。两种 GPU 算法使用独立设备页，轮换执行顺序。相同输入的 CPU 只计数值计算。停用本实验后按原流程卸载隔离包。即使所有数值通过也不能代替存档及错误核对。见[实际结果](RESULTS.md#估价余量与三路常驻数据)。

#### 数据生产点的三组诊断

同样使用隔离的 `-TaskTiming -ValueStudy` 包，实机前先运行 `.local/producer_gpu_test.exe 1`。三条数值路径各测试 381,000 行，包含环形缓冲跨界、定点边界、CPU 及两种传输方式核对。各模式按独立进程运行，不要将带旁路的耗时混入发布测速。

```powershell
python -B scripts/benchmark.py tuned @opts --market-device 1 --value-study producers
python -B scripts/benchmark.py tuned @opts --market-device 1 --value-study columns
python -B scripts/benchmark.py tuned @opts --market-device 1 --value-study routes
python -B scripts/value_study.py <同一构建的诊断目录...> --output .local/producer-report
```

- `producers`（4）只计时。核对 `regions.csv` 的工作表最终生成及清理次数、第三段派发、尾段和实际工作项。工作项累计时间可大于派发墙钟。部分区间包含子调用，不能全部相加。早期构建没有单列 `producer.assembly`，只能在同一轮内对已有区间比较。
- `columns`（5）使用[生产点数值列](GPU_FIELD_CONTRACTS.md#在生产点生成连续列)。每条路径有 262,144 个行槽。控制线程按整组发布次序读取最多 8,192 行，过环形边界时拆成两次传输。每批 CPU 读同一对输入列；GPU 交替测试从两列分别上传和先连续复制再一次上传。后者总成本为 `pack_ms + staged_ms`，前者为 `direct_ms`。两种方式每行均上传 16 字节并回传 8 字节。取数与消费点验证另外计时。设备只复算已消费的数值，控制线程的批量不能用作实时任务宽度。
- `routes`（6）只对尾段约 1/32 的工作项做候选表对照；所用运算仍是两列定点加法，输出标记为 `overlay`。逐次核对 8 个位图及未修改的有效项，在原生消费前记录两处增量对应的结果。另按归一化函数单次调用，在 128 个直接映射槽里检查同一对象和完整键是否再次返回相同表地址。冲突会减少命中计数，地址相同不保证内容相同。

复算时检查 `head=tail`、`published=rows=head−cancelled`、`dropped=0`、三组数值差异均为零，以及设备 LUID 与进程 3D 引擎一致。拒收、源数据改变和取消必须另列。工作表生成后到缩放的间隔是主机观测值，真实因子仍要等缩放调用才能取得。见[两档生产点实测](RESULTS.md#生产点连续列与贸易潜力)。

### 贸易 CPU 三项实写

[准备脚本](../scripts/trade_cpu_suite.py)从上游 `574776dca2eafa6c03f3791417d4f6a7483461b5` 提取两个隔离源码目录。先确认本地 Git 对象库已有该提交。两边都保留原有的州贸易 P1 路径，候选包复用它的两个挂钩。新增路径只在显式启动的单机跟踪进程启用。原生核对和实写分进程运行，不启用 CUDA。

本机 UCRT64 GCC 15.2 会修饰两个内存模块中供汇编引用的四个符号。下例给两侧添加同样的链接别名。若工具链能直接链接上游代码，两边一起去掉 `--gcc15-aliases`。准备脚本要求目标目录不存在。

```powershell
python -B scripts/trade_cpu_suite.py author --gcc15-aliases
python -B scripts/trade_cpu_suite.py candidate --gcc15-aliases
& ./.local/trade-v053/author/build.ps1 -Toolchain $toolchain
& ./.local/trade-v053/candidate/build.ps1 -Toolchain $toolchain
```

用各自构建的入口测试和部署脚本校验隔离游戏目录。正式比较前逐个核对两个包的文件，仅允许 `V3TaskQueue.dll` 不同。每档先在无补丁目录运行一轮 `base`，再安装候选运行 `15`。下例中的 `$save` 和 `$gameDir` 分别指本地输入和隔离游戏目录。

```powershell
python -B scripts/trade_cpu_replay.py base --phase ref --save $save --game-dir $gameDir
# 在无游戏进程时安装候选
python -B scripts/trade_cpu_replay.py 15 --phase check --save $save --game-dir $gameDir
python -B scripts/trade_cpu_replay.py 0 --phase screen1 --save $save --game-dir $gameDir
```

| 档位 | 用途 |
|---|---|
| `0` | 同候选包关闭三项新路径 |
| `1` | 空的八张商品表用工作项内的私有视图承载两项变化，保留原价格函数、调整函数和定点写回 |
| `2` | 在同一个贸易潜力工作项内复用修正表槽位置，重读当前值并保留原生最低成本限制 |
| `4` | 在单次进出口归一化调用内复用经完整键、表地址和槽位核对的商品表位置 |
| `15` | 三项同时核对，保留原生输出。检查实际价格输入、成本返回值和州际表地址 |
| `up` | 安装固定版本作者包后的独立对照 |

单项第一组按 `0 1 2 4 4 2 1 0`，第二组按 `4 2 1 0 0 1 2 4`，也可以整组交换。每次独立启动，将示例中的档位和阶段相应替换。按各档位统计实际使用次数，核对 `engine.csv.trade` 的 PID、掩码、核对差异和回退次数。没有执行的路径不能计作提速。组合档位为相应位之和。最终用 `--phase final` 单独交错运行 `up` 和选定组合，切换安装前关闭游戏并校验卸载。使用以下命令汇总完整组。

```powershell
python -B scripts/trade_cpu_report.py .local/trade-v053/runs/index.jsonl --output .local/trade-report
```

同一存档每次比较使用同版本、Mod 顺序、实际挂载 DLC、线程、设置和计时窗口。试验启动器沿用分支中的 SAV0105 日期读取器。按 481 个连续时点的未舍入首尾差配对。速度倍率大于 1 只用于选择后续实验，不能替代检查点与错误多重集验收。[差异定位](../scripts/trade_cpu_diagnostics.py)只使用两次无补丁回放已经出现差异的海战提示位置，保留原始摘要及严格判定。

## 单项优化实验

普通命令运行默认组合。`scripts/benchmark.py` 启动时清除外部 `V3PERF_*`，`Play.exe` 也会清除实验设置。只在终端设置 `V3PERF_TASK_TEST` 无法完成单项实验。

当前公开命令行没有单独选择实验特性的参数。开发测试入口须在启动游戏进程时同时传入 `V3PERF_TEST_TRACE` 和 `V3PERF_TASK_TEST`，并从 `engine.csv` 核对实际模式与预期掩码。未确认模式时，不把默认组合的收益归给单项优化。

**单机组合调度。** 用同一份 `-TaskTiming` 构建，在游戏子进程同时传入 `V3PERF_TEST_TRACE`、`V3PERF_TASK_TEST=3816307413915568132` 和 `V3PERF_SCHEDULE`。用 `0` 做对照，用 `3` 一次启用全部候选，按同档 120 日比较吞吐、模拟结果和错误差异。`1`（仅线程池扩容）和 `2`（扩容及共享游标）只用于定位问题。缺省、非法值、未显式选择玩家掩码或关闭追踪时不启用。Release 不读取该选项，联机回退原路径。

核对 `engine.csv` 第 9 列及同一 PID 退出摘要。`[diag_cnpm_pool]` 的 `requested`、`assigned` 分别累计请求和可分配人数（含调用者），`skipped` 累计收尾时未入场的助手。`batches`、`rows` 仅统计进入池的批次和筛选后行数。`helper_blocks`、`small_helper_blocks` 和 `stolen` 分别记录助手完成的块、其中原串行小批次的块、跨范围领取的块。`wait_ms` 为调用者结束计算至汇合的累计墙钟，包含预热。

组合模式中，`[diag_cnpm_pool]` 的 `last_budget` 是最近一次查询得到的可用物理核心预算，0 表示尚未采样。它和理想核心提示数、累计参与人数分别统计。跨 CPU 对照时记录进程限核与 CPU Sets，测试收窄和恢复时各留足一秒刷新时间及一次符合条件的批次。`weighted` 统计按额外运动评估成本加权的批次，受线程上限约束时人数可以不变。`split` 统计细分为子块的父块数，`assisted` 统计其他线程在领完父块后接手的子块数，其中 `caller_assisted` 为调用线程接手的数量。协作计算发生在 `wait_ms` 开始前，判断收益要看整段耗时，不能只看等待时间。

组合模式另看 `[diag_schedule]`。`range_changes` 统计较默认配置进一步细分的批次，`empty_retries` 统计原生工作线程空取后执行两次 `PAUSE` 的次数，保留 CSV 原有价格和市场统计。迁移的 `sorted_skips` 记录至少两项且天然有序的列表，`order_reuses` 只记录借用同一市场内旧顺序完成重排的列表，两者互斥。`direct_prices` 记录单商品定价省去的单位倍率运算，每线程按 64 次批量上报，不含尾数。计数为零时不能据此确认命中。

**如何判断慢在哪里。** 两组都启用会话重置和 `[diag_task_path]`。按相同窗口取累计值之差，分别看州贸易 `5c762b0`、就业 `5c76310`、AI `5c880c0` 和自治投资 `5c73650`。先核对调用数 `n` 和丢样数 `lost`。墙钟含等待，`owner_ms` 是调用线程 CPU 时间，`process_ms` 包含同时运行的其他线程。CPU 计时粒度较粗，应按多次调用比较。`wait_ms` 只覆盖调用线程经过任务等待入口的区间，`after_wait_ms` 只累计有此类等待的任务从最后一次等待返回到任务结束的时间。两项无法证明最后一个工作线程何时完成，也不能单独算出提交成本。

模式 3 的人口线程池按行数和其他运动数分组。连续三次末两名参与者的完工差达到分派至归并耗时的 1/8，下一同类批次可在原核心预算内多拆一档。试探批次不用于训练。会话、分配的线程数或基础分片数改变时重新积累。`feedback_samples` 和 `feedback_rejected` 分别统计有效和无效批次，`batch_ms`、`tail_ms` 累计有效批次总耗时和完工差，`feedback_splits` 统计实际试探次数。

市场需求的 `sparse_zero`、`sparse_one`、`sparse_many` 统计非空批次中零、一、多行权重变化的次数，`equal_limits` 统计上下限相等的行。每线程按 64 次成功调用汇总，未满一批的尾数不计。第二处变化才开始写新权重数组的后缀，分母变化仍须重新归一化。州贸易按州和商品复查当轮缓存，跨轮即使地址相同也须原生重算。`supply_reuses` 只统计同一次补给搜索中相邻同键查询复用首槽并命中的次数。

**模式 3 的依赖与增量计数**

- `paired_groups` 是两组已发布、可提前领取的批次数，`sibling_claims` 是调用线程在首组未完成时成功接手的第二组任务数。`ready_groups` 和 `ready_handles` 覆盖通用汇合中已齐的组和句柄。直接进入原生清理时不会再经过逐句柄等待入口，因此要同时比较外层墙钟、CPU 和整窗吞吐。
- `early_batches` 和 `early_partials` 记录等待前已归并部分连续结果的批次和分片数。`join_skips` 记录全部助手已经完成、调用线程省去收尾锁的次数。`wait_ms` 从提前归并之后开始统计。
- `history_batches` 记录参与跨调用比较的非空批次。每线程仅保留上一次最多 16 行的值快照和计数，合计约 1.5 KiB。`weight_reuses` 和 `norm_reuses` 记录复用权重及归一化结果的行数。`renormalized` 记录新旧总和均为正、分母发生变化而重新归一化的批次，`oversized` 记录超过 16 行而回退到稀疏计算的批次。按 64 次成功调用汇总。读档换代、行数或除数变化后重新计算，不能把相同地址视为相同输入。

**`v0.4.3` 正式包核验**。普通 `Play.exe` 和 Release 基准在实际掩码等于 `3816307413915568132` 时，均使用原有 27 位和三项自动优化。核对本次 PID 的 `[diag_mp_unlock] mask=0x60 ship_hook=1`、`[diag_region_order] enabled=1`，再看 `[ship_queue_batch]`、`[diag_join_combat]` 和区域批次计数的增量。单机、房主和客户端均可命中造船与军事编队区域排序。只有房主在其他玩家加入时才会命中重建优化。区域 `batches` 记录通过检查的非空批次，`moved` 记录实际前移的项数。正式包的 `saved=0` 表示没有写出原始样本，不能据此判断排序是否执行。

建议各端使用同一份正式包。旧版 VC 1878 双机在第 264 次校验（1878 年 12 月 6 日 06 时）出现人口等 7 类差异，当时军事编队记录仍相同。不可将军编一致当作整局同步。正式包不启用 M3A 的 ZIP 压缩和网络传输实验，不含原始编队样本和实验计时探针。下列分项对照使用同一份 `-TaskTiming` 产物显式选择，不能直接与同数值掩码的正式包配对归因。

### 会话实验与交互回归

Release 和 `-TaskTiming` 均可显式使用 `8427993432342956036`（原有掩码加 bit 62）验证会话重置。该掩码不触发 Release 的三项自动优化。Release 不含换代历史和 `[diag_sync]`，双机校验须使用 `-TaskTiming`。单测进房时可选 `13835058055282163712`（仅 bit 62、63），对照为 `4611686018427387904`（仅 bit 62）。两者都没有 `smart_pace`，不能用于依赖命令钩子的过周统计。

用同一份 `-TaskTiming` 产物，对照组显式指定 `3816307413915568132`，实验组指定 `17651365469197731844`（增加 bit 62、63）。单机读档时，实验组 `[diag_join]` 应有 `gen` 增长且传输计数为零。两组都有插件，不能套用要求原版作对照的命令。对齐日期、输入、Mod、线程和轮转范围后比较模拟哈希与错误多重集。单机回放只能检查单机回归。

**双机局域网验证**固定台式机为房主、笔记本为客户端。

运行[联机脚本](../scripts/mp_run.py)需要 `psutil` 和 `pywin32`。前两条命令分别在房主和客户端执行，默认只预览。确认版本和掩码后，先给房主命令追加 `--start`，等房主日志出现 `Hosting Game` 和 `Paused: true`，再给客户端命令追加 `--start`。房主在独立隐藏桌面运行。启动器等待自然退出，不代为断开对端。两端结束后用第三条命令复核归档。

```powershell
python -B scripts/mp_run.py host --mode 4611686022722355200 --taskthreads 15 --room V31836Test --new-game
python -B scripts/mp_run.py client --mode 4611686022722355200 --taskthreads 15 --room V31836Test
python -B scripts/mp_compare.py <房主本轮目录> <客户端本轮目录>
```

客户端 `--room` 须与公开房名逐字一致。脚本只传一个 `-join_server=<公开房名>`，不传房号或密码。房名只用 ASCII 字母、数字、下划线、点和连字符，至少含一个字母，不能有空格或以点、连字符开头。列表为空时可直接按已知房名尝试，不能把数字 ID 填作房名。需要手动加入时，将客户端的 `--room V31836Test` 替换为 `--manual-client`，两者互斥。

自动加入后仍需等待客户端加载并完成选国。以房主日志中的玩家加入记录、`Starting auto run` 和首次 `Processing Tick` 核对顺序。若加入前已推进，排除该轮。分别记录进房、选国等待和双方共同推进的时间。

示例为 bit 32、62。改跑存档时，以 `--save <存档.v3>` 替换房主的 `--new-game`，两端仅按相同顺序添加所需的 `--mod <目录>`。指定非零掩码须装带联机快照的 `-TaskTiming` 版本。选择 `--mode 0` 时仍要求安装完整的本项目代理和四个性能模块，清除子进程实验变量并设 `V3PERF_ACTIVE=0`，每 10 秒只核对这些 DLL 的进程占用，结合激活日志和引擎追踪判断是否停用。

**造船判重离线复核。** `./build.ps1` 自动覆盖哈希冲突、16 位代次回绕和预算计算后队列换址。队列若在预算计算后增长至 4,097 项，须在同一事务内线性判重，重启会重复执行已有副作用。构建后可另跑 `./.local/ship_queue_batch_fast_test.exe --stress`，以固定种子 `0x604d` 生成 50,000 组队列，逐项与独立线性参考比较。检查完整 32 位编号、首次计算顺序、剩余预算、每项输出的两个值和停止位置。重复项应追加一对零值且不扣预算。失败时按报告的用例号和行号复现。该测试只覆盖判重算法和模拟回调顺序，实机状态、报错和双端同步仍需单独验证。

**造船实验配对。** 两组均使用同一份 `-TaskTiming`、同一存档与内容、相同线程及调度参数。可用 `--mode 16140901068790824960`（32、61、62、63）。对照组省略解锁参数，实验组双端追加 `--mp-unlock 32`。命令行会清理继承的实验变量。先核对双方 `engine.csv` 第九列，再核对退出摘要 `[diag_mp_unlock]`。对照应为 `mask=0x0 ship_hook=0`，实验应为 `mask=0x20 ship_hook=1`。缺少任一端终态证据不得计为验证通过。

在双方共同推进时段内，分别对同一 PID 的 `[ship_queue_batch]` 快照取增量。`hits` 记录标量复用命中，`queue_passes` 记录快速路径完成的队列次数，`prefix_items` 累计实际写出的队列前缀项数，含重复项写出的零值。预算耗尽时一次处理可以没有输出。确认队列优化实际处理了条目，须见 `queue_passes` 和 `prefix_items` 均增长。只有挂钩标记、标量命中或旧版缺字段时，队列路径的实际工作量仍未验证。提速另看配对墙钟。

VC 1878 的 10 月 8 日 12 至 18 时落在单机预热月，应从原始时点另算。分别报告双方该时段、同一段完整周结算和对齐窗口的墙钟。若首次同步差异早于目标时段，后续计时只供排查。保留原始存档，检查规范化状态、战争提示令牌外的差异及错误多重集，不忽略版本计数。显式 AI 提交探针会按目标拆分，不能与造船优化混测。

原件保存在各端 `.local/mp/`。[比较器](../scripts/mp_compare.py)按游戏每年 365 天、2 月固定 28 天的规则对齐两端连续六小时时点，使用各端单调时钟计算经过时间。旧采集表的小时偏移可能按公历计算，跨闰年时要对整段核对同一种偏移规则。`raw_common` 与 `raw_intervals` 保留双方原生日志截至离开或失步报告时的共同窗口。若已失步，`common` 与 `intervals` 只取客户端首次比较分歧的逻辑小时之前的时点。即使只见转储完成标记，仍在该行截断原始区间。若缺 `first_diff_hour` 或累计快照的首差时点冲突，保留原始区间，停止计算有效速度和计数增量。`client.first_diff.categories` 仅采用同一快照中与首差刻对齐的首份完整 `oos_diff`，重复快照分类相互矛盾时不输出。`before_window` 是共同窗口与角色快照覆盖区交集内的首个计数，包含读档和此前活动。`mp_delta` 只计算该交集内的实际增量。`status=observed` 只代表有可比观测，`incomplete` 代表证据不完整，`oos` 代表至少一端观察到失步。`oos=null`、`activation=unknown`、缺日期或缺客户端校验均不能作为零失步验收依据。可用 `python -B -m unittest tests.test_mp` 离线复核解析与启动参数。

**双方推进速度。** 若人口校验比原生失步报告更早，给 `scripts/mp_compare.py` 追加 `--before-hour 60259056`（替换为实测首差小时），只收窄共同区间，保留原始区间和失步状态。分别看两端 `pace.days_per_second`、每周 `week_00_06_s` 和跨月 `month_18_06_s`。周段按游戏小时对 168 取余为 48 起算，跨月从月末 18 时到次月 06 时。二者可能重叠。`coalesced` 统计同次采集的零间隔，不能解释为零计算耗时。两机分别使用本机时钟，时长差包含追帧和等待，不能当作网络延迟。

**两端任务归因。** `week_totals`、`tasks` 是进程累计值，不随上述时间窗裁剪。只选覆盖同一批周段且处于首差之前的快照。归因前还需核实原始行完整、`sample_lost=0` 和所需计时字段存在，缺项不按零补齐。用 `process_ms / wall_ms` 估计周命令期间整个进程的平均 CPU 核数，用 `owner_ms` 看命令线程本身的 CPU 时间。进程 CPU 时间包含命令线程。没有采集等待事件时，不把墙钟减去 CPU 时间直接算成锁等待。

**就业候选筛选。** 用 `employment_candidates_test.exe` 比较全扫描与[按工作地点分桶](../native/economy/employment_candidates.hpp)的有序匹配对和逐人结果。仅在 513–8192 个人口行、6–512 个岗位且至少 6 个岗位需要调整时尝试。每个工作线程独占约 72 KiB 暂存。工作地点、岗位和指针数组在本次调用中必须稳定。仍逐项检查完整编号和职业替代，保留重复项与原顺序。分桶前失败可以回退全扫描，首次提交后不得重试。只有离线模型使用此算法，接入前需另核对原生岗位的实际顺序、活动比例与末完成线程耗时。

**按任务核对 CPU。** 诊断版在双端周相位 42 分别输出 `task_cpu=5c762b0`（州贸易）和 `task_cpu=5c76310`（就业）。每个目标只在外层任务开始和结束时读取线程及进程 CPU。与同端 `phase=42` 核对命令数，两个任务各有一行、各自 `n` 等于命令数且没有丢样时，比较器才给出 `task_cpu`。外层耗时含并行等待，进程计时还含同期其他线程。慢命令的 `tasks_slow` 新增 `owner_ms` 和 `process_ms`，按局次和入口小时配对。仅为捕捉慢命令而观察的相位，未到 2000 毫秒就省去末次 CPU 读取。

**每三日校验。** 在启用 `--formation-trace` 时，按 `[diag_check_time]` 的角色及本端代次分别核对人口 6、编队 54。`check*_ms` 是原生调用连同内部观察的耗时，`write*_ms` 是相应诊断文件创建、写入和关闭的耗时，均按各自的 `n6` 或 `n54` 求均值。换角色或换代会重新累计。检查次数包含已超出保存上限的调用，可用帧数另查各文件计数。嵌套或并发调用会剔除相交的计时，`overlap` 和 `lost` 是进程累计，不能相加。任一非零、角色不符或末次报告缺行均不作归因。旧日志没有这些字段时保留缺测。

**核对调度提示。** `max_cores` 是全程最大提示数，可能只在读档时非零。`scheduler_window` 仅统计计数交集内的 `engine.csv` 第四列，核对非零次数、采样数、最大值和最长采样间隔。要求开启但窗内全零时报告 `scheduler_window_inactive`。单独改变客机设置仍保留 `unverified_test_scheduler`。提示数量不能表示实际忙碌核心数，应另取同机首末进程 CPU 秒除以采样覆盖秒数。

**零性能补丁对照**。两端各用新进程和新用户目录，在游戏子进程中清除继承的 `V3PERF_*` 与 `MIMALLOC_*`，仅设 `V3PERF_ACTIVE=0`。记录 EXE、代理和本项目四个性能 DLL 的实际加载状态。代理可在，四个性能 DLL 必须均未加载。核对无新追踪文件、无本次激活记录。用原生日志检查双方共同到达的日期、OOS 分类、转储、非预期断连和错误。中途断线的样本只保留已完成的测项。禁用时缺少校验统计，不能用空日志证明每次比较均相等。VC 组保留 VC，另开无内容 Mod 的 1836 新局单独验证。

1. 两端使用已获授权的正式安装，各设独立 `-userdir`，无需复制游戏。保持游戏版本和 DLC 一致，不改日常账号或播放集。无内容 Mod 时，测试目录 `content_load.json` 的 `enabledMods` 与 `enabledUGC` 均为空数组。VC 1878 只启用存档必需的同版 Victorian Century。
2. 用脚本直接启动游戏，仅给游戏子进程传入 `V3PERF_ACTIVE=1`、`V3PERF_TASK_TEST=<本组掩码>`、`V3PERF_TEST_TRACE=<本机本轮新建的 engine.csv 路径>` 和 [scripts/v3.py](../scripts/v3.py) 的三项设置 `MIMALLOC_EAGER_COMMIT=0`、`MIMALLOC_DECOMMIT_DELAY=10`、`MIMALLOC_SEGMENT_DECOMMIT_DELAY=100`。按 PID 逐行核对 CSV 第 9 列十进制无符号 64 位掩码。显式测试模式下，第 4 列默认全为 0。
   - 仅在 Release 或 `-TaskTiming` 已开启追踪且显式掩码含 bit 62 时，可给本次游戏子进程额外传入 `V3PERF_TEST_SCHEDULER=1`，复用生产调度器的理想处理器提示。仅接受单字符 `1`。第 4 列记录每次采样成功分配提示的线程数，首行建立基线时为 0 属正常。核对目标窗口内后续采样至少一次大于 0，全零则调度效果未验证。非零只能证明分配过提示，提速仍需同掩码配对测量。恢复默认测试时移除此变量，重新启动游戏并核对第 4 列全为 0。
3. 记录进房、首个同步点、共同推进到的游戏日期和计划退出时间。两端正常退出后分别核对退出码 0 和各自 PID 的 `session_exit`，确认 `active_mode` 匹配、`hooks_mask=0xfff`、房主 `max_mp=2`、客户端 `max_mp=1`。`[diag_mp]` 的 `sync` 仅记录校验差异发生时的 tick，锁竞争还可能使 OOS 详情缺失。须对照双端游戏日志核查 OOS、无效命令和断线时间，区分计划退出与中途掉线，不能仅凭 `oos=0` 判定通过。
4. bit 62 实验要求两端 `[diag_mp]` 均有 `oos=0`、`snapshot_ok=1`、`mis=0` 和 `inv_cmd_oos=0`。核对客户端 `[diag_sync]` 时，至少确认校验钩子已安装（`(hooks_mask & 0x4) != 0`）且采样时角色为 1。要求 `checks=equal>0`、`skipped=lost=0`。有效比较出现差异即失败。缺钩、缺段、未命中、跳过、丢样或 `unavailable=1` 均记为未验证。房主不要求命中此钩子。
5. **跨局和重加入**。客户端 `[diag_sync]` 的 `checks` 按进程累计有效比较次数，取同一 PID 相邻快照的增量。`first_tick/first_hour/first_s`、`last_tick/last_hour/last_s` 分别记录首末有效比较的同步刻、回调时的逻辑小时和进程相对秒数。`first_diff_*` 只定位进程首次观测到的差异。小时无法稳定读取时记 `unknown`，不得用图形帧时间代替，也不能按同步刻反推日期。出现跳过或丢样时，首个观测差异可能晚于实际分叉。无法区分重入前后样本或确认覆盖的时段记为未验证。可保留房主对局，用全新客户端进程单独热加入，推进并正常退出后复核。

**逐时点计数**。双方诊断构建同时启用 `--formation-trace --region-order`，在区域更新任务汇合后采样，空批次也采。核对 `[diag_tick_counts]` 的 `recorded=saved`、`dropped=failed=0`，上限 4,096 条。将双方同轮的 `formation` 目录交给 `python -B scripts/formation_compare.py <host> <client>`。`tick_counts` 按双方选定的会话代、同一逻辑小时和原生 tick 对齐，报告首个计数差及客机减房主的差额。核对首末覆盖范围，分片缺失或内部跳点不能算连续样本。此时推进命令尚未返回，不要与终态存档直接相减。

**失步后的只读检查。** 仅房主可在含 bit 62 的双机诊断命令上加 `--check-resync`。本次进程设置 `V3PERF_CHECK_RESYNC=1`。旧的 `--auto-resync` 已停用，不自动发起原生全量传输。查看 `[diag_auto_resync]`，`ready` 表示已安装，`unavailable` 表示未安装，`blocked` 表示检查条件不成立，`blocked_state_links` 表示存在无法核验的州引用，`blocked_no_delta` 表示没有可验证的对象差量。检查只做一次，保持原生暂停，均不能视为恢复。

**从本轮失步事件核对差量。** 诊断构建两端启用 bit 62、`--formation-trace --region-order`，房主另加 `--check-resync`。每轮只生成一次 `python -B -c "import uuid;print(uuid.uuid4().hex)"`，为两端游戏和检查脚本设置相同的 `VC_POP_SYNC_RUN`（32 位小写十六进制，不能全零）。标签仅用于区分实验。两端各运行 `python -B scripts/pop_sync.py --watch <本机运行目录> --role host --wait 3600`，客机用 `--role client`。目录内只能有 `formation`、`formation-trace` 之一。首个失步回调各写一份 64 字节的 `pop-sync-*.bin`，写入失败记录 `blocked_event`。将客机的 `sync_tick`、`observed_hour`、`mismatches` 与原生首差核对。房主记录的是检查暂停窗口时的逻辑小时，可能晚于客机。单端候选显示 `missing_peer`，多类差异显示 `multiple_categories`。

两侧运行目录已在本地时，运行 `python -B scripts/pop_sync.py --paired <房主运行目录> <客机运行目录> --wait 600`。若客机已报告多类差异，立即拒绝，无需等待房主暂停。`client_hour` 和 `host_hour` 分列两个事件，未收到的一侧为空。即使仅差 6 小时，`blockers` 也会列出 `different_event_hour`。各端按自己的会话代核对逐刻记录，要求覆盖范围、每行 tick、命令和随机数计数完全相同。双方事件、末次计数与原生转储须同小时，相应文件均在 10 分钟内。仅限客机单一人口差异、房主州引用检查通过。人口库外的字节也须相同，否则拒绝。通过后按下述选择性传输回放，在内存中核验完整结果。即使 `changed>0`，仍返回 `blocked_no_commit` 和 `applied=false`。游戏内关联缓存、局部提交和失败回滚尚无可验证接口。脚本不传档、不写回、不解暂停。

**人口分块。** 诊断版沿用双方的 `--formation-trace`。在同一局的两个独立目录上运行 `python -B scripts/formation_compare.py <host> <client>`。核对 `[diag_pop_blocks]` 的 seen、saved、skipped、failed 和首差所在的逻辑小时。每端上限 128 帧。普通检查通常间隔 72 个游戏小时，硬检查需单独核实。同一代的人口帧必须覆盖双方军编帧对应的逻辑小时。两类采样同时中断时，已对齐的前缀不足以证明整段一致。以实际生成时刻为准，客户端报告可晚一个时点。分块编号从 0 起，每块最多 1024 个物理槽。分块变化只能缩小范围，槽位与完整人口 ID 不等价。缺帧、布局变化、代次不明或只有分类校验差异时，不生成可应用的对象补丁。

**缩小两帧之间的范围。** 仅在诊断版双端同时使用 `--formation-trace --region-order --pop-witness 60258984,60259344,159`。前两项是两个起始逻辑小时，后接一个物理块号或三个严格递增的块号，例如 `--pop-witness 60258984,60259344,16,81,109`。每段含首末时点，每 6 小时每块一行，共 13 个时点，同小时按块号升序记录。起点须是 6 的正倍数，第二段须晚于第一段末尾，结束小时不超过 2147483647，块号从 0 起且小于 4096。默认关闭。该参数沿用现有区域排序实验，基准和候选都要固定这项设置。

先用 `scripts/mp_compare.py` 核对双方配置及末次 `[diag_pop_witness]` 的 `recorded=saved`，单块为 26，三块为 78，其余计数为零。再把各自的 `formation` 目录传给 `scripts/formation_compare.py`，核实 `tick_counts.pop_witness` 存在，块号和两段起止时间与配置一致。两端同时丢失全部文件时，旧格式与缺测无法仅靠目录区分。三块结果在 `blocks` 中逐块列出。每段的 `first_observed` 分列计数、槽位身份、按槽序的存活人口属性、忽略顺序并保留重复次数的属性。段首已有差异时 `previous_equal_hour` 为空，不能跨两段之间的空白推断首差。两端摘要相同也不能排除未采字段、摘要碰撞和采样间隔内的变化。

若任一端在第二段前失步，可用 `python -B scripts/formation_compare.py <host> <client> --first-window`。三块模式两端须各有 39 或 78 行。只对齐首段 39 行和截至段末的人口、军编帧，`first_window_only=true`，不能计为两段通过。命令及随机数计数仍比较双方全部重叠时点。`pops.before_counter_difference` 与 `tick_counts.pop_witness.before_counter_difference` 分别说明人口帧、三块观测是否早于首次观测到的计数差异。时点缺失或不在共同计数区间时不能推断先后。首差按逻辑小时对齐，不能用客户端报告序号代替帧号或行号。

**定位块内首差。** 双端在 `--formation-trace` 上追加 `--pop-object-trace 60259056,159` 或 `--pop-object-trace 60259056,16,81,109`。按采集小时选一次，不能直接用报告小时。两端各应有一份或三份 `objects-*.bin`，且 `[diag_pop_objects]` 显示相应的 `saved`、`failed=0`。比较器核对所属人口帧、块末值、编号摘要和槽序。三块结果在 `pops.objects` 中逐块列出，身份不一致的块标为 `blocked=identity`，该块不比较字段。若可选字段出现差异，`shape_mismatch` 记录首个布局分界，只有此前共同前缀内的首差才可归到具体字段。布局分开后不再比较后续累计校验值。

**离线人口批处理。** [PopBatch](../native/pop_batch.hpp) 每 4096 行一个块，输入完全相同则复用统计。同长度块最多 16 行修改时，先验证全部变化，再更新对应州的块内和全局汇总。一个块至多允许一次移州，且新旧州在块内仍有成员。超过限制回到整块计算，州集合改变时重建索引。至少四个待重算块才并行，含调用者在内按每人至少两块分配名额。参与者从同一游标领块，所有已进入本批次的助手退出后按原块序提交，州输出按编号升序排列。

用 `pop_test.exe` 和 `population_test.exe` 检查 16/17 行、换州、缩扩容、分配失败恢复和工作线程增减。用相同输入分别测试完全不变、稀疏变化、全改和负载集中，记录完整重算块数及局部更新行数。人口模型独立于游戏的任务队列，不能用它推算游戏推进速度。

**人口对象的离线差量回放。** 先独立确认两份原生 LF 文本转储来自同一局、同一时点。相同存档重开时，种子和开局摘要也可能相同。调用 `scripts.pop_delta.delta(客机字节, 房主字节)` 计算差量，再用 `apply(客机字节, 差量)` 在内存中验证。仅允许已有存活记录的 `workforce` 正整数变化，其余字段及顺序必须相同。日期、种子、死亡队列、完整 ID 序列或摘要不符时拒绝回放。生成与应用阶段均排除待删除对象，保留客机人口数据库之外的字节。这个检查不涵盖关联缓存和其他分类，不能用输出覆盖玩家存档、写入运行中的游戏或确认已恢复联机。

**选择性传输回放。** 对已确认同一局同一时点的 LF 转储，运行 `python -B scripts/pop_sync.py <客机转储> <房主转储>`。这会在本机创建一对私有套接字，两端各自只读取本侧输入，按同一传输标识比对格式、日期、种子、死亡队列和记录数。人口库摘要相等即停，否则将不同的区间最多八等分，只继续比较不等的子区间。待比较的区间和已定位记录合计超过 4096 项即拒绝。比对区间基于本次文本的记录次序，与游戏的物理块号无关。

只有两端选中行的完整 ID、排列和人数以外的字段逐项一致且都存活，房主才发送每条 4 字节的小端劳动力人数。客机用自身记录重建，在内存里核对完整人口库摘要后确认。相同输入和修复成功两条路径都要求双方半关闭发送后读到流结尾，末帧重复也会拒绝。程序只输出变更数 `changed`、人数值字节 `value_bytes` 和双向应用层总字节 `wire_bytes`，后者含帧头和摘要。用 `python -B -m unittest tests.test_pop_delta` 复测错序、短帧、重复、超界和错误人数。失败时保留原输入，不发全档。传输标识只区分本次回放，不能证明原始转储同局。此工具不接入游戏网络，不处理其他分类或关联缓存，不能据此恢复七类同时失步的对局。

**重同步判定**。原生暂停、转储完成和重新同步是三个不同阶段。用两端首次差异的游戏时间定位，另记转储完成日期。校验开始跳过后，即使日期仍在推进，也不算恢复。房主的 `dump=0` 是客户端差异记录计数，房主转储以原生完成日志和实际文件为准。确认两端仍在同一局，由房主使用原生重新同步操作。仅收到回复或会话换代不能判定成功。应核实传输、客机重新加载、同一时点的新比较相等、无新增跳过与丢样，历史首差保留。

**长测期间读取快照**。旧构建在 `record=true` 时通常要等到退出才能看到完整摘要。新候选仅在 `-TaskTiming` 构建、追踪已开启且实际掩码含 bit 62 时，每 60 次引擎采样追加一份 `reason=mp_snapshot`。采样循环约每秒一次，暂停时也采集，与游戏 tick 无关。长测中可直接按 PID 回读 `[diag_sync]`、`[diag_net]`、`[diag_error]`，另开 bit 63 才有 `[diag_join]` 和 `[diag_join_time]`。快照不清空累计统计，追踪模式仍不另发即时告警，`engine.csv` 维持 75 列。日志超过 2 MiB 后，下一次初始化运行日志时才尝试轮转到 `v3perf_error.prev.log`。分段观察仍须结合最终退出记录验收。

**双端留证**。原始日志、`engine.csv`、时间样本和转储只留在各端 `.local`。对仍在追加的日志，按实际读取的起始偏移和字节数保存原字节快照，记录采集时间，在清单中列出各快照的大小和 SHA-256。`watch.json` 会原子替换，每次单独保存完整版本。旧 JSONL 的 `market_counts` 可能混入人口和队列计数，按原始 CSV 从 1 起算的第 59–62、63–66、67–70、71–75 列分别核对市场、补给寻路、人口集合和队列评估。即使 `[diag_mp] dump=0`，仍须核查原生日志和转储文件。

**房主过周对照**。两端从读档起使用同一份 `-TaskTiming` 产物、相同调度设置。以 `13835058059577131008`（bit 32、62、63）为三位对照，保留节奏控制入口、会话重置和热加入实验，不能充当纯原版对照。

- `dump_scope=client_diff` 表示该计数来自客户端差异回调。房主 `dump=0` 时本机仍可能已完成原生转储，须结合 `native_dump=unknown` 和原件判断。除最近 10 条卡顿外，`[diag_freeze_peak]` 单列进程内最长的一次至少 1500 ms 卡顿。锁竞争导致峰值详情缺失时记 `unavailable=1`。

- 对比 `17651365469197731844`（默认 27 位加 62、63）时，27 位中联机可用的是 `wait`、`release_short_label`、`fast_isqrt`、`yield_fast_skip`。双方确认联机角色、开始共同推进时，各自记下累计值。用窗口末值减去起值，扣除读档和进房期间的命中。`wait_one` 只计任务等待调用，不能据此认定启用了并行分片或单机缓存。
- 单独检查 bit 60 时对比 `14987979564183977984`（四位组）。四位组联机仍调用原版移除，三位组不装人口集合钩子，不能将差值单独归因于联机移除。这两组均关闭 bit 61 和任务等待钩子，`qev_ms`、`wait_one` 为零不代表游戏没有对应工作。

- `[diag_week]` 统计非嵌套 `0x308a` 命令。房主为 `role=2`，客机在任务计时启用时为 `role=1`。旧版无角色标记时只接受房主汇总。按入口游戏小时 `h % 168` 分组。VC 实测入口比原生日志早 6 小时。1878.10.6 周日 00→06 对应 `42`，前日、次日同段为 `18/66`，`48/54` 是后续两段。旧版 `24/72` 不能代替同段对照。按 `n` 求每次均值，用最慢命令的 `peak_h`、`peak_ms` 对齐本机日志，实际推进另查相邻 tick。缺行、`unavailable=1` 或 `lost` 非零时标明缺测。首条周命令就丢失时可能只有表头，此时也按缺测处理。
- 新版 `tasks_phase` 仅在 bit 32、62 同开且未开 7、37、46 时，统计上述 `42/18/66` 的命令线程外层任务。`n/ms` 分别是任务调用次数和累计墙钟。`top_rva_n_ms` 按累计耗时列前四项，每项为十六进制任务注册对象 RVA、次数、毫秒。比较每周贡献时除以该相位的命令数。任务计时包含并行等待，不能与命令墙钟相加。任务行缺失、`n=0` 或 `lost` 非零时不判定覆盖率。
- 同一任务计时入口还捕获所有相位中达到 2000 ms 的外层 `0x308a` 推进命令。房主和客户端分别按 `role=2/1` 核对 `tasks_slow`、开始逻辑小时 `h`、相对时间段 `span_ms` 和任务前四名。每个进程保留最长一条及最近三条，跨快照按进程与序号去重，对照 `[diag_slow] count/lost` 检查覆盖。与 `tasks_phase` 重叠时只计一次。没有对应慢命令时仍须排查命令外的等待。
- `wall_ms` 是累计墙钟，`owner_ms`、`process_ms` 是命令线程与全进程 CPU 时间。后者包含其他线程。`qev_ms`、`inv_ms` 是进程累计计时的窗口增量，可能并行或嵌套，不能相加或从墙钟直接扣除。
- `ig_fb/mov_fb` 统计利益集团和政治运动移除回退次数。`ig_sample/mov_sample` 按线程约 1/256 抽样，分别列次数和原函数累计毫秒。`owner_sample` 是其中命令线程子集，`count_ms` 单列样本计数器更新耗时。计时开销、并行和 `sample_lost` 会影响估算，不能乘 256 当作可节省的墙钟。

**热加入耗时与错误验收**。每轮用新进程测一次加入。校准双端时钟，从客户端发起加入计到双方首次同步推进，单列人为等待。传输耗时另查实际收发起止，缺关键时间点则该项记为未验证。

- bit 62 的 `[diag_error]` 按调用累计错误日志 `pdx_errors`。`ser_zero`、`xfer_null`、`send_zero` 分别统计原生序列化返回零、创建传输返回空指针和发送返回零，不能据此判定丢包或断线。会话命令数为零是合法结果。
- `client_checks` 优先判定快照不可用、跳过、丢样或 `oos_detail_lost=1` 为 `incomplete`。其余情况下，`checks=0` 且进程历史最高角色 `max_mp!=1` 才记 `na`。剩余的零次比对或缺校验钩子记 `missing`。`observed` 只表明采到比对，仍按第 4、5 步验收。已检测到 OOS 一律判失败。
- `[diag_net]` 的 `*_peak_ms` 是序列化、会话命令、创建传输和发送各自最慢一次调用相对本机诊断起点的毫秒区间。`send_total_ms` 只累计本机发送调用时间。`missing_hooks`、`bad_time`、`*_lost` 非零或峰值为 `na` 时，对应证据不完整。
- bit 63 的 `[diag_join_time]` 分列保存、打包、ZIP 和摘要计算。`*_n` 是记录次数，含失败样本。`*_max_ms` 是最长耗时，`*_peak_ms` 是其本机区间。各段峰值可能来自不同调用或互相嵌套，不可相加。`zip_fail/sha_fail` 分别统计压缩和摘要失败。`[diag_join]` 的 `fast_ms/fallback_ms` 只累计两条路径的 ZIP 调用。
- `h_in/h_out` 是热加入命令前后重置，`h_cmd` 是原生命令主体。新版在主体内只跟踪房主同代唯一热加入命令线程。正常时先测 `h_rebuild`（取得世界锁后重建本地状态缓存），再按条件测 `h_local`（写入内存快照，含自身取锁和放锁）。`h_unwind` 和分段 `*_unwind` 统计异常展开。跨代或采样冲突查 `*_lost`，缺字段或 `*_n=0` 不能按零耗时处理。
- `--mp-unlock 64` 单独测试房主状态重建，基线保持相同掩码并去掉该参数。核对 `[diag_join_combat] main` 的实际命中，`other` 是其余已核调用点，`cold` 计入 `fallback`。客户端这几项应为零。分开报告房主 `h_rebuild`、`h_cmd` 与客户端请求至可选国的时间，另验初态、同步比较与两端报错。
- 联合验证仅用同一诊断构建的 `--mode 16140901068790824960 --mp-unlock 96`（造船 32 加进房 64）。两端必须实际读到 `mask=0x60 ship_hook=1`，另核房主重建命中。旧包拒绝 96，不能凭设置判断启用。同构建用 64 和 96 对照造船增量，省略解锁参数和 64 对照进房增量。首次失步之后的耗时不能作为同步性能结论。
- 定位军事编队分歧时，两端使用 `-TaskTiming` 和 bit 62，分别把 `V3PERF_FORMATION_TRACE` 指向已建的本地 `.local` 下新目录。每进程最多 128 次，查 `[diag_formation]` 的 `enabled/saved/skipped/failed`。用 `python -B scripts/formation_compare.py <房主快照目录> <客户端快照目录>` 按逻辑小时配对。普通校验下 10 月 7 日 06 时发现分歧应优先对比 00 时生成的样本。首个不同的累计值只能缩小排查范围，需再核对字段出入、顺序和写入源。快照仅保留在本地，不替换原生校验或转储。
- 在 `scripts/mp_run.py` 两端使用 `--formation-trace --region-order` 测区域顺序，另查 `[diag_region_order]`。`enabled=1` 仅表示已挂接。`ticks` 计进入收尾检查的次数，`batches` 计通过检查的非空批次。`added` 是各批次长度之和，`moved` 是插入时前移的项数，同一项可能跨批重复计数。逐端核对 `blocked/busy/rejected/unowned/failed`、`saved` 与文件是否齐全。两端原始顺序可以不同。配对保留 `formation-*.bin`、`regions-*.bin`、`region-order-*.bin`。并行数据库写出时只能核对数据库整体与缓存明细，不能宣称核过每条数据库对象。缺区域快照时不能推断区域相等。
- bit 63 出现 `bad_gen` 时，从 `[diag_join_gen]` 核对首次回退的 `save/pack/zip` 会话代次。`bad_gen_args` 是其中同时不满足参数条件的累计次数。`resets` 按代次列出销毁/初始化（`D/I`）、重同步（`R`）、读档开始/成功/失败（`L/l/F`）、热加入命令进入/返回（`H/h`）和异常展开（`U`）。`same_thread` 逐位标记是否与 ZIP 同线程（`1/0`）。历史仅保留 8 次，`?` 表示未知，`unavailable=1` 表示首例详情不可用。旧版遇到代次变化一律保留原压缩参数。
- 新候选的 `fresh` 只统计满足[本次序列化输出与热加入时序检查](ENGINE_RE_NOTES.md#26-热加入压缩与轮询)后选择等级 1 的调用。它同时计入 `fast` 和 `bypass`，不计入 `bad_gen`。`bypass` 表示未完成重复键观察。压缩失败仍可能计入 `fast`，须另查 `zip_fail`、传输和双端同步。旧日志缺少 `fresh` 时不能推断其值。
- `fresh_reason` 只解释首个仍因代次变化回退的样本。`no_output` 表示未取得可用的单次序列化结果，`no_h` 表示序列化前后未满足热加入边界，`layout` 表示当前流与输出描述符的身份或布局检查失败，`other` 还需结合 `args_ok`、代次与角色判断。仅见 `resets=H` 或 `same_thread=0` 不足以证明快压条件成立。

**VC 1878 公开房间**。两端只启用同版 Victorian Century，使用独立 `-userdir`。正式游戏用 `-host_server=<公开房名> -loadsave=VC1878` 读档时，`dedicated_server.log` 实测默认要求人数和延时均为 0，房主会自动推进。两次开房在客户端加入前分别预跑了 12 和 10 个 tick，均须排除。需要人工控制起点时，由房主暂停并确认日志最后一次切换为 `Paused: true`、游戏时钟停止。双方选国就绪且暂停时刻一致后再解除暂停，从共同推进的首个 tick 计时。

1.15.3 双机实测追加 `-auto_run_num_players=2 -auto_run_start_delay_sec=120`，在独立隐藏桌面保留原生渲染，不加 `-nographics` 或 `-handsoff`。先核对 `Number of required players: 2` 和 `Start delay (s): 120`。从 `Init auto run` 起算满 120 秒且有效玩家达到门槛后才允许推进。本轮初始化约 132 秒、客户端加入约 64 秒后才见 `Starting auto run`、速度索引 `4`（五速）和 `Paused: false`。这组参数不能保证等到双方选国就绪，房主是否计入人数仍待单独核实。持续联机不加 `-run_until`。两端本地日期可相差数周，较快房主到期会退出，客机仍在追赶。验收窗口按较慢端的真实同步检查裁切。

开局前核对房主时钟停在 1878.10.1 00 时，客户端加入后才出现首条 `Processing Tick`（06 时），本轮预跑为 0。双端计时取双方时钟均能确认的共同推进区间。限期测试加 `-run_until=1878.12.1`，实测末条为 `1878.12.1.6`，首末 245 个采样点覆盖 244 个六小时间隔（61 天）。以实际末条、`session_exit` 和退出码 0 确认结束，不能假定目标日零时即退出。持续联机省略 `-run_until`，遇 OOS 保留原生暂停和转储，停止统计后续推进。

交互测试改用独立可见窗口、单独的 `-userdir`、非观察者存档，不设置测试追踪变量。前台分段采集 `WM_NULL` 响应，记录操作与暂停状态，按 PID 关联退出快照。窗口消息响应不能替代实际面板刷新与命令执行证据。启动副本须保留原安装所需配置文件，缺失时可能在引擎初始化前报解析错误。

### 如何排查实验没有生效

遇到候选组合和默认组合耗时相近时，先判断实验参数有没有到达引擎，再讨论优化是否有效。按下面的顺序检查，适用于使用当前启动链的实验。

1. 在 [scripts/benchmark.py](../scripts/benchmark.py) 检查命令行解析后的环境清理，再看 [scripts/v3.py](../scripts/v3.py) 给子进程传入了什么。通过 [Play.exe](../native/play.cpp) 进入游戏时还会清理测试变量。
2. 在 [engine.cpp](../native/engine.cpp) 搜索 `V3PERF_TEST_TRACE`。仅开启记录时引擎才读取 `V3PERF_TASK_TEST`，否则使用 `feature::player`。
3. 对照 [features.hpp](../native/scheduling/features.hpp) 检查 `engine.csv` 第 9 列（[scripts/compare.py](../scripts/compare.py) 中的 `r[8]`），确认有效组合只改变了目标位及其必要依赖。没有记录或模式不符的轮次不参与归因。

## 保留完整错误日志

游戏只保留 `error.log` 和最近的 `error.1.log` 至 `error.5.log`。长局只比较退出时剩下的文件，可能漏掉早期报错。两组轮转次数不同时，还可能把同一条报错误判为新增或减少。

- 运行期间，[scripts/benchmark.py](../scripts/benchmark.py) 按轮转顺序把已关闭的分段复制到本轮的 `error-history/`。退出后，`run.json` 中的 `error_log_sha256` 依次记录每一段和最终 `error.log` 的摘要。移动本地结果时保留整个目录，勿提交原始日志。
- [scripts/compare.py](../scripts/compare.py) 要求明确的整数退出码 0。它核对分段和摘要，同一段在归档和游戏日志中各有一份时只统计一次。不同段即使内容完全相同也分别计数。非零退出码的日志仅供诊断，即使已有自动存档也不能纳入对照。
- 如果在两次采样间轮转过快、归档有缺口或文件与摘要不符，重跑该组。没有摘要清单的旧结果必须保留 `error.log`，且没有归档目录、备份编号连续并少于五份。不要删除归档或清单来绕过检查。

错误差异覆盖整个运行过程，包括预热和计时结束后等待自动存档的阶段。定位报错时，可结合 `ticks.csv` 核对出现的游戏日期。即使差异出现在计时窗口外，也要保留完整的比较结果。

## 结果判读

- **模拟结果**。查看 [scripts/compare.py](../scripts/compare.py) 的 `same_simulation`，并确认 `added_errors` 和 `removed_errors` 均为 `{}`。错误增减为空表示两组没有差异，原有报错仍可能存在。
- **存档状态**。`same_save_state` 比较归一化后的状态，忽略可变文件头与本地时间等元数据。模拟结果比较还会按场景处理已验证的提示令牌。两者都不能证明文件逐字节相同。
- **存档兼容性与画面**。按[提交前检查](CONTRIBUTING.md#五提交前检查与许可协议)另做双向读档和同场景画面对比。
- **长期稳定性**。单独记录崩溃、分叉和缺少对照的场景。[百年测试](RESULTS.md#百年稳定性测试与已知差异)与 120 天基准的结论不能互相替代。

## 只读测量五速

[scripts/tick_timer.py](../scripts/tick_timer.py) 可以给正在进行的单局计时，也能回查已保存的日志。它不会启动、暂停或关闭游戏。以下命令任选一条。

```powershell
python -B scripts/tick_timer.py --live
python -B scripts/tick_timer.py --history "<logs>\dedicated_server.1.log" "<logs>\dedicated_server.log" --start 1894-02-01 --days 120
```

- 实时模式要求只有一个运行中的游戏进程，并且 `dedicated_server.log` 持续记录 Tick。默认查找 Windows 文档目录下的游戏日志，可用 `--log` 指定文件。若没有五速记录，先切到四速再切回五速。计时从新观察到的首个五速 Tick 的下个月 1 日开始，120 个游戏日共有 481 个时间点。暂停、变速或中断会重置窗口，10 分钟超时仅停止计时器。
- 历史模式按从旧到新的顺序读取同一局的一份或多份日志，时间精度为整秒。省略 `--start` 时也从下个月 1 日起算。`--days` 默认为 120。两种模式都按每年 365 天计算。
- 查看 `days_per_second` 获取每秒推进的游戏天数。实时模式按日志到达时间计时，可能受写入缓冲影响。它将筛选出的时间点、进程资源样本和 `results.json` 写入本地 `.local/ticks_*/`。历史模式只输出结果。这些记录无法验证补丁是否激活或两组模拟结果是否一致。
