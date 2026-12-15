# DockHide — 隐藏 HyperOS 底栏最近任务（MiDuo 兼容）

**LSPosed / Vector 原生模块 · libxposed API 102 · 包名 `io.github.yg.dockhide`**

DockHide 在 MiDuo 正常启用的情况下，隐藏小米桌面底栏（Dock）里动态显示的最近任务图标，只保留固定的 5 个应用。

**仓库**：https://github.com/LiinterM/DockHide ｜ **发布**：https://github.com/LiinterM/DockHide/releases

> **已验证环境**
> - Xiaomi 18 Fold（lhasa），Android 17 / HyperOS 4.0.31.0.XPNCNXM
> - `com.miui.home` 8.01.03.308（versionCode 801030308）
> - MiDuo 1.5.1（`dev.duo.hookprobe`）
> - LSPosed 2.2.1（API 102）
> - DockHide 2.0（versionCode 7）
>
> 验证范围：内屏竖屏。外屏、横屏和其他桌面版本尚未单独验证，详见“限制”。

## 效果

- 底栏只剩 5 个固定应用：电话、微信、Chrome、哔哩哔哩、Spotify。
- 打开其他 App 再回到桌面，两个最近任务图标也不会重新出现。
- MiDuo 的桌面布局保持正常，dock 仍在右侧。
- MiDuo 日志正常：`DuoWorkspace: PAGE_GUARD ready pages=81 bytes=331776 advice=4`，没有 `PAGE_GUARD_FAILED`。
- 模块进程无崩溃记录。

## 为什么需要它

HyperOS 桌面的底栏除了固定应用，还会动态显示最多 2 个最近任务。MiDuo 会把底栏移到右侧，但用户仍希望隐藏这两个动态图标。

HomeTweaks 3.8 的“关闭底栏最近任务应用显示”（`norecents`，功能 18）本身能够修改这个位置，但在本机启用它时 MiDuo 会报：

```
DuoWorkspace: PAGE_GUARD_FAILED; unchanged
DuoWorkspace: Home: layout unconfirmed (CORE_NOT_READY) install_attempted=1 ready=0 previous_mode=0
```

MiDuo 的布局 hook 随之没有安装，桌面布局异常。

DockHide 在 MiDuo 的 PAGE_GUARD 和 hook 完成之后才写入补丁，并且只处理“最近任务数量”的计算，不触碰 MiDuo 的布局 hook。

### 与 HomeTweaks 的关系

- DockHide 是独立实现，不使用 HomeTweaks 的源码。
- 参考点：HomeTweaks 功能 18 的目标函数位置（`libapp.so + 0x943994`）；它把该函数改成提前返回 0。
- 只改 getter 并不够：调用方在结果为 0 时还会回退成 3；MiDuo 的后置 hook 也能覆盖结果。DockHide 额外改写了两个调用方位点，见下文。
- 如果检测到 HomeTweaks 的 16 字节补丁特征仍然存在，DockHide 会放弃写入，避免进一步破坏布局。
- 使用 DockHide 时请关闭 HomeTweaks 的功能 18（建议直接关闭 HomeTweaks 模块）。

## 实现方式（简版）

模块作用域是 `com.miui.home`，通过 libxposed API 102 的 `native_init` 在桌面进程加载 `libdockhide.so`。Java 入口 `ModuleEntry` 只用于满足模块加载，实际工作在原生层完成。

### 1. 定位目标函数

扫描 `/proc/self/maps` 中来自 `com.miui.home` 的 `base.apk` 可执行映射，在 `libapp.so` 里寻找以下 24 字节特征：

```
stp  x29, x30, [x15, #-16]!      ; 0xa9bf79fd
mov  x29, x15                    ; 0xaa0f03fd
sub  x15, x15, #8                ; 0xd10021ef
bl   0x1a0e2ec                   ; 0x94432a53
tbnz w0, #4, ...
mov  x0, #0xa
```

该函数位于 `libapp.so` 偏移 `0x943994`，由 `HotSeatsRecentsProvider._fetchAndProcessRecommendItems` 调用。它的不同分支返回 10、0、3 等值；返回 0 的分支位于 `0x9439c0`。

发现补丁已经存在时，模块会识别两种状态（原始状态、本模块状态），重复启动不会重复写入。

### 2. 三处 4 字节补丁

