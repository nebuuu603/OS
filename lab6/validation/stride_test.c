// Host-side regression tests linked with the actual kernel scheduling class.
#include <assert.h>
#include <default_sched.h>
#include <proc.h>

extern int printf(const char *, ...);
extern void __noreturn exit(int);

void __panic(const char *file, int line, const char *fmt, ...)
{
    printf("Assertion failed at %s:%d\n", file, line);
    exit(1);
}

static struct sched_class *const stride = &stride_sched_class;

static struct proc_struct *
dispatch(struct run_queue *rq)
{
    struct proc_struct *p = stride->pick_next(rq);
    assert(p != NULL && p->rq == rq);
    stride->dequeue(rq, p);
    assert(p->rq == NULL && p->lab6_run_pool.parent == NULL);
    assert(p->lab6_run_pool.left == NULL && p->lab6_run_pool.right == NULL);
    return p;
}

int main(void)
{
    struct run_queue rq = {0};
    stride->init(&rq);
    assert(stride->pick_next(&rq) == NULL && rq.proc_num == 0);

    struct proc_struct a = {.lab6_stride = 0xfffffff0U, .time_slice = -1};
    struct proc_struct b = {.lab6_stride = 8, .lab6_priority = 0xffffffffU, .time_slice = 2};
    stride->enqueue(&rq, &a);
    stride->enqueue(&rq, &b);
    assert(a.time_slice == MAX_TIME_SLICE && b.time_slice == 2);
    assert(dispatch(&rq) == &a && a.lab6_stride == 0x7fffffefU);
    stride->enqueue(&rq, &a);
    assert(dispatch(&rq) == &b && b.lab6_stride == 9);
    stride->proc_tick(&rq, &b);
    assert(!b.need_resched && b.time_slice == 1);
    stride->proc_tick(&rq, &b);
    stride->proc_tick(&rq, &b);
    assert(b.need_resched && b.time_slice == 0);
    assert(dispatch(&rq) == &a && rq.lab6_run_pool == NULL && rq.proc_num == 0);

    // Compare dispatch counts over many uint32_t wraps, independent of QEMU speed.
    struct proc_struct jobs[5] = {0};
    int counts[5] = {0};
    for (int i = 0; i < 5; i++)
    {
        jobs[i].lab6_priority = i + 1;
        stride->enqueue(&rq, &jobs[i]);
    }
    for (int i = 0; i < 15000; i++)
    {
        struct proc_struct *p = dispatch(&rq);
        counts[p - jobs]++;
        stride->enqueue(&rq, p);
        assert(rq.proc_num == 5);
    }
    for (int i = 0; i < 5; i++)
    {
        assert(counts[i] == (i + 1) * 1000);
        stride->dequeue(&rq, &jobs[i]);
    }
    assert(rq.proc_num == 0 && stride->pick_next(&rq) == NULL);
    printf("Stride edge cases passed. Dispatch counts: %d %d %d %d %d\n",
           counts[0], counts[1], counts[2], counts[3], counts[4]);
    return 0;
}
