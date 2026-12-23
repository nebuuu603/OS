# 操作系统实验报告

## 实验基本信息

| 项目 | 内容 |
| --- | --- |
| 实验名称 | Lab 6 进程调度 |
| 小组成员 | 2411843 王鹏钧、2412854 于子朔、2412855 张雅程 |
| 实验记录 | 2026-12-11 至 2026-12-22 |
| 源码目录 | [OS/lab6/code](../code/) |
| 默认启动 | 单核 RISC-V，Stride 调度器，用户程序 `priority` |
| 验证结果 | 原配评分 **60/60**，六种调度策略均通过用户进程退出后的内存检查 |

### 小组分工

| 成员 | 负责模块 | 主要成果 |
| --- | --- | --- |
| 2411843 王鹏钧 | 模块一、Challenge 1 | 初始化调度字段，接入时钟节拍，实现 FIFO、SJF、HRRN 及其基准测试。 |
| 2412854 于子朔 | 模块二 | 实现 RR 的就绪队列操作、时间片管理和重新调度请求。 |
| 2412855 张雅程 | 模块三、Challenge 2 与联调 | 实现斜堆版 Stride 和简化 CFS，修复时钟提前终止问题，验证加权分配和进程回收。 |

**为什么权重比是 5∶1，两秒内的工作量却只有约 3∶1？** 在 Stride 下运行 `priority` 时，权重为 5 的进程完成了 1,604,000 次循环，权重为 1 的进程完成了 536,000 次。将权重提前设好，连续调用同一调度器 15,000 次，两者分别被选中 5,000 次和 1,000 次。第 4.3 节推导长期比例，第 5.3 节结合首次调度和短时采样解释差异。

---

## 一、实验目的

1. 从 Lab 5 的进程表扫描过渡到独立的就绪队列，说明调度机制与调度策略如何分工。
2. 跟踪时钟中断、时间片消耗、重调度请求和上下文切换，区分主动阻塞与被动抢占。
3. 实现 RR 与 Stride，验证空队列、重复入队、零权重和 32 位累计值回绕等边界。
4. 用相同的用户负载比较按时间片轮转、按权重分配、按预计服务时间选择三类策略，区分工作量、等待时间与周转时间。

---

## 二、实验环境

### 2.1 软件与工具

| 项目 | 本次验证所用配置 |
| --- | --- |
| 宿主与构建环境 | Windows，WSL 2，Ubuntu 22.04 |
| 内核编译 | `/usr/bin/riscv64-unknown-elf-gcc` 10.2.0，GNU Make |
| 模拟平台 | `/usr/bin/qemu-system-riscv64` 6.2.0，`virt`，RV64，单核，默认 OpenSBI |
| 评分与边界测试 | `gdb-multiarch`、Python 3、宿主 GCC，使用仓库配套的 [grade.sh](../code/tools/grade.sh) 和 [test_lab6.c](../code/tools/test_lab6.c) |
| 时间单位 | `clock_set_next_event` 每次增加 100,000 个计时器周期，10 MHz 下约为 10 ms。最大时间片为 5 tick，约 50 ms |

构建和测试均在源码的临时副本中进行。复测命令显式选择已有工具，并给 QEMU 传递内核入口。实验保留原 Makefile、评分规则和系统配置。

### 2.2 AI 辅助工具记录

本次使用 Codex 阅读接口、补全代码、设计边界测试并核对串口输出。各练习先用 Spec 约定输入、状态变化和验收条件，再用 Prompt 说明允许修改的位置、可复用的接口和边界情况。第 4 章按模块列出这些内容，另有[提示词汇总](../prompt/prompt.md)。

模块一、模块二和 Challenge 1 的原始对话未随代码提交。相应提示词依据既有实现与实验任务整理，可用于复现实验。模块三和 Challenge 2 的提示词记录本次实现与验证使用的约束。

---

## 三、实验整体逻辑分析

### 3.1 本章节的逻辑主线

Lab 2 提供物理页与页表，Lab 3 建立异常入口和时钟中断，Lab 4 提供 PCB、内核栈和上下文切换，Lab 5 让用户进程可以创建子进程、等待和退出。Lab 6 要解决的问题是，当多个进程已经具备运行条件，内核怎样决定下一个占用 CPU 的进程，以及它能连续运行多久。

```text
创建或唤醒 → wakeup_proc → enqueue → 等待 CPU
                                      ↓
                schedule → pick_next → dequeue → proc_run
                    ↑                               ↓
      用完时间片、主动让出、等待或退出 ← 运行中的进程
```

同一次 `schedule()` 既可能来自时钟抢占，也可能来自 `do_wait()`。前者通常把当前进程重新放回队列，后者在确实需要等待时先将当前进程置为睡眠。区分这两条路径的关键是进入调度器时的进程状态。

### 3.2 功能的逐步实现

1. 在 `alloc_proc` 中初始化队列节点，在 `wakeup_proc` 中发布可运行进程，让进程创建和唤醒共用入队路径。
2. 由时钟中断分发节拍，在返回用户态前检查 `need_resched`，建立按时间片抢占的条件。
3. 先用 RR 验证队列归属、轮转顺序和剩余时间片，再用 Stride 替换选择规则，保留通用调度过程。
4. 以 `priority` 观察加权分配，以 `schedbench` 比较等待和周转时间，最后用独立测试检查累计值回绕和长期比例。

### 3.3 核心文件与模块

