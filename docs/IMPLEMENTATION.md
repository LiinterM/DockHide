# DockHide 实现细节

本文记录 DockHide 2.0 的逆向结论、补丁位置和运行时逻辑。目标版本：

- 设备：Xiaomi 18 Fold（lhasa），Android 17 / HyperOS 4.0.31.0.XPNCNXM
- 桌面：`com.miui.home` 8.01.03.308（versionCode 801030308）
- 桌面 AOT 库：`base.apk!lib/arm64-v8a/libapp.so`
- MiDuo：1.5.1（`dev.duo.hookprobe`）
- LSPosed：2.2.1，libxposed API 102

下面所有偏移都是相对 `libapp.so` 的 **文件/加载偏移**；运行时地址由模块用 `函数运行时地址 + (目标偏移 - 0x943994)` 计算，不受 ASLR 影响。

## 1. 目标函数

`HotSeatsRecentsProvider._fetchAndProcessRecommendItems` 会调用位于 `0x943994` 的取值函数。该函数用 Dart AOT 的寄存器约定，其中 **x15 充当栈指针**（不是 SP）：

```asm
0x943994: stp  x29, x30, [x15, #-16]!
0x943998: mov  x29, x15
0x94399c: sub  x15, x15, #8
0x9439a0: bl   0x1a0e2ec
0x9439a4: tbnz w0, #4, 0x9439b8
0x9439a8: mov  x0, #0xa
0x9439ac: mov  x15, x29
0x9439b0: ldp  x29, x30, [x15], #16
0x9439b4: ret
0x9439b8: bl   0x9cef78
0x9439bc: tbz  w0, #4, 0x9439d0
0x9439c0: mov  x0, #0
0x9439c4: mov  x15, x29
0x9439c8: ldp  x29, x30, [x15], #16
0x9439cc: ret
0x9439d0: bl   0x9ceed4
0x9439d4: tbz  w0, #4, 0x9439e8
0x9439d8: mov  x0, #3
0x9439dc: mov  x15, x29
0x9439e0: ldp  x29, x30, [x15], #16
0x9439e4: ret
...
```

返回值根据设备/环境不同为 10、0、3 等。要隐藏最近任务，最直接的办法是让函数返回 0。

模块没有改写整段 16 字节（HomeTweaks 3.8 的做法是替换 4 条指令为 `mov x0,#0; mov x15,x29; ldp ...; ret`），而是只改写一条指令：

```asm
0x9439a0: 0x94432a53  bl  0x1a0e2ec
          ↓
0x9439a0: 0x14000008  b   0x9439c0     ; PC + 0x20
```

这样函数仍然执行正常的前导指令，然后直接进入“返回 0”的基本块。单条 4 字节指令可以对 CPU 原子可见，不需要在热路径上同时写 4 个字。

函数签名匹配使用 6 个连续字：

```
0xa9bf79fd 0xaa0f03fd 0xd10021ef 0x94432a53 0x372000a0 0xd2800140
```

模块同时识别：

- 原始签名（`0x94432a53`）；
- HomeTweaks 的补丁签名（`0xd2800000 0xaa1d03ef 0xa8c179fd 0xd65f03c0`）；
- 本模块已打过函数补丁的状态（`0x14000008`）。

如果发现 HomeTweaks 的补丁仍然存在，`apply_patch()` 会直接结束，调用方保持原样。

## 2. 调用方与计数逻辑

主调用点在 `0x1a1bbb0`（属于 `HotSeatsRecentsProvider._fetchAndProcessRecommendItems`）：

```asm
0x1a1bbac: add  x0, x22, #0x30
0x1a1bbb0: bl   0x943994
0x1a1bbb4: stur x0, [x29, #-176]      ; 被 MiDuo inline hook 覆盖的起始地址
0x1a1bbb8: cbnz x0, 0x1a1bc5c
0x1a1bbbc: ldr  x1, [x26, #120]
...
```

当 getter 返回 0 时，代码继续做字段检查，随后有两个设置 `x5` 的入口：

```asm
0x1a1bc00: ...  ; 一些对象/字段检查
0x1a1bc50: tbnz w1, #4, 0x1a1bc5c
0x1a1bc54: mov  x5, #3              ; 回退值：显示 3 个最近任务
0x1a1bc58: b    0x1a1bc60
0x1a1bc5c: ldur x5, [x29, #-176]    ; 读取 getter 的结果（MiDuo 可能已改写）
0x1a1bc60: ...
0x1a1bc78: bl   0x9415b4            ; x5 作为参数传入
```

