# DockHide — 隐藏 HyperOS 底栏最近任务（MiDuo 兼容）

**我做的 LSPosed / Vector 原生模块 · libxposed API 102 · 包名 `io.github.yg.dockhide`**

我在 Xiaomi 18 Fold 上做了这个模块，用来隐藏 HyperOS 桌面底栏里动态显示的两个“最近任务”图标，只留下固定的 5 个应用。MiDuo 保持启用，dock 仍然在右侧。

**仓库**：https://github.com/LiinterM/DockHide ｜ **发布**：https://github.com/LiinterM/DockHide/releases

> **我验证过的环境**
> - Xiaomi 18 Fold（lhasa），Android 17 / HyperOS 4.0.31.0.XPNCNXM
> - `com.miui.home` 8.01.03.308（versionCode 801030308）
> - MiDuo 1.5.1（`dev.duo.hookprobe`）
> - LSPosed 2.2.1（API 102）
> - DockHide 2.0（versionCode 7）
>
> 我验证的范围是内屏竖屏。外屏、横屏和其他桌面版本我还没单独测过，详见下面“限制”。

## 效果

- 底栏只剩 5 个固定应用：电话、微信、Chrome、哔哩哔哩、Spotify。
- 我打开别的 App 再回到桌面，两个最近任务图标也没有再出现。
- MiDuo 的布局正常，dock 还在右侧。
- MiDuo 日志是 `DuoWorkspace: PAGE_GUARD ready pages=81 bytes=331776 advice=4`，没有 `PAGE_GUARD_FAILED`。
- 桌面进程没有崩溃记录。

## 我为什么做这个

HyperOS 桌面的底栏除了固定应用，还会动态显示最多 2 个最近任务。MiDuo 会把底栏移到右侧，但我还是想把这两个动态图标关掉。

HomeTweaks 3.8 的“关闭底栏最近任务应用显示”（`norecents`，功能 18）确实能改到这个位置，但我在本机开着 MiDuo 启用它时，MiDuo 会报：

```
DuoWorkspace: PAGE_GUARD_FAILED; unchanged
DuoWorkspace: Home: layout unconfirmed (CORE_NOT_READY) install_attempted=1 ready=0 previous_mode=0
```

MiDuo 的布局 hook 跟着没有安装，桌面布局就异常了。

所以我做了 DockHide：等 MiDuo 的 PAGE_GUARD 和 hook 都完成之后，再写补丁，只处理“最近任务数量”的计算，不动 MiDuo 的布局 hook。

### 我和 HomeTweaks 的关系

- 这是我独立写的实现，没有使用 HomeTweaks 的源码。
- 我参考了它功能 18 的目标函数位置（`libapp.so + 0x943994`）；它是把那个函数改成提前返回 0。
- 只改 getter 不够：调用方在结果为 0 时还会回退成 3；MiDuo 的后置 hook 也能覆盖结果。我额外改了两个调用方位点，见下文。
- 如果检测到 HomeTweaks 的 16 字节补丁还在，我的模块会放弃写入，避免把布局弄得更糟。
- 用我的模块时，请关闭 HomeTweaks 的功能 18；最好直接把 HomeTweaks 模块关掉。

## 我是怎么实现的

我的模块作用域是 `com.miui.home`，通过 libxposed API 102 的 `native_init` 在桌面进程加载 `libdockhide.so`。Java 入口 `ModuleEntry` 只用来满足模块加载，真正的逻辑在原生层。

### 定位目标函数

我扫描 `/proc/self/maps` 里来自 `com.miui.home` 的 `base.apk` 可执行映射，在 `libapp.so` 里找下面 24 个字节的特征：

```
stp  x29, x30, [x15, #-16]!      ; 0xa9bf79fd
mov  x29, x15                    ; 0xaa0f03fd
sub  x15, x15, #8                ; 0xd10021ef
bl   0x1a0e2ec                   ; 0x94432a53
tbnz w0, #4, ...
mov  x0, #0xa
```

这个函数在 `libapp.so` 偏移 `0x943994`，由 `HotSeatsRecentsProvider._fetchAndProcessRecommendItems` 调用。它的不同分支返回 10、0、3 等值，返回 0 的分支在 `0x9439c0`。