| 文件 | 核心作用 |
| --- | --- |
| [init.c](../code/kern/init/init.c)、[clock.c](../code/kern/driver/clock.c) | 决定调度器初始化顺序，设置下一次时钟事件。 |
| [proc.h](../code/kern/process/proc.h)、[proc.c](../code/kern/process/proc.c)、[switch.S](../code/kern/process/switch.S) | 定义 PCB，创建和回收进程，切换页表、内核栈与寄存器现场。 |
| [trap.c](../code/kern/trap/trap.c)、[syscall.c](../code/kern/syscall/syscall.c) | 传递时钟节拍，处理优先级设置、取时及返回用户态前的调度。 |
| [sched.h](../code/kern/schedule/sched.h)、[sched.c](../code/kern/schedule/sched.c) | 定义调度类与运行队列，统一唤醒、选择和出队顺序。 |
| [default_sched.c](../code/kern/schedule/default_sched.c)、[list.h](../code/libs/list.h) | RR 的循环双链表和时间片操作。 |
| [default_sched_stride.c](../code/kern/schedule/default_sched_stride.c)、[skew_heap.h](../code/libs/skew_heap.h) | 斜堆维护、累计值比较和步长更新。 |
| [challenge_sched.c](../code/kern/schedule/challenge_sched.c) | FIFO、SJF、HRRN 与简化 CFS。 |
| [priority.c](../code/user/priority.c)、[schedbench.c](../code/user/schedbench.c) | 收集子进程工作量、到达时间、首次运行时间和结束时间。 |

---

## 四、实验内容与实现

### 4.1 功能模块一 · 调度器框架与进程状态

#### 4.1.1 初始化 PCB 和运行队列

**Spec**　新 PCB 不在任何运行队列中，链表节点自环，堆节点无父子指针，调度参数有确定初值。

**Prompt**

> 阅读 `kern/process/proc.h`、`libs/list.h` 和 `libs/skew_heap.h`。在 `kern/process/proc.c` 的 lab6 function1-1 标记下补全 `alloc_proc()`。保留原有内存分配、失败处理及 Lab 2–5 初始化。在成功分支令 rq 为空，初始化 run_link 为自环，time_slice 为 0，用 skew_heap_init 清空 lab6_run_pool，lab6_stride 置 0，lab6_priority 置 1。创建时不入队。检查普通 fork、内核线程和 idle 是否经过同一条初始化路径，说明哪一步才允许新进程入队。

[内核入口](../code/kern/init/init.c) 清零 BSS，初始化控制台、设备树和物理内存，再依次执行 `pic_init → idt_init → vmm_init → sched_init → proc_init → clock_init → intr_enable → cpu_idle`。调度器必须早于进程初始化就绪，因为创建 init 线程时便会用到入队操作。

1. [sched_init](../code/kern/schedule/sched.c) 初始化计时器链表，绑定调度类，令全局 `rq` 指向静态队列 `__rq`，设置最大时间片并调用 `init`。启动日志打印当前类名。RR 由 `default_sched_class` 连接五个回调，完成模块三后普通构建绑定 `stride_sched_class`。
2. [alloc_proc](../code/kern/process/proc.c) 保留原 PCB 初始化。新进程的 `rq` 为空，`run_link` 自环，斜堆节点没有父子链接，时间片和累计 stride 为 0，优先级为 1。这个阶段尚未创建完整的执行上下文，不能提前入队。
3. `proc_init` 把启动上下文交给 PID 0 的 idle，设置 `need_resched`，创建 PID 1 的 init。创建路径完成内核栈、地址空间和上下文设置，再通过 `wakeup_proc` 使 init 入队。开启中断后，idle 首次调用 `schedule`。init 随后创建 PID 2，加载默认的 `priority` 用户程序。

`alloc_proc()` 的调度字段初始化节选如下。

```c
proc->rq = NULL;
list_init(&proc->run_link);
proc->time_slice = 0;
skew_heap_init(&proc->lab6_run_pool);
proc->lab6_stride = 0;
proc->lab6_priority = 1;
```

清零内存可以把指针设为空，却无法建立链表节点的自环。若省略 `list_init`，即使进程从未入队，RR 的 `list_empty(&proc->run_link)` 也会判断失败。时间片初值为 0，首次入队由当前算法补足。权重初值为 1，使尚未调用优先级系统调用的进程也能参与 Stride。

#### 4.1.2 时钟中断与延迟调度

**Spec**　一次时钟中断只记一次 tick，非空 current 收到一次通知，调度策略独立于中断处理。

**Prompt**

> 在 `kern/trap/trap.c` 的 lab6 function1-2 处更新 interrupt_handler。保留中断号解析和其他中断分支。IRQ_S_TIMER 分支先重设下次事件，再递增 ticks，current 非空时调用 sched_class_proc_tick(current)。不要在中断分支内直接切换进程。沿 trap 的返回路径检查用户态抢占和内核态延迟调度。用 priority 验证超过 2 秒的运行，检查旧计时测试是否提前结束。把正常结束条件放在 init 完成所有子进程回收且内存检查通过之后，保留固件返回时的兜底逻辑。

```c
case IRQ_S_TIMER:
    /* Lab 6 workloads can outlive the old Lab 3 timer test. */
    clock_set_next_event();
    ++ticks;
    if (current != NULL)
        sched_class_proc_tick(current);
    break;
```

时钟中断有两项职责。重设事件保证下一次中断会发生，增加 `ticks` 为 `sys_gettime()` 提供计时依据。随后，`sched_class_proc_tick` 将普通进程交给具体调度类。对 idle，框架直接置位 `need_resched`，让空闲循环重新查找可执行工作。中断发生时若尚无 current，只维护时钟。

#### 4.1.3 调度类、运行队列和算法切换

**Spec**　能根据代码解释一次主动阻塞与一次时钟抢占，指出两条路径合流的位置。

**Prompt**

> 比较 Lab 5 和 Lab 6 的 sched.c、sched.h，并阅读 kern_init、proc_init、trap、proc_run。逐个说明 sched_class 五个回调的调用者、前置条件和结果，比较 proc_list、run_list 与斜堆。画出从时钟中断到 proc_run 的流程图，包含 current 为空、idle、阻塞、队列空和重复选中当前进程的分支。说明 need_resched 何时设置、何时清除，以及如何接入新的调度类。

本组 [Lab 5 的 schedule](../../lab5/code/kern/schedule/sched.c) 从当前进程之后循环扫描 `proc_list`，跳过不可运行的进程。当时没有独立的 `struct run_queue`。Lab 6 仍保留全局进程表，用 `list_link` 记录进程生命周期，另用 `run_link` 或 `lab6_run_pool` 管理等待 CPU 的进程。正在执行的普通进程仍为 `PROC_RUNNABLE`，但已经出队。