因此：

- 只改 getter（补丁 1）时，返回 0 后会走 `0x1a1bc54` 的回退值 3，图标仍然出现。
- 把 `0x1a1bc54` 的 `mov x5,#3` 改成 0（补丁 2）后，部分情况下仍然会走 `0x1a1bc5c`。MiDuo 会在 `0x1a1bbb4` 安装 inline hook，其后置处理可以改写 getter 的结果，使 `ldur x5,[x29,#-176]` 读回非零。
- 把 `0x1a1bc5c` 的 `ldur x5,[x29,#-176]` 改成 `mov x5,#0`（补丁 3）后，两条路径最终都用 0 作为最近任务数量。

`x5` 随后被传给 `0x9415b4` 并用于构造最近任务项；本模块只保证传入的数量为 0。

### 第二条 getter 调用路径

`libapp.so` 里还有另一条调用 `0x943994` 的路径，调用点在 `0xa8a3ec`，同样有 MiDuo hook（`0xa8a3f4`）。本模块会修改 getter 本身，但只在主调用路径上补充了第 2、3 处绕过。外屏、横屏或其他模式是否走另一条路径，尚未验证；在这些模式上可能仍会显示最近任务。

## 3. MiDuo 的 hook 结构

MiDuo 在 `0xa8a3f4` 和 `0x1a1bbb4` 安装 16 字节 inline hook，格式为：

```
adrp x17, <target page>
add  x17, x17, <target offset>
br   x17
nop
```

模块用以下特征判断 hook 是否已安装：

```c
((w0 & 0x9f000000U) == 0x90000000U) && (w2 == 0xd61f0220U)
```

MiDuo 的 `PAGE_GUARD` 在启动早期运行（成功时日志为 `PAGE_GUARD ready pages=81 bytes=331776 advice=4`）。在它之前写补丁会与 guard/hook 安装竞争，表现为 `PAGE_GUARD_FAILED` 和布局 hook 缺失。在本机，HomeTweaks 启用时就会触发这个问题，尽管 `0x943000` 页面本身没有出现在 MiDuo 的 guard 页列表中；这说明问题与加载时序/其他页竞争有关。DockHide 的做法是：

1. 先找到目标函数；
2. 如果检测到 MiDuo 库存在，等待其 hook 结构出现（5ms 轮询，最长 10 秒）；
3. 看到 hook 后立即打三处补丁；
4. 没有看到 hook 时保持原样，输出 `MiDuo hook not seen; refusing to patch`。

注意：打补丁的时机也影响图标是否出现。若等得太久，桌面已经列出了最近任务；即使之后 getter 返回 0，已有图标也可能缓存到下一次刷新。5ms 轮询用于卡在 guard 完成之后、首次构建 dock 列表之前的窗口。

## 4. 运行时流程

`native_init` 被 LSPosed 调用后启动一个分离线程：

```
find_function()                      // 最多 30 秒，每 125ms 扫一次 /proc/self/maps
  ├─ 没有 dev.duo.hookprobe          → 立即 apply_patch()
  └─ 有 MiDuo
       ├─ 轮询 MiDuo hook（0xa8a3f4 或 0x1a1bbb4）
       ├─ 出现                          → 立即 apply_patch()
       └─ 10 秒超时                     → 记录日志，保持原样
```

`find_function()` 只扫描来自 `com.miui.home` 的 `base.apk` 且可执行的映射；它在每个 4 字节对齐地址检查 6 字签名。这比按固定基址计算更可靠，能适应 ASLR 和映射切分。

`apply_patch()` 的顺序：

1. 检查/写入函数补丁（偏移 `0x9439a0`）；
2. 检查/写入调用方回退值（`0x1a1bc54`）；
3. 检查/写入调用方结果读取（`0x1a1bc5c`）。

每一处都先读原值，与预期指令比较，不匹配就跳过；不会把未知字节当成目标。

## 5. 写入安全

`write_word_rwx()` 的实现要点：

```c
long ps = sysconf(39);                 // _SC_PAGESIZE（Android 上为 39）
uintptr_t page = target & ~(ps - 1);
mprotect(page, ps, PROT_READ | PROT_WRITE | PROT_EXEC);
*(volatile uint32_t *)target = value;  // 4 字节对齐，单条原子写
dc cvau / dsb ish / ic ivau / dsb ish / isb;
mprotect(page, ps, PROT_READ | PROT_EXEC);
```

