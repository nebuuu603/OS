
## 1.1 创建进程

**Prompt**
```
阅读 `kern/process/proc.h`、`libs/list.h` 和 `libs/skew_heap.h`。在 `kern/process/proc.c` 的 lab6 function1-1 标记下补全 `alloc_proc()`。

RELY:kern/process/proc.h 中的 struct proc_struct,kern/schedule/sched.h 中的 struct run_queue 以及list里的类和函数

GUARANTEE:完成alloc_proc函数编写,并补全相关内容

SPECIFICATION:保留原有内存分配、失败处理及 Lab 2–5 初始化。在成功分支令 rq 为空，初始化 run_link 为自环，time_slice 为 0，用 skew_heap_init 清空 lab6_run_pool，lab6_stride 置 0，lab6_priority 置 1。创建时不入队。检查普通 fork、内核线程和 idle 是否经过同一条初始化路径，说明哪一步才允许新进程入队。
```

## 1.2 时钟中断

**Prompt**
```
 在 `kern/trap/trap.c` 的 lab6 function1-2 处更新 interrupt_handler
 
 RELY:保留中断号解析和其他中断分支。IRQ_S_TIMER 分支先重设下次事件，再递增 ticks，current 非空时调用 sched_class_proc_tick(current)
 
 GUARANTEE:补全interrupt_handler函数

 SPECIFICATION:不要在中断分支内直接切换进程。沿 trap 的返回路径检查用户态抢占和内核态延迟调度。用 priority 验证超过 2 秒的运行，检查旧计时测试是否提前结束。把正常结束条件放在 init 完成所有子进程回收且内存检查通过之后，保留固件返回的兜底逻辑
```

## 2. Round Robin

**Prompt**
```
 [PROMPT]阅读 `kern/schedule/sched.c` 中 schedule 与 wakeup_proc 的调用顺序。在 `default_sched.c` 的 lab6 function2 位置实现 RR_init、RR_enqueue、RR_dequeue、RR_pick_next、RR_proc_tick. 整个功能模块的具体功能为：生成的实现应完整处理运行队列初始化、可运行进程入队和出队、下一进程选择，以及时钟中断到来后的时间片更新和重新调度标记。RR_init负责初始化运行队列，RR_enqueue和RR_dequeue负责维护可运行进程，RR_pick_next负责选择队首进程，RR_proc_tick负责消耗当前进程的时间片。实现完成后还需要定义default_sched_class，将这些函数接入统一调度框架
 
 [RELY]sched.h中的struct sched_class和struct run_queue、proc.h中的struct proc_struct，并使用list_init()、list_add_before()、list_del_init()、list_next()、list_empty()、le2proc()和assert()等已有接口。run_list、proc_num、max_time_slice、run_link、rq、time_slice和need_resched等字段共同记录 RR 调度过程中的状态

 [GUARANTEE]实现static void RR_init(struct run_queue *rq);
static void RR_enqueue(struct run_queue *rq, struct proc_struct *proc);
static void RR_dequeue(struct run_queue *rq, struct proc_struct *proc);
static struct proc_struct *RR_pick_next(struct run_queue *rq);
static void RR_proc_tick(struct run_queue *rq, struct proc_struct *proc);

 
 [SPECIFICATION]实现时应正确维护运行队列、进程所属队列、进程数量和时间片等状态，并使用框架提供的链表、进程转换宏和断言等机制。需要妥善处理空队列、重复入队、时间片无效或耗尽以及空闲进程等边界情况；修改队列时，run_link、rq和proc_num必须保持一致，时间片耗尽时还应正确设置need_resched。最终生成的代码应能够正常编译并通过make grade测试
```

## 3. Stride Scheduling

**Prompt**
```
PROMPT:在kern/schedule/default_sched_stride.c中标有//lab6 function3 YOUR CODE的位置生成完整的 Stride 调度模块,具体功能为：proc_stride_comp_f负责比较两个进程的 stride，stride_init负责初始化运行队列，stride_enqueue和stride_dequeue负责维护可运行进程，stride_pick_next负责选择当前 stride 最小的进程并更新其 stride，stride_proc_tick负责更新时间片和重新调度标记。实现完成后还需要定义stride_sched_class，将这些函数接入现有调度框架

RELY:sched.h中的struct sched_class和struct run_queue、proc.h中的struct proc_struct，以及skew_heap_insert()、skew_heap_remove()、skew_heap_init()、le2proc()和assert()等已有接口。lab6_run_pool、lab6_stride、lab6_priority、time_slice、need_resched和BIG_STRIDE共同决定 Stride 调度器的队列组织与调度结果

GUARANTEE:实现static int proc_stride_comp_f(void *a, void *b);
static void stride_init(struct run_queue *rq);
static void stride_enqueue(struct run_queue *rq, struct proc_struct *proc);
static void stride_dequeue(struct run_queue *rq, struct proc_struct *proc);
static struct proc_struct *stride_pick_next(struct run_queue *rq);
static void stride_proc_tick(struct run_queue *rq, struct proc_struct *proc);

SPECIFICATION:生成的实现应根据进程优先级维护 stride 和步长，并正确处理无符号整数溢出、优先级为零、空运行队列、时间片耗尽和运行队列状态同步等情况。使用斜堆时，应保持lab6_run_pool、rq和proc_num等状态一致；选择进程后，应按照优先级更新其 stride。完成后需要通过编译和运行测试，结合priority.c观察不同优先级进程获得的 CPU 时间是否大致符合优先级比例. Stride 调度器通过stride_sched_class提供初始化、入队、出队、选择下一进程和处理时钟节拍五项操作。stride_pick_next应返回当前 stride 最小的可运行进程，运行队列为空时返回NULL；其余接口应正确维护进程时间片及运行队列状态

```
## Challenge 1　FIFO、SJF 和 HRRN

**Prompt**
```
PROMPT:在 kern/schedule/challenge_sched.c 中实现完整的 FIFO、SJF 和 HRRN 调度模块。FIFO 按进程入队顺序选择进程，SJF 优先选择预计 CPU 运行时间最短的进程，HRRN 根据等待时间和预计运行时间计算响应比，选择响应比最高的进程。三种算法均采用非抢占式调度，并通过统一的调度类接口接入现有调度框架。同时设计测试用例，定量分析不同调度算法的性能差异及适用范围。

RELY:sched.h 中的 struct sched_class 和 struct run_queue、proc.h 中的 struct proc_struct，以及 list_init()、list_add_before()、list_del_init()、list_next()、list_empty()、le2proc() 和 assert() 等已有接口。复用现有的进程创建、时钟中断和系统调用机制，通过 sched_burst_ms 记录预计运行时间，hrrn_ready_tick 记录进程入队时刻。

GUARANTEE:三个算法类接口保持一致fifo_sched_class、sjf_sched_class 和 hrrn_sched_class。在 user/schedbench.c 中实现统一的测试程序，并通过 make challenge-fifo、make challenge-sjf 和 make challenge-hrrn 分别编译和运行三种调度算法。

SPECIFICATION:正确维护 run_link、rq 和 proc_num 等运行队列状态，妥善处理空队列、重复入队、预计运行时间为零和选择依据相同等边界情况。SJF 在预计运行时间相同时保持 FIFO 顺序，HRRN 使用整数交叉乘法比较响应比，避免浮点运算。测试程序应覆盖长作业先到、等长作业、运行时间估计不准确和错峰到达四种场景，记录各进程的到达时间、首次运行时间和完成时间，计算平均等待时间、平均周转时间及最大等待时间
```