| # | libapp 偏移 | 原始指令 | 新指令 | 作用 |
|---|---|---|---|---|
| 1 | `0x9439a0` | `BL 0x1a0e2ec` (`0x94432a53`) | `B 0x9439c0` (`0x14000008`) | 跳过计算，让取值函数直接返回 0 |
| 2 | `0x1a1bc54` | `MOV X5, #3` (`0xd2800065`) | `MOV X5, #0` (`0xd2800005`) | 调用方在结果为 0 时原本回退到 3 个最近任务；改为 0 |
| 3 | `0x1a1bc5c` | `LDUR X5, [X29, #-176]` (`0xf85503a5`) | `MOV X5, #0` (`0xd2800005`) | MiDuo 的后置 hook 可以把取值改回非零；这里把最终消费值也置 0 |

第 2 处的背景：`_fetchAndProcessRecommendItems` 在 getter 返回 0 后，还会根据两个条件决定 `x5`，不满足时执行 `MOV X5, #3`。

第 3 处的背景：MiDuo 会在调用点后安装 16 字节 inline hook（`0xa8a3f4` 和 `0x1a1bbb4`）。只把 getter 和回退值改 0 时，图标仍然会出现；把读取 MiDuo 结果的 `LDUR X5` 也改为 0 之后，实测生效。

### 3. 与 MiDuo 的加载顺序

- 如果 `/proc/self/maps` 中没有 `dev.duo.hookprobe`，说明 MiDuo 未加载，模块立即打补丁。
- 如果 MiDuo 已加载，模块每 5ms 检查它是否已经在 `0xa8a3f4` 或 `0x1a1bbb4` 安装 16 字节 hook（`ADRP` + `ADD` + `BR` 结构，第三字为 `0xd61f0220`），最多等 10 秒。
- 看到 MiDuo hook 后立即打补丁；10 秒内没看到则保持原样，避免触发 PAGE_GUARD 冲突。
- 打补丁的时机很重要：更早会与 MiDuo 的 guard/hook 安装竞争，更晚则桌面已经列出最近任务，图标会继续显示到下一次刷新。

### 4. 写入方式

- 目标页用 `mprotect(..., PROT_READ | PROT_WRITE | PROT_EXEC)` 临时变成 RWX。
- 每次只写一个 4 字节对齐的 32 位指令（单条原子写），写完执行 `dc cvau / dsb ish / ic ivau / dsb ish / isb`。
- 之后恢复 `PROT_READ | PROT_EXEC`。
- 关键点：写入过程中保留 EXEC 权限。第一版使用 `PROT_READ | PROT_WRITE` 去掉执行权限，恰好有桌面线程执行该页，导致 `SIGSEGV`（`trying to execute non-executable memory`）。完整复盘在 [docs/LESSONS.md](docs/LESSONS.md)。

### 5. 模块加载

`libdockhide.so` 在 `native_init` 中创建一个分离线程执行上述工作，最多等待 30 秒以找到目标函数。所有写入前都会校验原始指令，指令不匹配时跳过该处，不猜测偏移。

更完整的函数反汇编、调用链、地址表与验证命令见 [docs/IMPLEMENTATION.md](docs/IMPLEMENTATION.md)。

## 权限说明

| 项目 | 权限 |
|---|---|
| 隐藏底栏最近任务 | 需要 LSPosed / Vector 框架，作用域 `com.miui.home`；模块自身不申请 root |
| 保持 MiDuo 布局 | 用户自行安装并启用 MiDuo；DockHide 只读取其 hook 状态 |
| 安装模块 APK | 需要系统允许安装未知来源应用 |
| 调试时使用的临时 root / KernelSU | 仅用于开发验证和日志读取；日常使用不需要 |

LSPosed/Vector 框架通常依赖已经取得 root 的设备。这里只说明模块自身的权限边界。

## 安装

1. 安装 Release 中的 APK，或在本地构建。
2. 打开 LSPosed / Vector → 模块 → 启用 **DockHide (MiDuo Compat)**。
3. 作用域勾选 `com.miui.home`（模块声明了静态作用域）。
4. 关闭 HomeTweaks 模块（至少关闭它的功能 18）。
5. 结束桌面进程，或重启手机，使模块在新进程中加载。
6. 回到桌面，观察底栏右侧的两个最近任务图标。

## 验证与排错

`logcat` 中可以观察到：

```
DockHide: native_init
DockHide: found function 0x........994
DockHide: MiDuo loaded; waiting for its hook
DockHide: MiDuo hook detected; patching immediately
DockHide: patched function 0x........9a0
DockHide: patched caller fallback 0x........c54
DockHide: patched caller result 0x........c5c
```

