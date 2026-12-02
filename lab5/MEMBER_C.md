# Lab5 成员 C：模块三交付说明

范围依据：实验手册的功能模块三，以及分工截图中“普通 fork、地址空间复制；进阶 COW 的 fork 侧共享建立”。未替换成员 B 的报告，也未提交或推送仓库。

## 实现

| 文件/函数 | 结果 |
| --- | --- |
| `code/kern/process/proc.c`：`copy_mm` | 内核线程不复制 mm；`CLONE_VM` 共享并增加引用计数；普通 fork 创建独立 mm、页表和页面，失败回收。 |
| 同文件：`do_fork`、`copy_thread` | 传播复制错误；子进程 a0=0，父进程返回 PID；保留用户 sp；在已有临界区发布完整 PCB 和亲属关系。 |
| `code/kern/mm/vmm.c`：`dup_mmap` | 复制 VMA 区间、权限和页面，保留未映射空洞及栈保护页。 |
| `code/kern/mm/pmm.c`：`copy_range` | 普通路径深拷贝整页；保留页权限；从 COW 页深拷贝后恢复私有可写语义。 |
| `dup_mmap_cow` / `copy_range(..., true)` | 父子共享物理页并计数；可写页去 W、加 `PTE_COW=0x100`；真正只读页不加 COW；重复 fork 保留标记；刷新父地址的 TLB。 |

## COW 对接边界

**默认 fork 使用普通深拷贝。COW 仅交付 fork 侧共享建立，不是完整写时复制实现。**

接入方在完成 store-page-fault 处理与内核向用户空间写入的 COW 处理后，才可以将 `copy_mm` 的 `dup_mmap(mm, old_mm)` 改成 `dup_mmap_cow(mm, old_mm)`。当前不要直接切换，否则写共享页会进入尚未实现的异常处理路径。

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

## WSL 验证（2026-12-02）

使用 WSL Ubuntu 22.04 中 `/usr/bin` 的 GCC 10.2、QEMU 6.2、OpenSBI 0.9。默认登录 PATH 另有 GCC 15.1/QEMU 7.0，该组合初次运行停在固件阶段，未作为验证环境。

```sh
export PATH=/usr/bin:/bin
cd /mnt/c/Users/zyc/Desktop/操作系统/OS/lab5/code
python3 tools/check_module3.py --logs ../validation/module3-final
python3 tools/check_module2.py --logs ../validation/module2-regression-final
```

脚本在临时副本构建和运行 QEMU，不修改正式源码或已有构建目录。

| 检查 | 结果 |
| --- | --- |
| 模块三内核自检 | PASS：普通/COW 分配失败回滚，重复 COW，真正只读权限，空洞，引用计数，深拷贝隔离，完整回收。 |
| do_fork 错误路径 | PASS：进程数上限、0–12 页内存预算、用户 sp/a0/epc、进程树与页数恢复。 |
| `module3` | PASS：父子栈/全局变量/跨页数据隔离，孙进程继承与隔离，退出码。 |
| `forktest` / `forktree` | PASS：32 子进程、四层二叉进程树与孤儿回收。 |
| `exit` / `badarg` / `spin` / `waitkill` | PASS。 |
| 成员 B 的 `internals` / `hello` / `yield` / `pgdir` / `module2` | 全部 PASS。 |

每组均检查 `init check memory pass.`；最终日志分别在 `validation/module3-final/` 和 `validation/module2-regression-final/`。`module3`、`module3-fixed`、`module2-regression` 目录保留排错期间失败的日志，不能当作最终结果。最终构建仅保留原有 `testbss.c` 故意越界用例的编译警告。

未声称完整 `make grade` 通过：非法用户访存的异常处理仍属于成员 A 的集成范围。未验证完整 COW 写缺页、内核 copyout、Dirty COW 竞态；本次验证的是分工指定的共享建立阶段。

详细设计和实验记录见 `report/module3.md`。