[run_queue](../code/kern/schedule/sched.h) 的 `proc_num` 统计排队人数，`max_time_slice` 给出时间片上限。RR 需要常数时间的尾插和取首，适合循环双链表。Stride 需要反复找最小累计值，斜堆能常数时间读根，插入和删除的摊还复杂度为 O(log n)。两种表示由当前策略择一维护。

| 回调 | 调用时机 | 负责的状态 |
| --- | --- | --- |
| `init` | `sched_init` 绑定策略后 | 建立空队列，初始化策略状态 |
| `enqueue` | 新建、唤醒，或当前任务仍可运行并交还 CPU | 链接节点、记录归属、增加计数 |
| `pick_next` | `schedule` 处理完当前进程后 | 返回候选或 NULL，Stride 在这里计算本次步长 |
| `dequeue` | 框架选中非空候选后立即调用 | 摘除节点、清空归属、减少计数 |
| `proc_tick` | 时钟中断且 current 为普通进程 | 更新计费状态，必要时请求重新调度 |

以 `wakeup_proc` 为例，Lab 5 只要改变状态并清除等待原因，下次扫描即可找到它。Lab 6 在关中断区内还要将非当前、刚转为可运行的进程入队。若沿用旧代码，被唤醒的进程会留在进程表里，却永远无法被 `pick_next` 找到。重复唤醒只发出警告，僵尸进程不得唤醒。

函数指针使唤醒、调度和中断路径共享同一组调用约定。增加策略时实现五个回调、导出一个调度类，在 `sched_init` 选择它。需要额外状态时再扩充 PCB 或队列并初始化。当前切换发生在构建和启动阶段，运行中直接更换函数表还需迁移队列和计费状态。

| 函数 | Lab 5 | Lab 6 |
| --- | --- | --- |
| `sched_init` | 没有独立的调度类绑定步骤 | 建立全局运行队列，选定调度类并执行初始化回调。 |
| `wakeup_proc` | 标记为可运行，清除等待状态 | 对符合条件的非当前进程额外调用入队接口。 |
| `schedule` | 从进程表中循环寻找可运行项 | 清除请求、按状态决定是否再入队、调用策略选择并摘除候选，必要时切换。 |

#### 4.1.4 从时钟中断到上下文切换

```mermaid
flowchart TD
    T[时钟中断] --> I[重设下一次事件并递增 ticks]
    I --> C{current 有效}
    C -->|否| R[返回原执行流]
    C -->|是| P[sched_class_proc_tick]
    P --> A{idle}
    A -->|是| B[置 need_resched]
    A -->|否| D[调用 proc_tick 更新计费及调度请求]
    B --> L[cpu_idle 检查调度请求]
    L --> S
    D --> U{从用户态进入且需要调度}
    U -->|否| R
    U -->|是| S[schedule 关中断并清除请求]
    W[wait 阻塞或 exit 退出] --> S
    Y[yield 设置请求] --> U
    S --> E{当前进程可运行且非 idle}
    E -->|是| F[enqueue 当前进程]
    E -->|否| G[pick_next]
    F --> G
    G --> H{候选为空}
    H -->|是| J[选择 idle]
    H -->|否| K[dequeue 候选]
    J --> M{next 与 current 不同}
    K --> M
    M -->|是| N[proc_run 切换地址空间和上下文]
    M -->|否| O[恢复中断状态]
    N --> O
```

[trap.c](../code/kern/trap/trap.c) 将中断处理与实际切换分开。`need_resched` 表示待处理的调度请求。用户态返回前先处理退出标记，再判断是否调度。内核态被打断时保留请求，等待安全的调度点。idle 不进入普通队列，时钟令其重新检查就绪任务。`do_wait` 和 `do_exit` 可直接调度，睡眠与僵尸进程不会重新入队。即使发生调度，也可能再次选中当前进程，此时跳过 `proc_run`。

`proc_run` 保存原进程指针，更新 `current` 和运行计数，将目标页表根的物理页号写入 `satp`，刷新 TLB，最后调用 `switch_to`。这里的 `context` 保存内核切换用的返回地址、栈指针及被调用者保存寄存器。用户态的通用寄存器、状态和返回地址则保存在 `trapframe` 中。进程下次被选中后，先恢复内核执行流，再沿 Trap 返回路径恢复用户现场。

以父进程等待子进程为例，父进程进入 `PROC_SLEEPING` 并设置 `WT_CHILD`，调用 `schedule` 时跳过入队。子进程退出后成为 `PROC_ZOMBIE`，唤醒等候的父进程。父进程重新入队并在之后恢复执行，读取退出码并回收子进程。这条路径也解释了为什么进程表中仍有记录的进程可能完全不参与当前调度。

### 4.2 功能模块二 · Round Robin 时间片轮转

#### 4.2.1 规格与提示词

**Spec**　先进先出，队尾入队、队首选择，最多连续执行 5 tick 后请求调度。运行进程与就绪队列成员互斥。

**Prompt**

> 阅读 `kern/schedule/sched.c` 中 schedule 与 wakeup_proc 的调用顺序。在 `default_sched.c` 的 lab6 function2 位置实现 RR_init、RR_enqueue、RR_dequeue、RR_pick_next、RR_proc_tick，并把五个回调绑定到名称为 RR_scheduler 的 default_sched_class。
>
> 初始化空循环双链表、计数和 MAX_TIME_SLICE。入队前断言 rq 为空且 run_link 自环，用 list_add_before 插入哨兵之前，更新归属和计数。只在时间片非正或超过上限时补满。出队前检查归属、链接和计数，用 list_del_init 恢复自环并同步计数。空队列返回 NULL，否则用 list_next 和 le2proc 查看队首，出队交给框架。时钟只递减正时间片，到零设置 need_resched，保留已有调度请求。检查外层如何过滤 idleproc。用空队列、两个任务轮转、提前让出和时间片耗尽解释边界行为，并用 make grade 和 priority 复核。