关键点：

- **保留 EXEC**。写入时使用 RWX，恢复时使用 RX。
- 每次只写一个 32 位字，位置保证 4 字节对齐。
- 指令缓存维护使用 `dc cvau`（数据缓存清理到 PoU）、`dsb ish`、`ic ivau`（指令缓存失效）、`dsb ish`、`isb`。
- 写入后立即回读校验。

### 为什么不是一次性写 16 字节

HomeTweaks 的原始补丁一次写 16 字节。对于热路径函数，非对齐的连续指令写可能被其他 CPU 核心看到中间状态。即使每一处都 4 字节对齐，把 4 条指令拆成 4 次存储时，仍在执行函数的线程可能看到新旧混合的指令流。DockHide 的第一版用 16 字节覆盖，随后用 RW（而不是 RWX）短时去掉了执行权限，最终触发了崩溃：

```
Fatal signal 11 (SIGSEGV), code 2 (SEGV_ACCERR)
Cause: trying to execute non-executable memory
#00 pc 0x994  .../base.apk (offset 0x2477000)
#01 pc 0x1a1bbb0 ... HotSeatsRecentsProvider._fetchAndProcessRecommendItems+532
```

崩溃地址 `0x943994` 正是目标函数入口；调用方线程在页被改为 RW 的窗口内执行了该页。修复方式是保留 EXEC（RWX）并用单条指令补丁。详细复盘见 [LESSONS.md](LESSONS.md)。

## 6. 模块与加载

- 包名：`io.github.yg.dockhide`
- 显示名：`DockHide (MiDuo Compat)`
- 作用域：`com.miui.home`
- libxposed API：`minApiVersion=102`、`targetApiVersion=102`、`staticScope=true`
- `java_init.list`：`io.github.yg.dockhide.ModuleEntry`（空类，只满足加载）
- `native_init.list`：`libdockhide.so`

`libdockhide.so` 没有使用 Android NDK 构建。为了在没有 NDK 的环境里生成可被 Android 加载的 AArch64 共享库，构建时链接了 `native/stubs/` 中的占位 `libc.so` 和 `liblog.so`，使最终 ELF 的 `DT_NEEDED` 为 `libc.so`、`liblog.so`。运行时，这两个名字由桌面进程里的 bionic libc 和 liblog 提供真实实现。

ELF 的加载段按 4 KiB 页对齐（`-Wl,-z,max-page-size=4096`）；APK 中 `.so` 条目以不压缩方式存放，ZIP 数据起点对齐到 16 KiB。

## 7. 验证方法

- 进程映射：`grep -c 'dockhide' /proc/<pid>/maps`（桌面进程内应出现库映射）。
- 目标内存：
  - 函数补丁处应读到 `0x14000008`；
  - `0x1a1bc54`、`0x1a1bc5c` 应读到 `0xd2800005`。
- 日志：`DockHide: patched function`、`patched caller fallback`、`patched caller result`。
- MiDuo：`DuoWorkspace: PAGE_GUARD ready pages=81`。
- 视觉：底栏仅 5 个固定应用；打开设置再返回桌面后仍为 5 个。
- 稳定性：桌面进程 PID 保持不变，`logcat -b crash` 没有 `com.miui.home` 的 SIGSEGV 记录。

本机验收时模块日志示例：

```
DockHide: native_init
DuoWorkspace: PAGE_GUARD ready pages=81 bytes=331776 advice=4
DockHide: found function 0x77e4574994
DockHide: MiDuo loaded; waiting for its hook
DockHide: MiDuo hook detected; patching immediately
DockHide: patched function 0x77e45749a0
DockHide: patched caller fallback 0x77e564cc54
DockHide: patched caller result 0x77e564cc5c
```

## 8. 失败行为与兼容边界

- 桌面版本或 MiDuo 版本不匹配时，函数签名或 hook 标记不会出现，模块跳过写入。
- 写入每个地址前都会校验原指令；如果已经被其他模块改过，跳过该处。
- 没有 GUI、没有配置文件、没有持久化状态；启用即生效。
- 桌面 APK、MiDuo 安装包和 LSPosed 配置都保持原样。
- 验证范围仅限内屏竖屏 + 当前 MiDuo；其他形态和版本需要重新验证。
