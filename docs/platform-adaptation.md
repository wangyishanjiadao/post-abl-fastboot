# 平台适配与底层补丁

[返回 README](../README.md)

本文档记录 Redmi K60 Pro 的早期启动诊断，以及 Lenovo Legion Tab Y900 13"（`TB522FU` / `mojito`）在 Qualcomm SM8750（`Pakala`）平台上的内存布局、帧缓冲显示与 Post-ABL DXE 驱动兼容性补丁细节。

## Redmi K60 Pro 早期启动诊断（socrates / SM8550）

此移植处于真机验证阶段。原厂 `uefi.elf` 内的 `uefiplat.cfg` 指定 DXE Heap 从 `0xBAB00000` 到 `0xC7CC0000`（不含末地址）。移植版保留这个范围和独立的 UEFI FD。寄存器区只保留原厂的 PERIPH_SS、USB 和 AOSS 各一份，AOSS 已覆盖 AOP 消息区。

设备配置启用 `PcdPablPrePiDiagnostics` 和 `PcdPablEarlyVerboseScreenLog`，校验配置为 `verify.prepi_diagnostics`。第一项默认关闭。当前诊断版显示 `[DIAG-10] PrePi`，若进入 UFS 诊断驱动，还会显示 `[DIAG-10] UFS trace ready U1-U8`。各标记表示程序到达该处。

| 最后一条标记 | 下一段需要检查的代码 |
| --- | --- |
| P01 | 调试代理和定时器 |
| P02 | 构造首个 HOB，写入 DXE Heap |
| P03 | 设置 HOB 指针并回读指针和内存边界 |
| P04 | 输出 MemoryPeim 入口的 INFO 日志 |
| P05 | 创建内存描述符、建立页表并启用 MMU |
| P06 | MMU 已开启，继续构造 FDT、栈、CPU 和性能 HOB |
| P07、P08 | 进入和返回 PlatformPeim |
| H1 | 两个 SEC 接口查找已返回，检查 HOB 链表和 FV2 记录 |
| H2、H3、H4 | 依次写入 Info Blk、共享库和固件卷基址 |
| H5、H6、H7 | 写入调度器、SEC DTB 指针，随后确认平台 HOB 已就绪 |
| P09、P10 | 库构造函数和可选的调度器，禁用多线程时跳过 P10 |
| P11、P12 | 解压固件卷和移交 DXE Core |