如果补丁已经存在，我识别原始状态和本模块状态两种签名，所以重复启动不会重复写入。

### 三处 4 字节补丁

| # | libapp 偏移 | 原始指令 | 新指令 | 作用 |
|---|---|---|---|---|
| 1 | `0x9439a0` | `BL 0x1a0e2ec` (`0x94432a53`) | `B 0x9439c0` (`0x14000008`) | 让取值函数直接返回 0 |
| 2 | `0x1a1bc54` | `MOV X5, #3` (`0xd2800065`) | `MOV X5, #0` (`0xd2800005`) | 调用方在结果为 0 时原本回退到 3 个最近任务；我改成 0 |
| 3 | `0x1a1bc5c` | `LDUR X5, [X29, #-176]` (`0xf85503a5`) | `MOV X5, #0` (`0xd2800005`) | MiDuo 的后置 hook 能把取值改回非零；我把最终消费值也置 0 |

第 2 处的原因：`_fetchAndProcessRecommendItems` 在 getter 返回 0 后还会判断两个条件，条件不满足时执行 `MOV X5, #3`。

第 3 处的原因：MiDuo 会在调用点后面装 16 字节 inline hook（`0xa8a3f4` 和 `0x1a1bbb4`）。我一开始只改了 getter 和回退值，图标还是会出现；把读取 MiDuo 结果的 `LDUR X5` 也改成 0 之后，才实测生效。

### 和 MiDuo 的加载顺序

- 如果 `/proc/self/maps` 里没有 `dev.duo.hookprobe`，说明 MiDuo 没加载，我立即打补丁。
- 如果 MiDuo 已加载，我每 5ms 检查它是否已经在 `0xa8a3f4` 或 `0x1a1bbb4` 装好 16 字节 hook（`ADRP` + `ADD` + `BR`，第三字是 `0xd61f0220`），最多等 10 秒。
- 看到 MiDuo hook 后我立即写补丁；10 秒内没看到就保持原样，避免触发 PAGE_GUARD 冲突。
- 这个时机很关键：写早了会和 MiDuo 的 guard/hook 安装竞争，写晚了桌面已经把最近任务列出来了，图标会留到下一次刷新。

### 我是怎么写入内存的

- 目标页用 `mprotect(..., PROT_READ | PROT_WRITE | PROT_EXEC)` 临时变成 RWX。
- 每次只写一个 4 字节对齐的 32 位指令，写完执行 `dc cvau / dsb ish / ic ivau / dsb ish / isb`。
- 之后恢复 `PROT_READ | PROT_EXEC`。
- 重点：写入时保留 EXEC。我第一版用 `PROT_READ | PROT_WRITE` 去掉了执行权限，刚好有桌面线程执行那一页，直接触发了 `SIGSEGV`（`trying to execute non-executable memory`）。完整复盘我写在 [docs/LESSONS.md](docs/LESSONS.md)。

### 模块加载

`libdockhide.so` 在 `native_init` 里创建一个分离线程，最多等 30 秒找到目标函数。每处写入前我会校验原始指令，指令对不上就跳过，不乱猜偏移。

更完整的函数反汇编、调用链、地址表和验证命令，我写在 [docs/IMPLEMENTATION.md](docs/IMPLEMENTATION.md)。

## 权限说明

| 项目 | 权限 |
|---|---|
| 隐藏底栏最近任务 | 需要 LSPosed / Vector 框架，作用域 `com.miui.home`；我的模块本身不申请 root |
| 保持 MiDuo 布局 | 你自己安装并启用 MiDuo；我的模块只读取它的 hook 状态 |
| 安装模块 APK | 需要系统允许安装未知来源应用 |
| 调试时用的临时 root / KernelSU | 只用于开发验证和日志读取；日常使用不需要 |

LSPosed/Vector 框架通常依赖已经取得 root 的设备。这里我只说明模块自身的权限边界。

## 安装