同时 MiDuo 输出了 `PAGE_GUARD ready pages=81`。

排查顺序：

- 先确认作用域包含 `com.miui.home`，并重启过桌面进程。
- 检查 LSPosed 日志是否加载了 `libdockhide.so`。
- 如果日志出现 `MiDuo hook not seen`，说明 MiDuo 版本或 hook 偏移不匹配；模块会保持原样。
- 如果出现 `unexpected ... instruction`，说明桌面版本可能已更新，当前偏移不适用。
- 先关闭 HomeTweaks 再验证；它的早期补丁会干扰 MiDuo 和本模块的判断。

## 限制

- 偏移来自 `com.miui.home` 8.01.03.308（Android 17）。桌面更新后偏移可能变化；模块在写入前会校验特征，匹配不到时跳过。
- MiDuo 版本限定于 1.5.1 的 hook 结构；MiDuo 更新后有可能需要调整。
- 当前验证覆盖内屏竖屏。另一条 getter 调用路径（起始 `0xa8a3ec`）没有做后续 MiDuo 绕过，外屏、横屏或其他桌面模式下可能仍会显示最近任务。
- 只隐藏底栏的动态“最近任务”槽位；5 个固定应用、最近任务切换界面（多任务列表）保持原样。
- 没有设置界面或开关，启用模块即生效。
- 需要与 HomeTweaks 的功能 18 二选一。

## 构建

依赖：

- JDK 17 及以上（`javac`、`jar`）
- Android SDK：`platforms;android-34`、`build-tools;34.0.0`（`d8`、`apksigner`）
- `aapt`（可解析 Android 34 平台资源；本机测试使用系统自带的 aapt1）
- libxposed API 102.0.0（`io.github.libxposed:api:102.0.0`，AAR）
- 能生成 AArch64 代码的 gcc（如 `aarch64-linux-gnu-gcc`）；这里不需要 Android NDK
- Python 3

```bash
JAVA_HOME=/path/to/jdk ANDROID_HOME=/path/to/android-sdk ./build.sh
# 输出：build/DockHide-MiDuoCompat-v2.0.apk
```

可选环境变量：

```bash
LIBXPOSED_AAR=/path/to/api-102.0.0.aar   # 离线时直接指定依赖
AAPT=/path/to/aapt                       # 指定 aapt
CC=aarch64-linux-gnu-gcc                 # 交叉编译器
KEYSTORE=/path/to/key.keystore           # 自定义签名；默认使用仓库内 debug.keystore
VERSION=2.0                              # 输出文件名版本
```

构建流程不走 Gradle，也不使用 NDK：

1. `javac` 编译 `ModuleEntry.java`，`d8` 生成 `classes.dex`；
2. 用 gcc 编译 `libdockhide.so`。`native/stubs/` 只是链接时占位，运行时符号由 Android 的 bionic `libc.so` 和 `liblog.so` 提供；
3. `aapt` 生成二进制 `AndroidManifest.xml`；
4. Python 把 dex、`META-INF/xposed` 元数据和 16 KiB 对齐的 `lib/arm64-v8a/libdockhide.so` 打进 APK；
5. `apksigner` 使用 `debug.keystore` 签名。

仓库自带的 `debug.keystore` 是公开的测试签名密钥（密码 `android`），用于复现构建；发布版 APK 与 Release 附件由同一密钥签名。

## 目录结构

```
DockHide/
├── README.md
├── LICENSE                       # MIT
├── build.sh                      # 一条命令构建 APK
├── debug.keystore                # 测试签名
├── app/src/main/
│   ├── AndroidManifest.xml
│   ├── java/io/github/yg/dockhide/ModuleEntry.java
│   └── META-INF/xposed/          # libxposed 模块元数据、作用域
├── native/
│   ├── dockhide.c                # 定位函数、等待 MiDuo、三处补丁
│   └── stubs/                    # 链接期 libc/liblog 占位
├── tools/package_apk.py          # APK 打包 + .so 对齐
└── docs/
    ├── IMPLEMENTATION.md         # 完整实现细节与地址表
    └── LESSONS.md                # 踩坑与调试经验
```

## 致谢与归属

- 桌面内部逻辑来自 Xiaomi HyperOS Launcher（`com.miui.home`），相关权利归小米。
- MiDuo 是第三方模块；DockHide 与 MiDuo 官方没有隶属关系。
- HomeTweaks 的功能 18 提供了早期研究参考；DockHide 为独立实现。

## License

MIT，见 [LICENSE](LICENSE)。