#### 4.2.2 链表操作与边界条件

[RR 实现](../code/kern/schedule/default_sched.c) 以哨兵节点表示空队列。入队前断言进程无所属队列且节点自环。`list_add_before` 插到哨兵之前，即队尾。剩余时间片在 1 至 5 之间时保留，耗尽或异常时补为 5。出队检查归属、节点和人数，调用 `list_del_init` 让节点重新自环，再清空归属并减少计数。空队列返回 NULL，否则 `list_next` 配合 `le2proc` 取得队首 PCB。

| 接口 | 正常操作 | 需要防止的问题 |
| --- | --- | --- |
| `RR_init` | 设置空表、计数 0 和最大时间片 | 未初始化的表头不能作为空队列判断依据。 |
| `RR_enqueue` | 插入队尾，记录所属队列，人数加一 | 重复入队会破坏链表，提前让出时无条件补满会改变时间分配。 |
| `RR_dequeue` | 删除指定节点，恢复自环并清除队列指针 | 错队删除、重复删除或无符号计数下溢。 |
| `RR_pick_next` | 查看队首，空表返回 NULL | 对哨兵调用 `le2proc` 会得到无效 PCB，提前删除又会导致框架二次出队。 |
| `RR_proc_tick` | 正时间片递减，归零后请求调度 | 已耗尽的时间片继续递减，以及在时钟处理程序里直接切换。 |

框架在 `sched_class_enqueue` 过滤 idle。因此 `RR_pick_next` 遇到空队列无需构造候选，交给 `schedule` 统一回退到 idle 即可。下面是时间片消耗的实际代码。

```c
static void
RR_proc_tick(struct run_queue *rq, struct proc_struct *proc)
{
    // 每个时钟节拍消耗一个单位，时间片耗尽后由中断返回路径触发调度。
    if (proc->time_slice > 0)
    {
        proc->time_slice--;
    }
    if (proc->time_slice == 0)
    {
        proc->need_resched = 1;
    }
}
```

#### 4.2.3 一次提前让出与一次时钟抢占

| 时刻 | CPU 上的进程 | 就绪队列，左侧为队首 | 发生的变化 |
| --- | --- | --- | --- |
| 开始 | A，剩 5 tick | B，剩 5 tick | A 已经出队 |
| A 运行 2 tick 后调用 yield | B，剩 5 tick | A，剩 3 tick | A 保留未用完的时间片 |
| B 用完 5 tick | A，剩 3 tick | B，剩 5 tick | B 的时间片在重新入队时补满 |
| A 再运行 3 tick | B，剩 5 tick | A，剩 5 tick | A 的两段执行合计恰好 5 tick |

本实验每 tick 约 10 ms，默认时间片约 50 ms。对 n 个持续运行且用满时间片的进程，忽略切换开销，一轮中排在末尾的进程约等待 `(n−1) × 50 ms`。RR 无需预测服务时长，同级进程都有轮到的机会。由于不读取权重，重计算任务和交互任务按同一规则等待。固定时钟频率下，减小时间片可以缩短等待，但会增加重新调度与上下文切换次数。增大时间片会减少切换，交互请求却可能等得更久。

#### 4.2.4 拓展思考

**优先级 RR 的提示词补充**　请为每级维护单独的 FIFO 和非空位图，先选最高非空级，再在同级内轮转。定义升降级、等待老化、优先级变化后的重新入队规则，测试低优先级进程能否取得进展。

**多核扩展的提示词补充**　现有单队列和本地关中断仅适合单核。请引入每 CPU 的 current、idle 和运行队列，用自旋锁保护跨核访问，规定迁移时双队列的加锁顺序。补充 CPU 亲和性、负载均衡、远端唤醒和重调度中断。用并发唤醒及迁移验证一个进程不会在两核同时运行。

### 4.3 功能模块三 · Stride Scheduling

#### 4.3.1 规格与提示词

**Spec**　堆根对应累计 stride 最小的进程。每次选择只增加一次步长，框架随即摘除被选节点。持续竞争且用满时间片的任务长期调度次数与权重成比例。

**Prompt**

> 对照 `sched.h`、`proc.h`、`libs/skew_heap.h` 和 `tools/test_lab6.c`，在 `kern/schedule/default_sched_stride.c` 的 lab6 function3 位置实现 proc_stride_comp_f、stride_init、stride_enqueue、stride_dequeue、stride_pick_next 和 stride_proc_tick。导出名为 stride_scheduler 的 stride_sched_class。保留 RR 和已有挑战算法，在 sched_init 中默认选择 Stride，通过 SCHED_RR 可切回 RR。普通启动运行 priority，保留显式 TEST 入口。
>
> 用 le2proc 从堆节点取回 PCB。先作 uint32_t 模减法，再把差解释为 int32_t，比较函数只返回 -1、0 或 1。选择 BIG_STRIDE 为 0x7fffffffU，说明差值小于半个模空间的条件。空堆返回 NULL，非空时只更新根的累计值，步长为 BIG_STRIDE 除以权重。权重为 0 按 1 处理，除法结果最少为 1。说明 pick_next 后必须立即 dequeue 的原因。
>
> 初始化空链表、堆根、计数和时间片上限。入队保留有效的剩余时间片和历史 stride，检查重复入队，保存 skew_heap_insert 返回的新根。出队检查归属和数量，保存 skew_heap_remove 返回的新根并清空节点链接。两条路径同步更新 rq 和 proc_num。每个 tick 扣一次时间片，耗尽只请求重调度。不要修改评分脚本。验证空堆、回绕、零与极大权重、出队后重入和多轮比例，并比较 QEMU 上 RR 与 Stride 的工作量。

#### 4.3.2 用斜堆维护最小累计值

