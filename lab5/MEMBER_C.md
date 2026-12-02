# Lab5 成员 C：模块三交付说明

范围依据：实验手册的功能模块三，以及分工截图中“普通 fork、地址空间复制；进阶 COW 的 fork 侧共享建立”。未替换成员 B 的报告，也未提交或推送仓库。

## 实现

| 文件/函数 | 结果 |
| --- | --- |
| `code/kern/process/proc.c`：`copy_mm` | 内核线程保留内核地址空间；`CLONE_VM` 增加共享 mm 的引用；用户 fork 创建独立 mm 和页表，通过 COW 延迟复制数据页。 |
| 同文件：`do_fork`、`copy_thread` | 传播复制错误；子进程 a0=0，父进程返回 PID；保留用户 sp；在已有临界区发布完整 PCB 和亲属关系。 |
| `code/kern/mm/vmm.c`：`dup_mmap` | 复制 VMA 区间、权限和页面，保留未映射空洞及栈保护页。 |
| `code/kern/mm/pmm.c`：`copy_range` | 普通路径深拷贝整页；保留页权限；从 COW 页深拷贝后恢复私有可写语义。 |
| `dup_mmap_cow` / `copy_range(..., true)` | 父子共享物理页并计数；可写页去 W、加 `PTE_COW=0x100`；真正只读页不加 COW；重复 fork 保留标记；刷新父地址的 TLB。 |

## COW 写缺页与内核写入

用户 `fork()` 默认走 `dup_mmap_cow`。`dup_mmap` 深拷贝路径保留用于内核自检和比较。

用户 store page fault 从 trapframe 的 `tval` 取得地址。通过 VMA 和 PTE 检查后，多引用页复制成私有页，独占页直接恢复可写。映射更新后刷新 TLB，从原 `epc` 重试写指令。非法访存以 `-E_FAULT` 退出，COW 分配失败以 `-E_NO_MEM` 退出。

`do_wait` 通过 `copy_to_user` 写回退出码。内核先检查整个缓冲区并解决每个目标页的 COW，再写入数据。若准备失败，`do_wait` 返回 `-E_FAULT`，僵尸子进程留给后续等待。

- 调用方持有源 mm 的锁，目标是空的新 mm，页表根已经建立。
- COW 先创建全部 VMA、预分配所有目标页表，再共享页面并修改父页权限；因此分配失败不会改变父页权限或引用计数。
- 失败后由调用方执行 `exit_mmap`、`put_pgdir`、`mm_destroy`，回收目标中已建立的 VMA 和空页表。
- `copy_range(..., true)` 的预分配仅覆盖本次区间；跨多个 VMA 应用 `dup_mmap_cow`，以保证整体失败原子性。
- 这是当前单核、内核非抢占实验环境的实现，不提供多核 TLB shootdown。

## 必要联调修复

1. 用户 fork 的 stack 参数为 0；旧 `copy_thread` 错误地将用户 sp 改成内核栈地址。现在按 SPP 区分内核线程和用户进程。
2. 旧 `CLONE_VM` 没有增加 mm 引用计数、也未同步子进程页表地址，已修复。
3. `default_pmm.c` 两处末尾插入缺少 `break`，继续遍历新节点可能破坏空闲链表。已修复。
4. `kmalloc.c` 原 SLOB 不归还完整空闲页，32 子进程和进程树压力测试触发最终空闲页数断言。现在归还整页，保留两端不足一页的空闲块，并修正 `kva2page` 指针类型。
5. 原时钟中断没有设置 `need_resched`，纯计算子进程导致父进程无法继续 kill/wait。现在每次时钟中断请求调度，实际切换仍使用现有 trap 返回路径。

## WSL 验证

使用 WSL Ubuntu 22.04 中 `/usr/bin` 的 GCC 10.2、QEMU 6.2、OpenSBI 0.9。默认登录 PATH 另有 GCC 15.1/QEMU 7.0，该组合初次运行停在固件阶段，未作为验证环境。

```sh
export PATH=/usr/bin:/bin
cd /mnt/c/Users/zyc/Desktop/操作系统/OS/lab5/code
python3 tools/check_module3.py --logs ../validation/module3-cow
python3 tools/check_module2.py --logs ../validation/module2-cow-regression
```

脚本在临时副本构建和运行 QEMU，不修改正式源码或已有构建目录。

| 检查 | 结果 |
| --- | --- |
| 模块三内核自检 | 检查普通/COW 复制与失败回滚，以及写缺页复制、独占页复用、零空闲页时保持旧映射。 |
| do_fork 错误路径 | PASS：进程数上限、0–12 页内存预算、用户 sp/a0/epc、进程树与页数恢复。 |
| `module3` | PASS：真实写缺页、父子栈与跨页数据隔离、嵌套 fork、共享页上的退出码写回和只读页写入拒绝。 |
| `forktest` / `forktree` | PASS：32 子进程、四层二叉进程树与孤儿回收。 |
| `exit` / `badarg` / `spin` / `waitkill` | PASS。 |
| 成员 B 的 `internals` / `hello` / `yield` / `pgdir` / `module2` | 全部 PASS。 |

每组均检查 `init check memory pass.`。`validation/module3-cow/` 和 `validation/module2-cow-regression/` 保存当前实现的日志，`validation/module3-final/` 和 `validation/module2-regression-final/` 保存共享建立阶段的历史结果。

完整 `make grade` 在 WSL 临时副本中使用 `-kernel bin/ucore.img` 与 `gdb-multiarch`，评分为 **130/130**。`faultread`、`faultreadkernel` 和 `testbss` 另行复跑，三者均退出并通过内存回收检查。 [评分日志](validation/cow-grade/grade.log)

当前评分脚本用 `-kernel` 启动并检查串口。QEMU 4.1.1 下直接 `make grade` 为 **130/130**，模块三 8 组全部通过。双 GDB 同时记录了 `ecall` 委派及 fork 父子两次 `sret` 的寄存器。 [QEMU 4.1.1 评分](validation/cow-grade/qemu-4.1.1-current-grade.log) · [双 GDB 实验报告](report/report.md#qemu-411-双-gdb-实测)

详细设计和实验记录见 `report/module3.md`。
