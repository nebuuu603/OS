# Lab 6 进程调度 · 规格与提示词

[返回实验报告](../report/report.md)

本文按任务列出可复现实验的完整提示词。仓库中没有保留模块一、二和 Challenge 1 的原始对话，这几项按已提交的代码和接口整理。模块三和 Challenge 2 记录本次实现采用的约束和验证方法。

## 1.1 创建进程

**Spec**　新 PCB 不在任何运行队列中，链表节点自环，堆节点无父子指针，调度参数有确定初值。

**Prompt**

> 阅读 `kern/process/proc.h`、`libs/list.h` 和 `libs/skew_heap.h`。在 `kern/process/proc.c` 的 lab6 function1-1 标记下补全 `alloc_proc()`。保留原有内存分配、失败处理及 Lab 2–5 初始化。在成功分支令 rq 为空，初始化 run_link 为自环，time_slice 为 0，用 skew_heap_init 清空 lab6_run_pool，lab6_stride 置 0，lab6_priority 置 1。创建时不入队。检查普通 fork、内核线程和 idle 是否经过同一条初始化路径，说明哪一步才允许新进程入队。

## 1.2 时钟中断

**Spec**　一次时钟中断只记一次 tick，非空 current 收到一次通知，调度策略独立于中断处理。

**Prompt**

> 在 `kern/trap/trap.c` 的 lab6 function1-2 处更新 interrupt_handler。保留中断号解析和其他中断分支。IRQ_S_TIMER 分支先重设下次事件，再递增 ticks，current 非空时调用 sched_class_proc_tick(current)。不要在中断分支内直接切换进程。沿 trap 的返回路径检查用户态抢占和内核态延迟调度。用 priority 验证超过 2 秒的运行，检查旧计时测试是否提前结束。把正常结束条件放在 init 完成所有子进程回收且内存检查通过之后，保留固件返回时的兜底逻辑。

## 1.3 调度框架阅读

**Spec**　能根据代码解释一次主动阻塞与一次时钟抢占，指出两条路径合流的位置。

**Prompt**

> 比较 Lab 5 和 Lab 6 的 sched.c、sched.h，并阅读 kern_init、proc_init、trap、proc_run。逐个说明 sched_class 五个回调的调用者、前置条件和结果，比较 proc_list、run_list 与斜堆。画出从时钟中断到 proc_run 的流程图，包含 current 为空、idle、阻塞、队列空和重复选中当前进程的分支。说明 need_resched 何时设置、何时清除，以及如何接入新的调度类。

## 2. Round Robin

**Spec**　先进先出，队尾入队、队首选择，最多连续执行 5 tick 后请求调度。运行进程与就绪队列成员互斥。

**Prompt**

> 阅读 `kern/schedule/sched.c` 中 schedule 与 wakeup_proc 的调用顺序。在 `default_sched.c` 的 lab6 function2 位置实现 RR_init、RR_enqueue、RR_dequeue、RR_pick_next、RR_proc_tick，并把五个回调绑定到名称为 RR_scheduler 的 default_sched_class。
>
> 初始化空循环双链表、计数和 MAX_TIME_SLICE。入队前断言 rq 为空且 run_link 自环，用 list_add_before 插入哨兵之前，更新归属和计数。只在时间片非正或超过上限时补满。出队前检查归属、链接和计数，用 list_del_init 恢复自环并同步计数。空队列返回 NULL，否则用 list_next 和 le2proc 查看队首，出队交给框架。时钟只递减正时间片，到零设置 need_resched，保留已有调度请求。检查外层如何过滤 idleproc。用空队列、两个任务轮转、提前让出和时间片耗尽解释边界行为，并用 make grade 和 priority 复核。

## 3. Stride Scheduling

**Spec**　堆根对应累计 stride 最小的进程。每次选择只增加一次步长，框架随即摘除被选节点。持续竞争且用满时间片的任务长期调度次数与权重成比例。

**Prompt**

> 对照 `sched.h`、`proc.h`、`libs/skew_heap.h` 和 `tools/test_lab6.c`，在 `kern/schedule/default_sched_stride.c` 的 lab6 function3 位置实现 proc_stride_comp_f、stride_init、stride_enqueue、stride_dequeue、stride_pick_next 和 stride_proc_tick。导出名为 stride_scheduler 的 stride_sched_class。保留 RR 和已有挑战算法，在 sched_init 中默认选择 Stride，通过 SCHED_RR 可切回 RR。普通启动运行 priority，保留显式 TEST 入口。
>
> 用 le2proc 从堆节点取回 PCB。先作 uint32_t 模减法，再把差解释为 int32_t，比较函数只返回 -1、0 或 1。选择 BIG_STRIDE 为 0x7fffffffU，说明差值小于半个模空间的条件。空堆返回 NULL，非空时只更新根的累计值，步长为 BIG_STRIDE 除以权重。权重为 0 按 1 处理，除法结果最少为 1。说明 pick_next 后必须立即 dequeue 的原因。
>
> 初始化空链表、堆根、计数和时间片上限。入队保留有效的剩余时间片和历史 stride，检查重复入队，保存 skew_heap_insert 返回的新根。出队检查归属和数量，保存 skew_heap_remove 返回的新根并清空节点链接。两条路径同步更新 rq 和 proc_num。每个 tick 扣一次时间片，耗尽只请求重调度。不要修改评分脚本。验证空堆、回绕、零与极大权重、出队后重入和多轮比例，并比较 QEMU 上 RR 与 Stride 的工作量。

## Challenge 1　FIFO、SJF 和 HRRN

**Spec**　三种非抢占策略共用队列，在相同输入下统计平均等待、平均周转与最长等待时间。

**Prompt**

> 在统一调度类接口下实现 FIFO、SJF 与 HRRN，复用链表操作，时钟不强制抢占。通过带预计运行时间的 fork 在首次唤醒前填入估计值。SJF 选估计最短者，HRRN 记录入队 tick，通过 64 位交叉乘法比较等待时间与估计服务时间的比值。遇到平局保持进入队列的先后次序。用独立的构建目标运行 schedbench，覆盖长任务先到、等长、估计错误和错峰到达。记录实际到达、首次运行和结束时间，断言调度顺序，解释误差如何改变结论。

## Challenge 2　简化 CFS

**Spec**　按实际运行的 tick 计费，权重越大，单位 tick 的虚拟运行时间增量越小。默认构建保持 Stride。

**Prompt**

> 在 SCHED_CFS 编译开关下为单核运行队列实现简化 CFS。每个进程使用 64 位 vruntime，按 vruntime 升序入队，同值保持先到先服务。以单队列 min_vruntime 限制新建或重新唤醒任务的初值。每个运行 tick 累加 2^32 除以有效权重，最低权重为 1。若队首已追平或落后于当前任务的累计虚拟时间，或者达到最大时间片，设置 need_resched。复用链表出队操作，用 priority 比较与 Stride 的计费差别，说明简化模型的局限。