[Stride 实现](../code/kern/schedule/default_sched_stride.c) 把调度历史记为 `lab6_stride`，步长记为 pass。优先级越大，每次增加得越少，下一次成为最小值的机会越多。

| 规格 | 实现及检查 |
| --- | --- |
| 选择最小值 | 比较器从斜堆节点取回 PCB，返回 −1、0、1。[斜堆合并](../code/libs/skew_heap.h) 明确判断返回值是否等于 −1，直接返回任意负差会破坏顺序 |
| 同步队列状态 | 入队保留历史值和有效时间片。插入与删除都接收返回的新根，维护 rq 和 proc_num，摘除后重置节点 |
| 每次选中计费一次 | 空堆返回 NULL。非空时更新根的累计值，紧接着由框架移除该根。删除只合并两棵子树，期间不能再次取根或插入 |
| 异常权重 | 0 按 1 计，整除结果为 0 时把步长限制为 1，避免零步长进程长期占据堆根 |
| 处理时钟 | 每 tick 扣减正时间片，耗尽后置 need_resched，实际切换仍交给框架 |

`stride_init` 清空堆根，初始化链表头、进程数和最大时间片。`stride_enqueue` 与 `stride_dequeue` 分别通过 `skew_heap_insert` 和 `skew_heap_remove` 更新堆根。进程即使是堆中唯一的节点，其父子指针也可能全为 NULL，所以判断是否已在队列中必须检查 `proc->rq`。

```c
static struct proc_struct *
stride_pick_next(struct run_queue *rq)
{
    if (rq->lab6_run_pool == NULL)
    {
        return NULL;
    }
    struct proc_struct *proc = le2proc(rq->lab6_run_pool, lab6_run_pool);
    uint32_t priority = proc->lab6_priority;
    uint32_t pass = priority == 0 ? BIG_STRIDE : BIG_STRIDE / priority;
    // schedule() removes this root immediately, before any further insertion.
    proc->lab6_stride += pass == 0 ? 1 : pass;
    return proc;
}
```

取两个持续就绪的进程 A、B，权重分别为 1、2。为便于手算，设演示用大常数为 12，则两者步长分别为 12、6。下表在平局时先选 A，实际斜堆的平局顺序由合并顺序决定。

| 选择次数 | 选择前 (A, B) | 本轮运行 | 选择后 (A, B) |
| ---: | --- | --- | --- |
| 1 | (0, 0) | A | (12, 0) |
| 2 | (12, 0) | B | (12, 6) |
| 3 | (12, 6) | B | (12, 12) |
| 4 | (12, 12) | A | (24, 12) |
| 5 | (24, 12) | B | (24, 18) |
| 6 | (24, 18) | B | (24, 24) |

六次调度后，A 获得两片，B 获得四片。两者的累计值重新相等，接下来可以从相同的相对位置继续选择。

#### 4.3.3 溢出证明与 BIG_STRIDE 的取值

```c
static int
proc_stride_comp_f(void *a, void *b)
{
    struct proc_struct *p = le2proc(a, lab6_run_pool);
    struct proc_struct *q = le2proc(b, lab6_run_pool);
    // Subtract before converting so that wraparound is well-defined.
    int32_t diff = (int32_t)(p->lab6_stride - q->lab6_stride);
    // skew_heap_merge tests explicitly for -1.
    return (diff > 0) - (diff < 0);
}
```

考虑初值相同、成员和权重固定且持续就绪的一组进程。记当前最小理论累计值为 m，最大步长为 P。初始极差为 0。假设所有值都在 `[m, m+P]` 内，本轮只把一个最小值增加至多 P，其余值不动。新最大值仍不超过 m+P，新最小值不小于 m，所以极差始终不超过 P。

32 位无符号数以 2³² 为模。只要真实差值的绝对值小于 2³¹，先做无符号减法、再在本平台按 `int32_t` 解读便能保留先后关系。取 `BIG_STRIDE = 0x7fffffffU`，即使最低权重为 1，最大步长也严格小于半个模空间。若恰好相差 2³¹，正反相减都会得到相同位型，无法区分方向。

例如 `0xfffffff0` 和下一轮的 `0x00000008` 相差 24，前者减后者的有符号结果为 −24，前者应先执行。上面的证明依赖限定条件。长期休眠后带回旧累计值、或很晚才以 0 加入的新任务，可能超出这个窗口。要支持这种动态负载，可在唤醒和创建时相对于当前虚拟时间重新定位。

#### 4.3.4 时间片数与权重的关系

设任务 i 被选中 nᵢ 次，步长为 pᵢ，初值为 0。它的理论累计值是 nᵢpᵢ。由极差上界可知，任意两个累计值之差至多为 P。总轮数增长时，这个固定差额相对累计值趋近于 0，因而 `nᵢ/nⱼ ≈ pⱼ/pᵢ ≈ wᵢ/wⱼ`。第二个近似来自整数除法。只有各任务基本用满同样长的时间片，调度次数比例才能近似等于 CPU 时间比例。

若一个进程每次都提前阻塞，Stride 仍在选中时增加完整步长。此时它可能获得与权重相称的调度次数，却只使用了部分时间片。Challenge 2 将计费时机改到实际运行的 tick，便于对照这两种行为。

### 4.4 Challenge 1 · FIFO、SJF 与 HRRN

**Spec**　三种非抢占策略共用队列，在相同输入下统计平均等待、平均周转与最长等待时间。

**Prompt**

> 在统一调度类接口下实现 FIFO、SJF 与 HRRN，复用链表操作，时钟不强制抢占。通过带预计运行时间的 fork 在首次唤醒前填入估计值。SJF 选估计最短者，HRRN 记录入队 tick，通过 64 位交叉乘法比较等待时间与估计服务时间的比值。遇到平局保持进入队列的先后次序。用独立的构建目标运行 schedbench，覆盖长任务先到、等长、估计错误和错峰到达。记录实际到达、首次运行和结束时间，断言调度顺序，解释误差如何改变结论。

