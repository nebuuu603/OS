# Lab5 成员 B：创建、加载并启动第一个用户进程

基于仓库 `https://github.com/nebuuu603/OS` 的 `main` 分支，起点提交为
`a4dc041617d3cb68ed7bbc7a5aa268d54ce5e1a8`（`func 1 4`）。开始修改前已克隆，并再次
执行 fetch 确认远端没有更新。需求依据为实验指导书的
[功能模块二](http://oslab.mobisys.top/lab2026/_book/lab5/lab5_2_1_exercises.html)。

## 实现内容

主要代码位于 `code/kern/process/proc.c`，新增注释使用中文。

| 函数 | 实现说明 |
| --- | --- |
| `alloc_proc` | 在已有清零初始化基础上明确退出码、等待状态、亲属指针的初值。 |
| `kernel_thread` | 保留并核对已有 S 态线程入口、函数和参数寄存器约定；线程经 exec 转为 U 态。 |
| `init_main` | 创建 `user_main`，循环等待并回收子进程，检查进程数和空闲页恢复，最后保留 init。 |
| `user_main` | 默认启动 `hello`；兼容 `make build-程序名` 提供的 `TEST/TESTSTART/TESTSIZE`。 |
| `kernel_execve` | 关中断完成装载，成功后调用 `forkrets` 进入已有异常返回路径，最终通过 `sret` 进入 U 态。 |
| `do_execve` | 检查参数、保存进程名；用户态传入的 ELF 先复制到内核缓冲区，再切换内核页表并释放旧 mm。装载失败且旧映像已释放时，以错误码退出。 |
| `load_icode` | 校验 ELF64、小端、RISC-V 静态可执行文件；建立私有 mm 和页表；按段设置 R/W/X/U 权限、拷贝数据、清零 BSS；建立用户栈、保护页和 trapframe。 |
| `do_wait` | 支持指定 PID 或 PID=0 等待任意子进程；检查返回码地址；睡眠、重新检查、取得退出码、移除哈希和亲属关系，释放 PCB 及内核栈。 |

启动链为：

```text
idle -> init_main -> kernel_thread(user_main)
     -> kernel_execve -> do_execve -> load_icode
     -> forkrets -> __trapret -> sret -> 用户程序
     -> exit -> do_exit -> 唤醒 init -> do_wait 回收
```

当前没有按需分配用户栈页的异常处理路径，因此预分配整个可用栈，保留最低一页不映射，
避免深层调用越过少量预分配页后无法继续运行。支持本仓库链接脚本产生的、各加载段按页
分开的静态 ELF；段页范围重叠、入口不在可执行段、段侵入用户栈等情况均拒绝。

## 与已有代码衔接的修正

这些修正是让模块二真正运行并能够回收资源所必需的联调改动：

- `code/kern/trap/trapentry.S`：原来的恢复流程把 `sscratch` 的内核栈顶装入用户 `sp`，
  并覆盖已经恢复的 `s0`。现在最后直接恢复 trapframe 保存的 x2，按返回特权级保留 sscratch 约定。
- `code/kern/mm/pmm.c`：Sv39 非叶子项使用 `ptd_create`，不设置保留的 U/A/D 位，
  并同步更新相应自检；释放中间目录前检查整个目录，避免同目录多段的提前释放或泄漏。
- `code/kern/process/proc.c` 的 `do_exit`：释放用户页表前先切回内核页表；在临界区内
  将孤儿进程交给 init，与 `do_wait` 配套，避免父进程 PCB 被回收后留下悬空 parent。
- `code/kern/mm/pmm.c` 的 `print_pgdir`：实测 `pgdir` 程序触发了将内核 1 GiB 叶子
  映射当作下一级页表访问的问题；现在识别各级叶子项，并处理 Sv39 高地址符号扩展。
- `code/Makefile`：QEMU 的 `qemu/debug` 入口改用 `-kernel`，让 OpenSBI 得到正确的
  内核入口；原来的通用 loader 方式在本次 QEMU/OpenSBI 组合中未设置下一阶段入口。

成员 C 的 `copy_mm`、`do_fork`、`dup_mmap`、`copy_range` 及 COW 未在本次实现范围内。
其中内核线程创建继续复用已有 `do_fork`，不依赖用户地址空间复制。

## 运行与验证

在 Linux 或 WSL 中安装 RISC-V 交叉工具链和模拟器，例如：

```sh
sudo apt-get install gcc-riscv64-unknown-elf qemu-system-misc
cd lab5/code
make -j2
make qemu
```

默认启动应包含以下输出：

```text
kernel_execve: pid = 2, name = "hello".
Hello world!!.
I am process 2.
hello pass.
all user-mode processes have quit.
init check memory pass.
```

运行模块二的自动测试：

```sh
python3 tools/check_module2.py --logs ../validation/module2
```

脚本在临时副本中注入仓库已有的三个基础自检及模块二内部测试，交叉编译后运行 QEMU，
不会修改原始代码或原有构建目录。可用 `--case internals/hello/yield/pgdir/module2`
选择单组测试。每组保留构建日志和模拟器日志。

测试范围包括：

- 仓库已有进程创建、系统调用、进程控制三项基础自检。
- ELF 截断、错误格式、文件越界、地址越界、栈区冲突、非法对齐、段重叠和非法入口的拒绝。
- 非页对齐段拷贝、跨页和跨页表的 BSS、R/W/X/U 权限、用户栈及保护页、装载后页数恢复。
- 限制可用物理页以触发真实分配失败，检查中途失败时的资源回滚。
- 父进程先等待、子进程先退出、非法退出码指针、指定/任意子进程等待、退出码和僵尸回收。
- 父进程先退出后，init 接管并回收尚在运行及已经退出的孤儿进程。
- `hello`、`yield`、`pgdir` 的真实用户态执行、退出及内存回收。
- 新增 `user/module2.c`：用户 BSS 和数据初始化、超过四页的调用栈、系统调用返回后继续
  执行、非法 exec 参数，以及 ELF 位于旧用户空间时的真实 exec 替换。

本次验证环境：WSL Ubuntu 22.04，GCC 10.2.0，QEMU 6.2，OpenSBI 0.9。
所有五组测试均通过，日志保存在 `validation/module2/`。每组均完成用户进程退出和
`init check memory pass.` 检查。构建中的 `user/testbss.c` 数组越界警告来自原有故意
非法访存测试；另有原有 `kmalloc.c` 的整数/指针转换警告，均不是新增编译错误。

完整 `make grade` 包含普通 fork 等成员 C 负责的用例；此外，非法用户访存的异常处理
仍依赖成员 A 的后续联调。本次不声称整个 Lab5 的全部评分用例均通过。
