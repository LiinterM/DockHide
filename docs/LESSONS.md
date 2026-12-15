# 我这次调试记下来的经验

我把自己从“能改但会崩”调到“和 MiDuo 同时开也稳定”的过程记在这里，方便下次做类似模块时直接照着检查。

## 开始的状态

- 目标：隐藏 HyperOS 底栏里动态显示的两个最近任务图标。
- 机器上同时有 MiDuo（把 dock 移到右侧）和 HomeTweaks（功能 18：关闭底栏最近任务）。
- HomeTweaks 单独能改到目标函数（`libapp.so + 0x943994`），但它提前写补丁，MiDuo 接着就报：

  ```
  DuoWorkspace: PAGE_GUARD_FAILED; unchanged
  DuoWorkspace: Home: layout unconfirmed (CORE_NOT_READY) install_attempted=1 ready=0 previous_mode=0
  ```

  MiDuo 的布局 hook 跟着不安装，桌面布局异常。所以我想做一份按正确时序写入、只处理“最近任务数量”的版本。

## 第一版：16 字节早返回 + mprotect(RW)

我最早是在 MiDuo hook 出现后，把目标函数开头 16 字节替换成提前返回 0 的指令序列。写入流程是：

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

**原因**：那一页在微秒级窗口里变成不可执行了，刚好另一个桌面线程从 `0x1a1bbb0` 调用这个函数，取指时命中 `0x943994`，直接 SIGSEGV。桌面随后进入崩溃循环。

**修复**：

- 写入时用 `mprotect(PROT_READ | PROT_WRITE | PROT_EXEC)`，保留 X；
- 写完恢复 RX；
- 写入前后做指令缓存维护。

我对照 HomeTweaks 的汇编看到，它的 mprotect 是 `original_prot | READ | WRITE`，RX 页会变成 RWX；我那版漏掉了保留 EXEC。

## 第二版：单指令补丁，但图标还在

用 RWX 后不崩了，但最近任务图标还是显示。我继续查：

1. 函数 `0x943994` 返回 0 的分支在 `0x9439c0`。
2. 把 `0x9439a0` 的 `BL` 改成 `B 0x9439c0`，就能得到返回 0 的效果，而且只写一个 32 位字，不用同时写 4 个字。
3. 但调用方在 getter 返回 0 后还会检查条件，条件不满足时会执行：

   ```asm
   0x1a1bc54: mov x5, #3       ; 最近任务数量回退成 3
   ```

   所以我又加了第二个补丁：`0x1a1bc54` → `mov x5, #0`。

## 第三版：MiDuo 的 hook 覆盖了结果

加了第二个补丁后图标还是出现。我发现 MiDuo 有两个 hook：

- `0xa8a3f4`
- `0x1a1bbb4`

其中 `0x1a1bbb4` 就在 getter 调用之后，会替换原来的存储/分支指令。即使 getter 返回 0，MiDuo 的后置处理也可能把最终计数改回非零。

调用方最终在 `0x1a1bc5c` 读取取数结果：

```asm
0x1a1bc5c: ldur x5, [x29, #-176]
```

我把它改成 `mov x5, #0`（第三个补丁），两条路径就都得到 0 了。**这时在 MiDuo 开着的情况下，底栏只剩 5 个固定图标；打开别的 App 再回来也不会重新出现。**

顺序很重要：只改 getter → 被回退值覆盖；加了回退值 → 被 MiDuo hook 覆盖；三处都改才生效。

## 时序和对照

- MiDuo 没加载时：`maps_contain("dev.duo.hookprobe") == false`，我立即打补丁；实测没 MiDuo 时只靠 getter + 回退补丁，图标就不出现。
- MiDuo 已加载时：要等它的 16 字节 hook 出现后再写。我直接改 LSPosed 数据库后，桌面进程还在用旧配置，直到软重启才真正切换，所以对照必须以软重启为准。
- 写早了会和 MiDuo guard/hook 安装竞争；写晚了首次最近任务列表已经生成。我用 5ms 轮询，卡在 hook 刚出现后写入，本机稳定。
- 每次写入前我都校验原始指令，不匹配就跳过；MiDuo 的 hook 标记也只用固定特征确认。

## 我验证时踩过的坑

1. **日志缓冲区会覆盖模块日志**。有一次重启后 `logcat` 里完全没有 `DockHide` 记录；把缓冲区调到 16 MiB 后才稳定看到。后来我不只依赖日志，还回读内存。
2. **手工算错地址会得出错误结论**。一次我读 `0x77e7656bb4`，看到普通代码，差点以为 MiDuo hook 没装；实际地址是 `0x77e765ebb4`（差 0x8000）。之后我都用脚本算地址，并跟模块日志对。
3. **有一次运行里函数补丁不见了，但调用方补丁还在**。这个现象我后来没复现，可能和 MiDuo 初始化期间的页竞争有关；最终版本加了第 3 处补丁，降低了对函数补丁的单一依赖。
4. **判断是否生效要看最终效果**：只看到 `patched` 日志不算数，我还会：
   - 回读目标内存指令；
   - 数底栏实际图标；
   - 看 MiDuo 的 `PAGE_GUARD ready`；
   - 看桌面进程有没有崩溃记录。
5. **所有补丁必须保留 EXEC 写入**。这是这次最严重的坑，`mprotect` 只有 RW 的中间状态一定不要再出现。

## 下次我会先检查这些

- 在 `/proc/self/maps` 里按包名和映射权限找目标库，用函数特征扫描，不硬编码运行时基址。
- 写之前校验原始指令；兼容已知的其他模块补丁状态，避免叠加破坏。
- 优先做单条 4 字节跳转/指令替换，避免一次写 16 字节。
- `mprotect` 时始终保留 EXEC；写完恢复 RX 并做指令缓存维护。
- 目标进程里有其他模块会安装 guard/hook 时，先确认它的 hook 标记已经出现再写。
- 理清“取值 → 回退 → 后置 hook → 最终消费”的完整链路，只改一个点往往不够。
- 验证要包含：内存回读、日志、界面表现、进程稳定性，以及至少一次“切 App 再返回”的刷新测试。
- 提供安全失败路径：签名不匹配、hook 没出现时跳过写入；禁用或卸载模块就能恢复。

## 我这次发布 GitHub 的过程

- 细粒度 token 可能没有“新建仓库”的权限；创建全新个人仓库时，我用了带 `repo` 权限的 classic token。
- 我没有把 token 写进远程 URL、`.git/config` 或仓库文件。用的临时 `GIT_ASKPASS` 脚本，完成后删掉了。
- 创建仓库、设置描述、推送代码、创建 Release、上传附件，我都逐项核对返回状态，最后又检查了一遍结果。
- Release 说明和 README 同步更新，写清楚：适用版本、权限边界、实现要点、已验证范围和已知限制。
- 曾经出现在聊天记录里的 token，发布完成后记得去 GitHub 撤销。