[三种算法](../code/kern/schedule/challenge_sched.c) 共用链表。FIFO 直接选队首，SJF 扫描最短预计服务时间，HRRN 选响应比 `1 + 等待时间 / 预计服务时间` 最大者。HRRN 用 64 位交叉乘法避免整数除法抹去小数，平局保留先到者。父进程用 `sys_fork_with_burst` 提供估计值，子进程第一次入队前已经具备这些信息。

三个算法的 `nonpreemptive_tick` 均不因时间片耗尽请求切换。父进程先发布一批作业，阻塞等待后子进程才开始竞争。若某个任务始终不退出、不阻塞也不让出，其他就绪任务可能一直无法运行。

| 策略 | 选择依据 | 时间复杂度 | 适用条件与限制 |
| --- | --- | --- | --- |
| FIFO | 最早入队 | O(1) | 实现简单，服务时长接近时效果稳定。队首长任务会延迟后面的短任务。 |
| SJF | 最小 `sched_burst_ms` | O(n) | 适合服务时长可准确估计的批处理。估计偏差或短任务持续到达会使长任务等待过久。 |
| HRRN | 最大 `1 + 等待时间 / 预计服务时间` | O(n) | 同时考虑等待和估计时长。等待越久，长作业也越有机会被选中。 |

在 HRRN 中，若候选进程的等待时间为 W₁，预计服务时间为 S₁，当前最优者对应 W₂、S₂，只需判断 `W₁ × S₂ > W₂ × S₁`。两边都使用相同的时间单位换算系数，可以直接用 tick 和 ms 进行交叉比较。严格大于保证相同响应比时先入队者优先。

### 4.5 Challenge 2 · 简化 CFS

**Spec**　按实际运行的 tick 计费，权重越大，单位 tick 的虚拟运行时间增量越小。默认构建保持 Stride。

**Prompt**

> 在 SCHED_CFS 编译开关下为单核运行队列实现简化 CFS。每个进程使用 64 位 vruntime，按 vruntime 升序入队，同值保持先到先服务。以单队列 min_vruntime 限制新建或重新唤醒任务的初值。每个运行 tick 累加 2^32 除以有效权重，最低权重为 1。若队首已追平或落后于当前任务的累计虚拟时间，或者达到最大时间片，设置 need_resched。复用链表出队操作，用 priority 比较与 Stride 的计费差别，说明简化模型的局限。

以 `DEFS=-DSCHED_CFS` 单独构建。新 PCB 的 `vruntime` 随结构体清零。每个运行 tick 按 `2³² / max(权重, 1)` 增加 64 位虚拟时间。入队时将落后的初值提升到队列的 `min_vruntime`，按虚拟时间升序插入，同值排在已有任务后面。当前任务追上队首或用完时间片时请求重调度。

例如，权重 1 的进程运行一个 tick，虚拟时间增加 2³²。权重 4 的进程运行四个 tick 才增加同样的量。两个进程竞争时，调度器让虚拟时间较小者先运行，从而让较大权重获得更多实际执行时间。

本实现采用单核有序链表，取队首为 O(1)，插入为 O(n)。它保留了加权虚拟运行时间和最小值选择两个关键机制，未实现红黑树、组调度、高精度运行时间计量和多核负载均衡。

---

## 五、测试与验证

### 5.1 编译、启动与复现

在本机 Ubuntu 22.04 的 `OS/lab6` 下运行以下命令。脚本从源码复制到临时目录，使用已有的 GCC 10.2.0、QEMU 6.2.0 和 gdb-multiarch，依次完成边界测试、原配评分和六次独立构建。临时目录随测试结束清理。

```bash
python3 validation/verify.py
```

单独评分可在 `code` 的干净副本中执行以下命令。原 Makefile 的 grade 目标会清理该副本的构建产物。

```bash
make grade GCCPREFIX=/usr/bin/riscv64-unknown-elf- GDB=/usr/bin/gdb-multiarch \
  QEMU="/usr/bin/qemu-system-riscv64 -kernel bin/ucore.img"
```

若单独观察默认程序，在 `code` 干净副本内执行以下命令。切换构建参数时需重新编译，以免复用带有其他策略宏的目标文件。

```bash
make -j2 GCCPREFIX=/usr/bin/riscv64-unknown-elf-
/usr/bin/qemu-system-riscv64 -machine virt -nographic -bios default -kernel bin/ucore.img
```

| 策略 | 额外的 make 参数 | 用户程序 | 串口调度类名 |
| --- | --- | --- | --- |
| Stride | 无 | priority | stride_scheduler |
| RR | `DEFS=-DSCHED_RR` | priority | RR_scheduler |
| 简化 CFS | `DEFS=-DSCHED_CFS` | priority | CFS |
| FIFO | `CHALLENGE_SCHED=CHALLENGE_FIFO` | schedbench | FIFO |
| SJF | `CHALLENGE_SCHED=CHALLENGE_SJF` | schedbench | SJF |
| HRRN | `CHALLENGE_SCHED=CHALLENGE_HRRN` | schedbench | HRRN |

三种非抢占算法的镜像位于 `bin/CHALLENGE_FIFO/`、`bin/CHALLENGE_SJF/`、`bin/CHALLENGE_HRRN/` 下，分别将启动命令里的镜像路径改为对应目录下的 `ucore.img`。一键复测脚本会自动查找实际构建出的镜像。

### 5.2 make grade 评分与覆盖范围

```text
lab6 injection complete
priority:                (3.1s)
  -check result:                               -RR Scheduler:                             OK
  -Stride Scheduler:                         OK
OK
  -check output:                             OK
Total Score: 60/60
```

[注入脚本](../code/tools/inject.py) 在临时副本的 `sched_init` 末尾加入两组调度器自测。即使正常启动使用 Stride，RR 的函数表仍需通过独立的模拟队列测试。

