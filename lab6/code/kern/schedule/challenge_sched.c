#include <assert.h>
#include <clock.h>
#include <proc.h>
#include <sched.h>

static void
list_sched_init(struct run_queue *rq)
{
    list_init(&rq->run_list);
    rq->proc_num = 0;
}

static void
list_sched_enqueue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(proc->rq == NULL && list_empty(&proc->run_link));
    list_add_before(&rq->run_list, &proc->run_link);
    proc->rq = rq;
    rq->proc_num++;
}

static void
list_sched_dequeue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(proc->rq == rq && !list_empty(&proc->run_link));
    list_del_init(&proc->run_link);
    proc->rq = NULL;
    rq->proc_num--;
}

static struct proc_struct *
fifo_pick_next(struct run_queue *rq)
{
    if (list_empty(&rq->run_list))
    {
        return NULL;
    }
    return le2proc(list_next(&rq->run_list), run_link);
}

static struct proc_struct *
sjf_pick_next(struct run_queue *rq)
{
    struct proc_struct *shortest = NULL;
    list_entry_t *head = &rq->run_list;
    for (list_entry_t *entry = list_next(head); entry != head; entry = list_next(entry))
    {
        struct proc_struct *candidate = le2proc(entry, run_link);
        // The first process with this burst wins, preserving FIFO ties.
        if (shortest == NULL || candidate->sched_burst_ms < shortest->sched_burst_ms)
        {
            shortest = candidate;
        }
    }
    return shortest;
}

static void
hrrn_enqueue(struct run_queue *rq, struct proc_struct *proc)
{
    proc->hrrn_ready_tick = (uint32_t)ticks;
    list_sched_enqueue(rq, proc);
}

static struct proc_struct *
hrrn_pick_next(struct run_queue *rq)
{
    struct proc_struct *best = NULL;
    uint32_t best_wait = 0;
    uint32_t now = (uint32_t)ticks;
    list_entry_t *head = &rq->run_list;
    for (list_entry_t *entry = list_next(head); entry != head; entry = list_next(entry))
    {
        struct proc_struct *candidate = le2proc(entry, run_link);
        uint32_t wait = now - candidate->hrrn_ready_tick;
        // Compare 1 + wait / burst by cross multiplication. Equal ratios keep FIFO order.
        if (best == NULL ||
            (uint64_t)wait * best->sched_burst_ms > (uint64_t)best_wait * candidate->sched_burst_ms)
        {
            best = candidate;
            best_wait = wait;
        }
    }
    return best;
}

static void
nonpreemptive_tick(struct run_queue *rq, struct proc_struct *proc)
{
    // The running process holds the CPU until it blocks, yields or exits.
    (void)rq;
    (void)proc;
}

struct sched_class fifo_sched_class = {
    .name = "FIFO",
    .init = list_sched_init,
    .enqueue = list_sched_enqueue,
    .dequeue = list_sched_dequeue,
    .pick_next = fifo_pick_next,
    .proc_tick = nonpreemptive_tick,
};

struct sched_class sjf_sched_class = {
    .name = "SJF",
    .init = list_sched_init,
    .enqueue = list_sched_enqueue,
    .dequeue = list_sched_dequeue,
    .pick_next = sjf_pick_next,
    .proc_tick = nonpreemptive_tick,
};

struct sched_class hrrn_sched_class = {
    .name = "HRRN",
    .init = list_sched_init,
    .enqueue = hrrn_enqueue,
    .dequeue = list_sched_dequeue,
    .pick_next = hrrn_pick_next,
    .proc_tick = nonpreemptive_tick,
};