1. 安装 Release 里的 APK，或者自己构建。
2. 打开 LSPosed / Vector → 模块 → 启用 **DockHide (MiDuo Compat)**。
3. 作用域勾选 `com.miui.home`（我的模块声明了静态作用域）。
4. 关闭 HomeTweaks 模块（至少关掉功能 18）。
5. 结束桌面进程，或者重启手机，让模块在新进程里加载。
6. 回到桌面，看底栏右侧的两个最近任务图标还在不在。

## 我怎么验证 / 排查

`logcat` 里能看到：

```
DockHide: native_init
DockHide: found function 0x........994
DockHide: MiDuo loaded; waiting for its hook
DockHide: MiDuo hook detected; patching immediately
DockHide: patched function 0x........9a0
DockHide: patched caller fallback 0x........c54
DockHide: patched caller result 0x........c5c
```

MiDuo 那边会输出 `PAGE_GUARD ready pages=81`。

排查顺序：

- 先确认作用域包含 `com.miui.home`，并且重启过桌面进程。
- 看 LSPosed 日志里有没有加载 `libdockhide.so`。
- 如果日志出现 `MiDuo hook not seen`，说明 MiDuo 版本或 hook 偏移不匹配；我的模块会保持原样。
- 如果出现 `unexpected ... instruction`，说明桌面版本可能更新了，当前偏移不适用。
- 先关掉 HomeTweaks 再验证；它的早期补丁会干扰 MiDuo，也会影响我模块的判断。

## 限制

- 偏移来自 `com.miui.home` 8.01.03.308（Android 17）。桌面更新后偏移可能变化；我写入前会校验特征，匹配不到就跳过。
- MiDuo 版本限定在 1.5.1 的 hook 结构；MiDuo 更新后可能还要调整。
- 我只验证了内屏竖屏。另一条 getter 调用路径（起始 `0xa8a3ec`）我还没做后续的 MiDuo 绕过，所以外屏、横屏或其他桌面模式下可能还会显示最近任务。
- 我只隐藏底栏里动态的“最近任务”槽位；5 个固定应用和最近任务切换界面（多任务列表）保持原样。
- 没有设置界面和开关，启用模块就生效。
- 需要和 HomeTweaks 的功能 18 二选一。

## 构建

依赖：

- JDK 17 及以上（`javac`、`jar`）
- Android SDK：`platforms;android-34`、`build-tools;34.0.0`（`d8`、`apksigner`）
- `aapt`（能解析 Android 34 平台资源；我用的是系统自带的 aapt1）
- libxposed API 102.0.0（`io.github.libxposed:api:102.0.0`，AAR）
- 能生成 AArch64 代码的 gcc（例如 `aarch64-linux-gnu-gcc`）；这里不需要 Android NDK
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
KEYSTORE=/path/to/key.keystore           # 自定义签名；默认使用仓库内的 debug.keystore
VERSION=2.0                              # 输出文件名版本
```

我的构建流程不用 Gradle，也不用 NDK：

1. `javac` 编译 `ModuleEntry.java`，`d8` 生成 `classes.dex`；
2. 用 gcc 编译 `libdockhide.so`；`native/stubs/` 只是链接时占位，运行时的符号来自 Android 的 bionic `libc.so` 和 `liblog.so`；
3. `aapt` 生成二进制 `AndroidManifest.xml`；
4. Python 把 dex、`META-INF/xposed` 元数据和 16 KiB 对齐的 `lib/arm64-v8a/libdockhide.so` 打进 APK；
5. `apksigner` 用 `debug.keystore` 签名。

仓库里的 `debug.keystore` 是公开的测试签名密钥（密码 `android`），用来复现构建；发布版 APK 和 Release 附件都是用同一把密钥签的。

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
    └── LESSONS.md                # 我这次调试的踩坑记录
```

## 致谢与归属

- 桌面内部逻辑来自 Xiaomi HyperOS Launcher（`com.miui.home`），相关权利归小米。
- MiDuo 是第三方模块；我和 MiDuo 官方没有隶属关系。
- HomeTweaks 的功能 18 给了我早期研究参考；DockHide 是我独立实现的。

## License

MIT，见 [LICENSE](LICENSE)。