| 评分项 | 得分 | 实际检查 |
| --- | ---: | --- |
| RR Scheduler | 10/10 | 回调是否齐全，初始时间片、入队、选中、耗尽和出队是否正确 |
| Stride Scheduler | 10/10 | 两个模拟进程中选中较小累计值者，检查步长更新、时间片和清空堆 |
| priority | 30/30 | 用户程序启动、创建子进程、设置权重、全部退出和内存回收，无用户 panic |
| check output | 10/10 | 物理内存、页表、分配器、虚拟内存和时钟初始化 |
| **合计** | **60/60** | **全部通过** |

[评分脚本](../code/tools/grade.sh) 未要求 `sched result` 等于某个固定序列。要验证 CPU 分配规律，需要进一步对照实际完成的工作量和固定权重下的调度次数。

### 5.3 priority 的短时工作量与长期调度次数

下表取自一轮复测，单元格为各子进程返回的循环次数 acc。五个进程执行相同负载，父进程在系统时间约 2010 ms 时读回结果。acc 是完成工作量的近似指标，受采样粒度和宿主运行情况影响。

| 策略 | 权重 1 | 权重 2 | 权重 3 | 权重 4 | 权重 5 | sched result |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| RR | 1,020,000 | 988,000 | 992,000 | 1,020,000 | 1,032,000 | 1 1 1 1 1 |
| Stride | 536,000 | 804,000 | 1,052,000 | 1,320,000 | 1,604,000 | 1 2 2 2 3 |
| 简化 CFS | 348,000 | 712,000 | 1,036,000 | 1,388,000 | 1,744,000 | 1 2 3 4 5 |

RR 的最高与最低工作量相差约 4.5%。Stride 的工作量随权重递增，最高约为最低的 2.99 倍。这个短窗口里不能把它解释成精确的 5 倍。

[priority.c](../code/user/priority.c) 的每个子进程在第一次执行后才设置自己的权重。Stride 在选中进程时就计算步长，因此五个子进程首次被选中时都使用默认权重 1。子进程每累计 4,000 次循环检查一次系统时间，超过 2,000 ms 便退出。父进程用 `waitpid` 收集退出码，最后将各自工作量除以第一个进程的工作量并取整。串口中的 `time` 指系统时间，五个进程共享同一个两秒观察窗口。

**用 40 个时间片解释本轮数据。** 假设五个子进程同时就绪并用满时间片，忽略父进程和内核开销，两秒可容纳约 40 个 50 ms 时间片。首轮先各运行一次，此后按照权重 1 至 5 分配。每 15 次选择约可完成一轮加权分配。两轮后累计次数为 3、5、7、9、11。此时五个累计值几乎相等，接下来五次选择会让每个进程再运行一次。

| 权重 | 模型推算的前 40 次选择 | 推算占比 | 实测 acc 占比 | 固定权重长期目标 |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 4 | 10% | 10.08% | 6.67% |
| 2 | 6 | 15% | 15.12% | 13.33% |
| 3 | 8 | 20% | 19.79% | 20.00% |
| 4 | 10 | 25% | 24.83% | 26.67% |
| 5 | 12 | 30% | 30.17% | 33.33% |

本轮 Stride 总工作量为 5,316,000 次。权重 5 的占比为 `1,604,000 / 5,316,000 ≈ 30.17%`。表中的选择次数来自模型推算，实测列来自串口返回值。模型解释了两秒内 12 比 4 的现象，具体运行仍受取时粒度和任务启动时间影响。

[边界测试](../validation/stride_test.c) 链接实际的 Stride 实现，覆盖空堆、跨零比较、零权重、最大权重、时间片耗尽、重复使用节点和非根删除。五个任务先设好权重，再反复执行选择、出队、入队。多次回绕后的输出如下。

```text
Stride edge cases passed. Dispatch counts: 1000 2000 3000 4000 5000
```

这个测试直接统计选择次数，排除了用户程序启动后才设权重的影响。固定权重下的结果符合 1∶2∶3∶4∶5。简化 CFS 则在每个 tick 按当时的权重计费，子进程首次设置权重后很快就能体现新权重，本轮两秒测试也得到了接近目标的比例。

### 5.4 schedbench 的等待与周转时间

[schedbench](../code/user/schedbench.c) 的三个子进程通过退出码传回开始和完成时刻。非抢占条件下，等待为开始减到达，周转为完成减到达。下表每格依次给出 **平均等待 / 平均周转 / 最长等待**，单位均为 ms，平均值取整数。

| 负载 | FIFO | SJF | HRRN |
| --- | ---: | ---: | ---: |
| 长作业先到，服务时间 120、30、60 | 90 / 160 / 150 | 40 / 110 / 90 | 90 / 160 / 150 |
| 等长作业，各 60 | 60 / 120 / 120 | 60 / 120 / 120 | 60 / 120 / 120 |
| 实际 30、60、120，预计 120、60、30 | 40 / 110 / 90 | 100 / 170 / 180 | 60 / 130 / 150 |
| 服务时间 120、60、30，第三个作业晚 80 ms 到达 | 153 / 223 / 200 | 93 / 163 / 170 | 103 / 173 / 170 |

长作业先到时，SJF 让 30 ms 和 60 ms 的任务先完成，平均等待减少 50 ms。估计顺序颠倒后，它却比 FIFO 多等 60 ms。FIFO 适合任务长度接近、估计信息有限的场景。SJF 适合运行时间可预测的批处理，但连续短任务可能使长任务饥饿。HRRN 让等待时间增长提高响应比，减轻长期等待，代价是每次扫描队列。错峰用例中父进程持有 CPU 直到发布完作业，前两个任务的等待包含发布阶段的 80 ms。三种策略均通过四组执行次序断言。

**长作业先到的计算。** FIFO 的开始时刻为 0、120、150 ms，平均等待为 `(0 + 120 + 150) / 3 = 90 ms`。SJF 按 30、60、120 ms 顺序执行，平均等待为 `(0 + 30 + 90) / 3 = 40 ms`。三个作业的平均服务时间都是 70 ms，所以这两种策略的平均周转时间分别为 160 和 110 ms。

