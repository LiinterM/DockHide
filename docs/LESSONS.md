# 调试经验记录

这份文档记录 DockHide 从“能改但会崩”到“与 MiDuo 同开可用”的过程，以及下一次做类似模块时可以复用的检查清单。

## 初始问题

- 目标：隐藏 HyperOS 底栏里动态显示的两个最近任务图标。
- 环境里同时有 MiDuo（把 dock 移到右侧）和 HomeTweaks（功能 18：关闭底栏最近任务）。
- HomeTweaks 单独使用时可以改到目标函数（`libapp.so + 0x943994`），但它提前写入补丁，MiDuo 随即报：

  ```
  DuoWorkspace: PAGE_GUARD_FAILED; unchanged
  DuoWorkspace: Home: layout unconfirmed (CORE_NOT_READY) install_attempted=1 ready=0 previous_mode=0
  ```

  结果是 MiDuo 的布局 hook 不再安装，桌面布局异常。因此需要做一份按正确时序写入、且只处理“最近任务数量”的版本。

## 第一版：16 字节早返回 + mprotect(RW)

最初的实现等 MiDuo hook 出现后，把目标函数开头 16 字节替换成提前返回 0 的指令序列。补丁写入流程是：

```
mprotect(page, PROT_READ | PROT_WRITE)    // 去掉 X
写 16 字节
mprotect(page, PROT_READ | PROT_EXEC)
```

实际崩溃记录：

```
Fatal signal 11 (SIGSEGV), code 2 (SEGV_ACCERR)
Cause: trying to execute non-executable memory
#00 pc 0x994  .../base.apk (offset 0x2477000)
#01 pc 0x1a1bbb0 ... HotSeatsRecentsProvider._fetchAndProcessRecommendItems+532
```

**原因**：目标页在微秒级窗口内变成不可执行；恰好另一个桌面线程从 `0x1a1bbb0` 调用该函数，取指时命中 `0x943994`，直接触发 SIGSEGV。桌面随后进入崩溃循环。

**修复**：

- 写入时 `mprotect(PROT_READ | PROT_WRITE | PROT_EXEC)`，保留 X；
- 写完恢复 RX；
- 写入前后做指令缓存维护。

对照 HomeTweaks 的汇编可以看到，它的 mprotect 使用 `original_prot | READ | WRITE`，RX 页会变成 RWX；这是同一个经验。第一版漏掉了保留 EXEC。

## 第二版：单指令补丁，但仍然显示图标

用 RWX 后崩溃停止，但最近任务图标仍在。继续分析：

1. 函数 `0x943994` 返回 0 的分支在 `0x9439c0`。
2. 把 `0x9439a0` 的第一条 `BL` 改成 `B 0x9439c0`，就得到返回 0 的效果，而且只需写一个 32 位字，避免了多字撕裂。
3. 但调用方在 getter 返回 0 后会检查若干条件，条件不满足时执行：

   ```asm
   0x1a1bc54: mov x5, #3       ; 最近任务数量回退成 3
   ```

   于是增加第二个补丁：`0x1a1bc54` → `mov x5, #0`。

## 第三版：MiDuo 的 hook 覆盖了结果

加上第二个补丁后图标仍然出现。此时 MiDuo 的 hook 有两个：

- `0xa8a3f4`
- `0x1a1bbb4`

其中 `0x1a1bbb4` 就在 getter 调用之后，会替换原来的存储/分支指令。即使 getter 返回 0，MiDuo 的后置处理也可能让最终计数变成非零。

调用方最终在 `0x1a1bc5c` 读取取数结果：

```asm
0x1a1bc5c: ldur x5, [x29, #-176]
```

把它改成 `mov x5, #0`（第三个补丁）后，两条路径都得到 0。**至此，在 MiDuo 开启的情况下底栏只剩 5 个固定图标，打开其他 App 后再返回也不会重新出现。**

