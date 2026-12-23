#include <defs.h>
#include <list.h>
#include <proc.h>
#include <assert.h>
#include <default_sched.h>

//lab6 function2 2412854 时间片轮转调度
static void
RR_init(struct run_queue *rq)
{
    list_init(&rq->run_list);
    rq->proc_num = 0;
    rq->max_time_slice = MAX_TIME_SLICE;
}

static void
RR_enqueue(struct run_queue *rq, struct proc_struct *proc)
{
    // 调度框架已过滤 idleproc。入队前检查归属和链表节点，防止重复挂链。
    assert(proc->rq == NULL && list_empty(&proc->run_link));

    // 主动让出 CPU 或阻塞后仍可使用剩余时间片，仅在耗尽或无效时重置。
    if (proc->time_slice <= 0 || proc->time_slice > rq->max_time_slice)
    {
        proc->time_slice = rq->max_time_slice;
    }

    // 循环链表的表头前就是队尾，新入队的进程排在所有等待者之后。
    list_add_before(&rq->run_list, &proc->run_link);
    proc->rq = rq;
    rq->proc_num++;
}

static void
RR_dequeue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(proc->rq == rq && !list_empty(&proc->run_link));
    assert(rq->proc_num > 0);

    // 摘除节点并恢复自环，便于下次入队时检查。
    list_del_init(&proc->run_link);
    proc->rq = NULL;
    rq->proc_num--;
}

static struct proc_struct *
RR_pick_next(struct run_queue *rq)
{
    // 这里只查看队首，由 schedule() 统一出队或在空队列时运行 idleproc。
    if (list_empty(&rq->run_list))
    {
        return NULL;
    }
    return le2proc(list_next(&rq->run_list), run_link);
}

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

struct sched_class default_sched_class = {
    .name = "RR_scheduler",
    .init = RR_init,
    .enqueue = RR_enqueue,
    .dequeue = RR_dequeue,
    .pick_next = RR_pick_next,
    .proc_tick = RR_proc_tick,
};