**错峰到达时 HRRN 的选择。** 父进程到 80 ms 才放弃 CPU。此时三个子进程的响应比分别约为 1.67、2.33、1.00，HRRN 先选第二个任务。到 140 ms 时，第一个和第三个任务的响应比分别约为 2.17 与 3.00，于是第三个任务先运行。按原作业编号计算，等待时间为 170、80、60 ms，平均取整为 103 ms，与输出一致。

### 5.5 附加验证与范围

另用宿主机 GCC 直接编译调度框架，模拟本地中断开关和上下文切换，检查空队列回到 idle、单进程让出后再次选中、阻塞后切换、唤醒时清除等待状态以及僵尸进程不再入队。RR 与 Stride 均通过这组状态检查。该测试只检查队列和 PCB，不覆盖真实硬件陷入与寄存器恢复。

可用 `python3 validation/verify.py --processes-only` 单独启动 `yield`、`exit`、`forktest`、`spin` 和 `waitkill`。这五项额外的 QEMU 测试尚未实测，未计入上述结果。

本次评分与六种策略的输出见[复测输出摘录](logs/verification.txt)。

---

## 六、实验总结与收获

### 6.1 与操作系统原理的对应关系

| 原理 | 在实验中的体现 | 适用边界 |
| --- | --- | --- |
| 机制与策略分离 | schedule 决定何时切换，调度类决定选谁，proc_run 执行切换 | 所有策略都要遵守先选择再出队的约定 |
| 进程状态与就绪队列 | 唤醒时入队，等待和退出时停止竞争 CPU | 就绪与运行共用 PROC_RUNNABLE，需结合 current 和队列归属区分 |
| 抢占与临界区 | 时钟设置请求，用户态返回前执行调度，局部关中断保护队列 | 本地关中断无法排除另一颗 CPU 的并发访问 |
| 公平性与效率 | RR 追求同等机会，Stride 追求加权份额，估计可靠时 SJF 有助于缩短平均等待 | 调度次数、CPU 时间、工作量和响应时间衡量不同目标 |
| 优先队列与有限位宽 | 斜堆减少查找最小值的成本，模减法处理回绕 | 比较正确性依赖真实差值的范围约束 |

### 6.2 本实验尚未涉及的重要内容

- **实时调度。** 判断任务能否在截止期前完成，需要知道周期、截止期和最坏执行时间。本实验只测量工作量与等待情况。
- **优先级反转。** 若高优先级任务等待低优先级任务持有的锁，单纯提高等待者的权重无法让持锁者更快释放锁。还需研究优先级继承或优先级上限协议。
- **多核负载均衡。** 本实验只有一个运行队列，无法测量跨核迁移开销、缓存亲和性和多个 CPU 同时操作队列时的同步成本。

### 6.3 Bug 与解决过程

1. **只有固件输出，评分为 0/60。** 默认工具启动时，OpenSBI 打印的下一跳地址为 0，内核自检也没有出现。指定本机已有的课程编译器和 QEMU，并用 `-kernel` 提供入口地址，串口开始出现内核和调度类自检。参数只对本次命令生效。
2. **两个调度类都通过，评分仍只有 30/60。** 串口在 `100 ticks` 后出现 `EOT: kernel seems ok.`。Lab 3 遗留的 DEBUG_GRADE 分支在约 1 秒触发 panic，而 priority 要等系统时间超过 2 秒才退出。去掉旧的定时终止条件，保留定时器重设、计数和节拍分发。由 init 回收全部用户进程并通过内存断言后调用 `sbi_shutdown()`。复测得到 60/60。
3. **普通启动与评分入口不同。** 原来的 `user_main` 在无 TEST 时执行 hello，难以看到多任务竞争。把默认程序改为 priority，保留显式 TEST 分支供评分和 schedbench 使用。

这次联调表明，提示词需要同时写明函数约束和整条执行路径的验收条件。只要求“保留前序实验的时钟逻辑”会把早期实验的结束条件也带过来。补充“允许 priority 运行超过两秒，直到所有用户进程退出并完成内存检查”之后，才能通过串口区分启动失败、调度类自测失败和用户程序提前终止。现有记录能确认这些集成问题，无法将其归因于某位成员的某次模型输出。

### 6.4 小组协作与实验收获

模块一统一了进程入队、时钟通知和退出回收的时机。模块二通过轮转验证队列行为，模块三沿用同一组接口更换选择规则。协作时最重要的约定是，`pick_next` 负责确定候选，`schedule` 随后统一出队。否则一个模块如果提前摘除节点，另一个模块就可能再次删除同一节点。

实验也说明，比较算法之前要先确定要衡量的指标。RR 在同负载下分配近似相等的执行机会，Stride 的长期选择次数取决于权重，SJF 的收益依赖估计质量。一个调度器即使通过所有接口测试，也仍需在相同负载下观察其行为是否符合设计目标。

---

## 七、报告要求对照

| 实验要求 | 本报告位置 |
| --- | --- |
| 章节逻辑、前序实验衔接与核心文件 | 第 3 章 |
| PCB 更新、时钟中断、调度类接口、运行队列、流程图与算法切换 | 第 4.1 节 |
| RR 链表操作、边界、时间片、优先级与多核思考 | 第 4.2 节 |
| Stride 数据结构、累计值上界、回绕与比例推导 | 第 4.3 节 |
| 各练习的 Spec、Prompt 与扩展算法 | 第 4.1 至 4.5 节 |
| 评分输出、QEMU 观测与定量比较 | 第 5 章 |
| 原理对应、未覆盖内容、AI 协作与排错 | 第 6 章 |

## 附录 · 报告相关文件

| 附件 | 内容 |
| --- | --- |
| [prompt.md](../prompt/prompt.md) | 按练习整理的规格与完整提示词 |
| [verification.txt](logs/verification.txt) | 本轮评分、子进程工作量及四组基准测试的输出摘录 |
| [verify.py](../validation/verify.py) | 临时目录构建、评分和六种调度器复测 |
| [stride_test.c](../validation/stride_test.c) | 斜堆边界、时间片和长期调度次数断言 |