这个顺序很关键：只改 getter → 被回退值覆盖；加上回退值 → 被 MiDuo hook 覆盖；三处都改 → 生效。

## 时序和验证对照

- MiDuo 未加载时：`maps_contain("dev.duo.hookprobe") == false`，模块立即打补丁；实测没有 MiDuo 时只需 getter + 回退补丁，图标就不出现。
- MiDuo 已加载时：必须等它的 16 字节 hook 出现后再写。直接改 LSPosed 数据库后，桌面进程仍在使用旧配置，直到软重启才真正切换，所以对照实验要以软重启为准。
- 打补丁过早会与 MiDuo guard/hook 安装竞争；过晚则首次最近任务列表已经生成。5ms 轮询卡在 hook 刚出现后写入，本机稳定。
- 每次写入前校验原始指令，不匹配就跳过；MiDuo 的 hook 标记也只用固定特征确认，不靠猜测。

## 验证时踩过的坑

1. **日志缓冲区会覆盖模块日志**。一次重启后 `logcat` 里完全没有 `DockHide` 记录；把缓冲区调到 16 MiB 后日志稳定可见。最终结论同时依赖内存回读，不只依赖日志。
2. **手工算错地址会得出错误结论**。一次读取 `0x77e7656bb4`，看到的是普通代码，差点以为 MiDuo hook 没有安装；实际地址应为 `0x77e765ebb4`（差 0x8000）。之后所有地址都由脚本计算，并对照模块日志。
3. **有一次运行里函数补丁消失了，但调用方补丁还在**。这一现象没有完全复现，可能和 MiDuo 初始化期间的页竞争有关；最终版本增加了第 3 处补丁，降低了对函数补丁的单一依赖。发布前做了多轮重启验证。
4. **判断是否生效要看最终效果**：仅看到 `patched` 日志不够，还要：
   - 回读目标内存指令；
   - 检查底栏实际图标数量；
   - 检查 MiDuo 的 `PAGE_GUARD ready`；
   - 检查桌面进程有没有崩溃记录。
5. **所有补丁必须保留 EXEC 写入**。这是本次最严重的坑；不要出现 `mprotect` 只有 RW 的中间状态。

## 可复用的检查清单

如果要对 Launcher 热路径做类似的原生补丁：

- [ ] 在 `/proc/self/maps` 里按包名+映射权限定位目标库，使用函数特征扫描，不硬编码运行时基址。
- [ ] 写之前校验原始指令；兼容已知的其他模块补丁状态，避免叠加破坏。
- [ ] 优先做单条 4 字节跳转/指令替换，避免一次写 16 字节。
- [ ] `mprotect` 时始终保留 EXEC；写完恢复 RX 并做指令缓存维护。
- [ ] 如果目标进程里有其他会安装 guard/hook 的模块，先确认其 hook 标记已出现再写。
- [ ] 理清“取值→回退→后置 hook→最终消费”的完整链路，只改一个点往往不够。
- [ ] 验证必须包含：内存回读、日志、UI 表现、目标进程稳定性，以及至少一次“切换 App 再返回”的刷新测试。
- [ ] 提供安全失败路径：签名不匹配、hook 未出现时跳过写入；卸载或禁用模块就能恢复。

## GitHub 发布经验

- 细粒度 token 的适用范围可能不包含“新建仓库”；创建一个全新的个人仓库时，使用带 `repo` 权限的 classic token 最省事。
- 不要把 token 写进远程 URL、`.git/config` 或仓库文件。使用临时 `GIT_ASKPASS` 脚本，完成后删除。
- 仓库创建、描述设置、推送、创建 Release、上传附件依次核对 HTTP 状态；上传完成后 GET 一次仓库和 Release 做确认。
- Release 说明与 README 要同步，尤其要写明：适用版本、权限边界、实现要点、已验证范围和已知限制。
- 曾出现在聊天记录中的 token 应当在发布完成后撤销。