后续真机录像已出现 DXE 调度日志，最后可辨认的模块为 `UFSDxe.efi`。DIAG-3 的初始页表没有映射 UFS 寄存器。DIAG-4 按 [Linux SM8550 设备树](https://github.com/torvalds/linux/blob/master/arch/arm64/boot/dts/qcom/sm8550.dtsi) 的 `ufs_mem_phy` 与 `ufs_mem_hc` 增加两个独立的设备内存区，分别为 `0x01D80000 + 0x2000` 和 `0x01D84000 + 0x3000`。保留中间两页空洞。尚未确认 DXE 是否另行映射了这些地址，也未确认黑屏根因。

DIAG-4 将诊断字体从 2 倍放大到 4 倍。屏幕省略常规协议安装和镜像地址消息，原始字节流仍送入内存环形日志。驱动名来自加载器的文件名片段，部分镜像只提供 GUID。状态码 `V03040002` 显示为 `[DXE] BEGIN`，`V03040003` 显示为 `[DXE] RETURN`。后者说明驱动入口已返回，返回值可能是错误。观察青色线条上方的新日志，屏幕循环写入时下方会保留上一轮内容。

DIAG-2 真机日志已到达 P07，原厂调度器和 SEC DTB 接口地址分别为 `0xA703A948` 和 `0xA703A0C8`。接下来的 FV2 搜索依赖每项的长度推进。DIAG-3 在写入初始 HOB 前对尚未使用的 DXE 堆首 64 KiB 执行缓存失效操作。平台代码按堆范围和原始链尾检查每条记录，避免零长度导致遍历无法前进。若出现 `[HOB] bad record`，请记录地址、类型和长度。错误路径会输出 `[FAIL] PlatformPeim` 并停止，避免将损坏的链表传入 DXE。实机是否存在缓存或记录损坏仍待验证。

诊断版在 PrePi 主核临时使用位于可执行 FD 内的异常向量。发生异常时，记录异常级别、向量槽、ESR、ELR、FAR 和 LR，然后停止。FAR 是否有效取决于异常类型。若栈、取指或屏幕写入已失效，异常信息可能无法显示。进入 DXE 加载流程前恢复原向量。请保留同一次构建的 FD 和 `ArmPlatformPrePiUniCore.map` 供定位。只做临时启动测试，拍下完整屏幕和最后一条标记。当前移植版充电驱动的温度读数固定，测试期间避免长时间接电或无人看管。

### DIAG-5 的 UFS 采样

DIAG-4 真机录像在 `UFSDxe.efi` 的 BEGIN 后约 5 秒变黑，未观察到 RETURN。DIAG-5 在 socrates 的 APRIORI 列表中加入 `UfsTraceDxe`，使用 DXE 状态码通知识别目标镜像。校验脚本检查驱动顺序和 UFSDxe 的完整 SHA-256。更换原厂驱动时必须重新核对字段布局。诊断驱动只读取目标镜像的数据区，不访问控制器寄存器，也不向存储设备发命令。

`UFS trace ready` 表示已注册回调。`[UFS] sampling 250ms` 表示已匹配目标，随后尝试每 250 毫秒采样一次，最多 16 次。若驱动返回会显示 `[UFS] entry returned`。若中断、事件调度或显示刷新停止，采样行也可能停止，不能据此单独推断硬件故障。

| 字段 | 含义 |
| --- | --- |
| S、B | 主机状态字节、寄存器基址指针是否非空 |
| UIC | 驱动最近记录的链路命令，十六进制 |
| N、E | 累计错误数、八项循环记录中的最新错误编号，E 为十六进制 |
| IS | 驱动上次保存的中断状态快照，可能尚未更新 |

### DIAG-6 的 UFS 启动路径

DIAG-5 录像约 5.63 秒时已出现 `UFSDxe.efi`、`[DXE] BEGIN` 和 `[UFS] sampling 250ms`。11.30 秒仍能看到日志，11.33 秒已黑屏。没有看到编号采样、`[UFS] entry returned` 或再次开机的画面。该次构建记录的镜像 SHA-256 为 `a2965041f098232a87ac4a9c889198523fd7dfdb9448d0c4d06f38d96cc1c578`。录像只可辨认版本标记，不能据此确认文件哈希、重启原因或故障指令。

DIAG-6 增加一页 `UFS GCC` 设备内存映射（`0x00177000 + 0x1000`）。原厂驱动的时钟函数会直接读写 `0x00177074`。此前的初始页表缺少该页，进入驱动时的实际映射仍待实机确认。

驱动改动仅适配 socrates 的 `OS3.0.304.0.WMKCNXM`。UFS 启动分支在 `0x3A00` 保留 ABL 已配置的 IOMMU 域，其他启动介质分支保持原样。热启动分支在 `0xFF54` 调用原时钟函数，主机状态为零时尝试退出 Hibern8 并调用 `0xE204` 清理 UIC 错误。随后由原有的 `DME_PEER_GET` 判断链路能否继续。设备逻辑单元 `0xD0` 在 `0x9574` 改用原驱动的 START STOP UNIT，保留紧随其后的失败判断。以上是待验证的兼容性改动。

`[UFS] armed 10ms` 表示已成功设置首次定时器。首条采样后改为每 250 毫秒采样一次，最多 16 条。下面的状态码在进入对应调用前主动上报，不依赖定时器。若只看到 `PROGRESS CODE: V0305855n I1`，末位 `n` 对应 `Un`。不同分支可跳过部分标记。

| 标记 | 将要执行的操作 |
| --- | --- |
| U1 | 初始化驱动锁，随后检查启动设备并请求 HWIO 映射 |
| U2 | 打开设备逻辑单元 |
| U3 | 请求 UFS 供电，随后分配传输队列 |
| U4 | 配置热启动时钟 |
| U5 | 尝试退出 Hibern8，随后清理残留错误 |
| U6 | 查询对端链路属性 |
| U7 | 启动设备逻辑单元 |
| U8 | 读取设备信息 |

本次含 U1–U8 的 DIAG-6 镜像 SHA-256 为 `d0c067a299f4590d71e960498f73e39f5aeab4a6ad6c4728dcbb27d198af2c8e`。构建时使用本地已有的 `PcdDebugPrintErrorLevel=0x8007ee4f`。后续重新构建时版本头可能变化，应以当次校验报告为准。

仅临时启动并全程看管。充电驱动的 `BATT_THERM` 仍固定为 25 °C。拍摄青线前的最后几行，记录最后一个 U 标记、采样值和黑屏时间。若出现 `[UFS] entry returned`，继续记录下一驱动和是否出现菜单。入口返回本身无法确认已枚举存储。

补丁的汇编源见 [UfsWarm.S](../src_overlay/Platforms/KailuaPkg/Device/xiaomi-socrates/UfsTraceDxe/UfsWarm.S)。它按 RVA 排列，空洞不能写回驱动。构建直接使用已修改的 `UFSDxe.efi`。[设备配置](../config/devices/sm8550/xiaomi-socrates.json)列出待校验的字节区间，校验脚本另核对整份驱动的 SHA-256。安装 `pefile` 和 `unicorn` 的主机可在仓库根目录运行 `python scripts/test_socrates_ufs.py`。仿真执行驱动指令，模拟寄存器、时钟协议等外部服务，无法验证真实供电、DMA、存储读写或 USB 枚举。

### DIAG-7 的时钟与 UFS 映射

DIAG-6 实机录像在约 4.94 秒时已出现以下错误，10.78 秒仍能看到断言，10.82 秒画面已黑。视频结束前没有再次出现开机画面。青线下方是回卷前的旧日志。本次尚未到达 UFS 驱动。

```text
[DIAG-6] ClockDxe.efi
[DXE] BEGIN
Failed to map PhysicalAddr:0x100000, size:0x200000, SetMemorySpaceAttributes
...
Clock_InitBases failed.
...
ASSERT DebugLib.c +78: Format != ((void *) 0)
```

原厂 `HWIODxeDriver` 按 `DALSys` 表中的父区域请求映射。`DALSys` 先检查起始地址的 GCD 描述符。起点未映射时，驱动尝试注册整个区域，若中间已有一页被占用，DXE Core 会拒绝添加。起点属于 MMIO 时，驱动直接复用该地址，不逐页检查其余范围。映射错误消息是多个失败分支共用的，单凭末尾的 `SetMemorySpaceAttributes` 无法断定哪次调用失败。

| 原厂区域 | 地址区间（不含末地址） | DIAG-6 的局部映射及影响 |
| --- | --- | --- |
| `CLK_CTL` | `[0x00100000, 0x00300000)` | `0x00177000` 的 4 KiB 页与整段申请冲突，仿真可复现同一组地址、长度和时钟失败返回值。 |
| `UFS_MEM_UFS_2LANE_G5_REGS` | `[0x01D80000, 0x01DA0000)` | 起点已被 PHY 占用。仿真中 UFS 和 ICE 子区域查询都返回地址，但 `0x01D88000` 未映射。未确认这是否造成 DIAG-5 黑屏。 |

DIAG-7 删除这两段范围内的三条 PrePi 描述符，由 DXE 动态注册。保留 DIAG-6 的 UFS 兼容性补丁和 U1–U8 标记。镜像校验检查驱动顺序、原厂父区域记录和完整的 PrePi 地址区间。构建后可运行 `python scripts/test_socrates_hwio.py`，使用 `pefile` 和 `unicorn` 执行镜像中实际的 `Clock_InitBases`、HWIO 及 DALSys 映射代码。GCD、内存分配和日志由测试模拟。DIAG-7 在仿真中成功解析全部 7 个时钟基址，仍需实机确认。

本轮 DIAG-7 镜像 SHA-256 为 `30f626570e21360d55ed6519bb6d8c77bff300d3d94945840ffd333b8a087888`。临时启动时先检查 `ClockDxe.efi` 对应的 `[DXE] RETURN` 和后续驱动名，再记录最后一条 UFS 标记或新的错误行。温度读数仍固定为 25 °C，测试期间需有人看管。

### DIAG-8 的电源键确认

DIAG-7 实机反馈已到达首次许可页面，音量键可以移动选项，电源键无法确认。照片没有显示固件哈希，尚未验证 Fastboot 命令或存储读写。

`PatchedBinaries/ButtonsDxe.inf` 引用的驱动将单按电源键编码为 `ScanCode=0, UnicodeChar=0x0D`。LinuxLoader 的 `GetKeyPress` 仅读取 `ScanCode`，菜单把零当作无按键。`MenuKeysHandler` 需要 `SCAN_SUSPEND`（`0x0102`）才能调用 `PowerKeyFunc`。

DIAG-8 仅对 socrates 在 DSC、固件卷和 APRIORI 中改用原厂 `Binaries/QcomPkg/Drivers/ButtonsDxe/ButtonsDxe.inf`。原厂驱动在 `0x3B80` 加载 `0x0102` 并跳到 `0x3AD8` 写入扫描码。校验脚本检查打包驱动的 GUID、调度顺序、上述指令和文件 SHA-256。许可页原有的 10 秒同意等待时间和手动选择保持不变。

仿真中，DIAG-8 的短按在许可页和 Fastboot 菜单各触发一次确认回调，音量上、音量下和双音量键仍分别发出 `0x01`、`0x02`、`0x17`。测试使用模拟的 UEFI 输入协议并在动作回调入口截停。实机可先选中 `Language: English / 中文`，短按并松开电源键，观察是否只切换一次语言。该项不改变许可决定。温度读数仍固定为 25 °C，仅做有人看管的临时启动测试。

本次 DIAG-8 镜像 SHA-256 为 `a119c0aa89144c127b057d898ab68bcf89ada6d086a1db06b0f72cd22838f3c8`。

### DIAG-9 的 kernel_boot 输入布局

DIAG-8 实机照片已显示中文 Fastboot 主菜单、当前槽位 `_a` 和 16 个 Super 子分区。主机收到设备返回的 `Non-zero padding after vbmeta at 0x5FFFFC0`，说明 Fastboot 命令已到达固件。`CmdFlash` 在 `ValidateAndPlanTrailingBootImage` 失败时直接结束该次请求，尚未调用尾随分区写入函数。主机传输进度不能代表分区写入进度。

所提供的 `boot_a.img` 是 192 MiB 的分区读回文件。前 96 MiB 是完整的 Boot v4 镜像，后 96 MiB 全零。内核对齐后结束于 `0x2D61000`，后接 16 KiB GKI 证书区，VBMeta 位于 `0x2D65000`，长度 `0x380`。唯一的 `AVBf` 位于 `0x5FFFFC0`。在仿真中为这份输入的物理末尾 `0xBFFFFC0` 增加一份相同页脚即可重现上述报错。原始 USB 传输内容未抓取，无法确认额外页脚的来源。

| 输入 | DIAG-9 记录的逻辑镜像长度 |
| --- | --- |
| 96 MiB 标准镜像 | 96 MiB |
| 192 MiB 读回文件，前 96 MiB 含页脚，余下全零 | 96 MiB |
| 同上，物理末尾再带一份完全相同的 64 字节页脚 | 96 MiB |
| 192 MiB 标准镜像，只有物理末尾带页脚 | 192 MiB |

`PcdPablPaddedBootImageSize` 默认关闭，仅 socrates 设置为 `0x06000000`。特殊处理仅适用于 v4、总长恰好为配置值两倍、逻辑末端存在 `AVBf` 的输入。固件检查扩展区、页脚一致性和原有的负载边界、VBMeta 范围及填充。压紧后的元数据按逻辑镜像记录 `OrigPartitionSize`，重建不包含传输层额外的零和重复页脚。保留物理备份以供完整恢复。输入布局校验不验证整个系统的 AVB 信任链，也不能证明目标分区前段已安装 PABL-FB。

在有 WSL 构建树和 zlib 开发头文件的环境中运行 `WORK_DIR=/path/to/work python3 scripts/test_trailing_boot_padding.py`，直接编译固件中的校验函数并检查边界条件。测试没有块设备写入接口。

`SharedImemBootCfgVal` 缺失时仅提示一次，仍可通过存储卡信息协议识别存储种类。诊断菜单在电压不可用时显示十六进制状态码，`Ex` 表示查找 ChargerEx 协议，`P` 表示供电检查，`V` 表示读取电压。旧版协议不支持供电检查时 `P=3`。本轮没有修改充电控制或固定的 25 °C 温度读数。

DIAG-9 的 ARM64 校验路径对上述样本的四类输入均得到相同的紧凑负载长度 `0x2D653C0`，损坏的页脚、填充和 VBMeta 魔数均被拒绝。仿真在分区写入前停止，尚无本次固件的真机写入或 Android 启动结论。多次构建使用相同的屏幕标记，测试时需同时记录校验报告中的镜像 SHA-256。

### DIAG-10 的电池电压

DIAG-9 实机显示 `[P=3 V=3]`。这表示 ChargerEx 供电检查和电压读取均返回 `EFI_UNSUPPORTED`，具体是哪项平台检查失败仍待实机确认。DIAG-10 优先使用 ChargerEx 提供的有效电压。在未取得读数时，socrates 通过 `PcdPablPmicFg10019` 启用[原厂电量计读取](../src_overlay/Platforms/QcomModulePkg/Library/BootLib/PmicFgVoltage.c)，其他机型默认关闭。

该接口依据 socrates 的 `PmicDxe` 核对。协议 GUID 为 `9aed0312-724a-4209-8620-f93de0bbd8fb`，修订号为 `0x10019`。协议表位于 RVA `0x34BD0`，偏移 `0x18` 的电池状态函数位于 `0x21440`。固件检查修订号和方法相对位置，构建校验核对整份 PMIC 驱动的哈希。更换原厂固件需重新验证接口。

状态结构中偏移 `+8` 是 VBATT 读数，偏移 `+16` 是开机开路电压。这个特定版本的驱动会合并电流和电压的错误码，只有电压转换成功才写入 VBATT。每次调用前清零整个结构，独立判断各字段。VBATT 取值范围为 2000–5000 mV。开机开路电压仅取大于 3000 且不超过 5000 mV 的值，排除原厂的 3000 mV 保底值。范围用于过滤无效数据，不表示允许刷写。

| 菜单与查询结果 | 含义 |
| --- | --- |
| 普通 mV 值，来源为 `charger-ex` 或 `pmic-fg` | 当前查询取得电压读数。菜单空闲时约每 30 秒刷新。 |
| `[PON OCV]`，来源为 `pon-ocv-only` | 仅有开机时的开路电压，`battery-ocv` 返回该快照，`battery-voltage` 返回 0。 |
| `unavailable`，带 `[FG=...]` | 没有可用读数。`E` 表示未找到协议，`3` 表示不支持，`7` 表示设备错误或没有有效样本。 |

通过 [Fastboot 变量](fastboot-commands.md) 查询 `battery-voltage-source`、`battery-voltage` 和 `battery-ocv`。这些查询不修改充电参数或 `TargetBatterySocOk` 的判定。电池温度仍固定为 25 °C，测试时需有人看管。

设置 `LINUX_LOADER_MAP` 为同一批次的 `LinuxLoader.map`，运行 `python scripts/test_socrates_battery.py`。仿真使用镜像中的 LinuxLoader、ChargerEx 和 PMIC 电量计代码，模拟 ADC、SPMI 和电流输入。实际电压及刷新仍需实机核对。

## 目标硬件与镜像规格

- 机型 / 代号：Lenovo Legion Tab Y900 13" / `TB522FU`（`mojito`）
- SoC / 平台：Qualcomm SM8750（`Pakala`）
- 内存 / 存储：12 GB LPDDR5X + UFS
- 显示面板：`3840x2560` BOE NT36536E Dual-DSI Video-Mode LCD（`Panel_mojito_boe_nt36536e_38_dvt2.xml` 等）
- Boot 镜像格式：Android Boot Image v4（携带 `BootShim` 与 LZMA 压缩的 `SM8750_EFI.fd`，产物位于 `output/target/product/sm8750/lenovo-tb522/nosb_debug/images/uefi_tb522_nosb_v4.img` 与 `output/target/product/sm8750/lenovo-tb522/nosb_debug/intermediates/SM8750_EFI_TB522_NOSB.fd`）

## 12 GB 内存映射与 `SecProtocolFinderLib`

`PlatformMemoryMapLib` 中的物理内存区域已对齐 TB522FU 原厂 UEFI 布局：

| 区域名称 | 起始地址 / 大小 | 说明 |
| --- | --- | --- |
| `Global SYNC` | `0x82600000` | 全局同步保留区 |
| `FD Reserved I` | `0xA7000000` | 固件描述符保留区 |
| `DBI Dump` | `0xB81C0000` | DBI 异常转储保留区 |
| `DXE Heap Low` | `0xBD930000`（`0x046D0000`） | 低于原厂 `ramoops` 窗口的 DXE 堆扩展区 |
| `Qcom Ramoops` | `0xC2000000`（`768 KiB`） | 原厂 `/soc/qcom_ramoops` 非缓存保留区（避免 DXE 堆/缓存写入破坏 ECC） |
| `DXE Heap` | `0xC20C0000`（`0x15F40000`） | DXE 阶段主堆与栈所在内存 |
| `Kernel Log` | `0xF3000000`（`2 MiB`） | 热重启 UEFI 环形日志与按需 Linux `ramoops` 共享保留窗口 |
| `Display Reserved` | `0xFC800000` | 显示帧缓冲保留区 |
| `UEFI FD` | `0xFF300000` | UEFI 固件镜像加载区 |

同时修复了 `SecProtocolFinderLib` 中的 40 字节 TE（Terse Executable）RVA 协议扫描逻辑，确保 SEC 阶段能够正确定位并发布原厂 DXE 协议。

## `3840x2560` 帧缓冲日志与显示输出

- `FrameBufferSerialPortLib`：针对 `3840x2560` 高分辨率面板提供自适应 3 倍字体缩放、按行滚动清除以及 D-Cache 回写。
- 共享 `FBCON_WINDOW` 区域控制：进入 Fastboot UI 后将日志输出限定在屏幕下 1/3 区域（避免遮挡上方的 `Device Info` 信息），退出 Fastboot 启动 ESP 时恢复全屏输出。
- `SimpleFbDxe`：移除启动时的清屏操作以避免闪烁或抹除前期画面，并在帧缓冲更新路径加入 `WriteBackDataCacheRange()` 确保显示缓存一致性。

## Post-ABL DXE 二进制兼容性补丁（共 7 个驱动）

由于自编译 UEFI 通过 Android Boot Image v4 在原厂 ABL 之后接管运行（Post-ABL），部分原厂二进制 DXE 驱动若重复执行硬件初始化或释放外设状态会导致异常，因此对以下 7 个驱动实施了二进制兼容性补丁（不包含 `GlinkDxe`）：

- `ClockDxe.efi`（`@0x427c -> 13000014`）：跳过 `Clock_DriverInit` 末尾的 SM8750 CESTA（`disp_cesta` `/soc/cesta@af27000`）重初始化循环，避免清除 ABL 留下的显示硬件投票导致灰屏。
- `SPMIDxe`、`PmicDxe`、`QcomWDogDxe`、`UFSDxe`、`UsbConfigDxe`：跳过 `ExitBootServices` 之后的二次 IOMMU / 外设初始化，并保留 USB 与 UFS 控制器状态以供后续内核或 ESP 使用。
- `PmicDxe.efi` 与 `QcomChargerDxeLA.efi`（电池电压读取与 `ChargerExDxe` 支持）：为保留 `PmicDxe` 的只读 PMIC/SPMI 写保护补丁（`@0x13570` 与 `@0x1d77c`），将 `pm_chg_get_vbatt`（`@0x14388`）重定向到基于只读 I2C 的 Mitsumi MM8013 电量计读取函数（`fg_mm8013_init` `@0x1c91c` 与 `fg_mm8013_get_vbat` `@0x1c988`），并去除 `fg_mm8013_get_vbat` 内的冗余调试输出调用（`@0x1c9f8`）；同时修改 `QcomChargerDxeLA.efi`（`@0xc5ac` / `@0xc5b4`）跳过依赖 SPMI 写的 `BATT_THERM` ADC 查询并返回常量 `25` °C，使 `ChargerExDxe` 能在无 SPMI 写权限的 Post-ABL 环境下提供只读电压与刷机电压阈值判断（`3150 mV`）。

> [!CAUTION]
> 请勿随意移除 `SPMIDxe` / `PmicDxe` 的启动期写保护补丁或修改未验证的电源管理配置，**错误的电源管理或 PMIC 寄存器写入可能导致供电异常甚至永久损坏设备硬件**。
>
> 由于 `QcomChargerDxeLA.efi` 的 `BATT_THERM` 温度采样已被补丁替换为恒定返回 `25` °C，Post-ABL UEFI / Fastboot 运行期间软件层无法感知真实电池温度，UEFI 阶段的软件过温与低温充电保护处于失效状态。**严禁在高温、低温、散热不良或无人值守状态下长时间停留在 Post-ABL UEFI / Fastboot 界面连接电源或充电，否则可能因电池异常发热引发鼓包、热失控起火、永久损坏硬件甚至造成人身伤害事故**（引导进入操作系统内核或重启回原厂 ABL 后将恢复由各自驱动接管温控）。

## 多硅片 Core 与 `OemPlatformLib` 厂商解耦

为支持多个高通 SoC 与不同 OEM 机型共享核心代码，PABL-FB 将与特定硅片及厂商强耦合的能力从通用 `AndromedaPkg` / `QcomModulePkg` Core 中抽离：

- Core 动态硬件发现：`ramoops` 与 `LIVE_RING` 不再硬编码固定物理地址，而是通过 `GetPablRamoopsRegion()` / `FormatPablRamoopsCmdLine()` 统一从当前设备 `PlatformMemoryMapLib` 的 `"Kernel Log"` 区域动态计算基址与长度；ABL FDT 交接 HOB 统一命名为 `gPablAblFdtHobGuid`，USB 回退序列号默认基于 `PcdABLProduct` 拼接。
- `DeviceInfo` OEM 负载隔离：`DeviceInfo` 偏移 `3272` 起的 `76` 字节保留区在 Core 中定义为不透明的 `OemPayload`（通过只读/受门控的 `ReadDeviceInfoOemPayload()` 与 `WriteDeviceInfoOemPayload()` 访问），避免非对应厂商设备解释或改写私有 RPMB 数据结构。
- 无环抽象接口 `OemPlatformLib`：定义于 `QcomModulePkg/Include/Library/OemPlatformLib.h`，通过 `OEM_BOOT_OPS` 与 `OEM_FASTBOOT_OPS` 回调桥接向 `BootLib`、`FastbootLib` 与 `UpdateCmdLine` 提供厂商扩展点；在 `Andromeda.dsc.inc` 中通过 `$(OEM_PLATFORM_LIB_INF)` 绑定（默认 `OemPlatformLibNull.inf`）。
- 独立子能力 FixedPCD 开关（全部默认 `FALSE`）：
  - `PcdOemLenovoHasOemOwnInfo`：控制 `oemowninfo` 分区读取、保护分区追加、`oem oemowninfo-get`、`gserialno`/`pserialno`/`build.display.id`/`modelname`/`oemowninfo-region` 变量，以及 `androidboot.lenovo.*` / `androidboot.countrycode=` 内核参数（无 `oemowninfo` 分区的联想机型如 `TB710FU` 保持 `FALSE`）。
  - `PcdOemLenovoHasRpmbRegion`：控制 RPMB `OemRegion`（`PRC`/`ROW`）解析、`oem toggle-region`、`rpmb-region` 变量以及 Fastboot 菜单区域状态行。
  - `PcdOemLenovoHasBoardIdDxe`：控制是否调用原厂 `BoardIdDxe` 协议发布 `hwboardid`。
  - `PcdOemLenovoHasBlUnlockSn`：控制基于 `ChipInfo` 与存储卡序列号派生发布 `BL_UNLOCK_SN1/2`。
  - `PcdOemReportWifiOnlyNoImei`：控制是否发布无基带平板的 `imei1`/`imei2`/`meid = "NotSupport!"` 占位变量。
- 通用平台行为 FixedPCD 开关：
  - `PcdPablNoAvbSupported`（默认 `TRUE`）：对无法移除 `vbmeta_a` 且原厂 ABL 已封锁 TZ 的非 NO_AVB 机型设为 `FALSE`（参考实现为 `sm8475/xiaomi-mayfly`），编译期锁定开启 AVB2 透传并隐藏/禁用全部 RPMB 读写操作、菜单与变量（配套需在 DXE 侧补丁跳过 TA 自动加载调用）。
  - `PcdPablSuperRequiredPartitions`（默认 `"odm,product,system,system_ext,system_dlkm,vendor,vendor_dlkm"`）：按机型声明 `super` 健康检查的必检逻辑分区逗号分隔清单（如无 `system_dlkm` 的机型可按需覆写）。
