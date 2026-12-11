#include <defs.h>
#include <stdio.h>
#include <syscall.h>
#include <ulib.h>

#define JOB_COUNT 3

struct workload {
    const char *name;
    unsigned int burst[JOB_COUNT];
    unsigned int estimate[JOB_COUNT];
    unsigned int sjf_order[JOB_COUNT];
    unsigned int hrrn_order[JOB_COUNT];
    unsigned int arrival_ms[JOB_COUNT];
};

static const struct workload workloads[] = {
    { "long-first", { 120, 30, 60 }, { 120, 30, 60 }, { 1, 2, 0 }, { 0, 1, 2 }, { 0, 0, 0 } },
    { "equal", { 60, 60, 60 }, { 60, 60, 60 }, { 0, 1, 2 }, { 0, 1, 2 }, { 0, 0, 0 } },
    { "inaccurate", { 30, 60, 120 }, { 120, 60, 30 }, { 2, 1, 0 }, { 0, 2, 1 }, { 0, 0, 0 } },
    { "staggered", { 120, 60, 30 }, { 120, 60, 30 }, { 2, 1, 0 }, { 1, 2, 0 }, { 0, 0, 80 } },
};

static void
run_workload(const struct workload *workload)
{
    int pids[JOB_COUNT];
    unsigned int arrival[JOB_COUNT], start[JOB_COUNT];
    unsigned int wait_sum = 0, turnaround_sum = 0, max_wait = 0;
    unsigned int origin = gettime_msec();

    for (unsigned int i = 0; i < JOB_COUNT; i++)
    {
        // Release jobs at their configured offsets while the parent holds the CPU.
        do
        {
            arrival[i] = gettime_msec() - origin;
        } while (arrival[i] < workload->arrival_ms[i]);
        pids[i] = sys_fork_with_burst(workload->estimate[i]);
        assert(pids[i] >= 0);
        if (pids[i] == 0)
        {
            unsigned int first = gettime_msec() - origin;
            unsigned int finish;
            do
            {
                finish = gettime_msec() - origin;
            } while (finish - first < workload->burst[i]);
            // Return two batch-relative timestamps through waitpid().
            assert(first < 0x8000 && finish <= 0xffff);
            exit((int)((first << 16) | finish));
        }
    }

    for (unsigned int i = 0; i < JOB_COUNT; i++)
    {
        int status;
        assert(waitpid(pids[i], &status) == 0 && status >= 0);
        start[i] = (unsigned int)status >> 16;
        unsigned int finish = (unsigned int)status & 0xffff;
        assert(start[i] >= arrival[i] && finish - start[i] >= workload->burst[i]);
        unsigned int wait_ms = start[i] - arrival[i];
        unsigned int turnaround = finish - arrival[i];
        wait_sum += wait_ms;
        turnaround_sum += turnaround;
        if (wait_ms > max_wait)
        {
            max_wait = wait_ms;
        }
        cprintf("%s job=%u arrival=%u estimate=%u start=%u wait=%u turnaround=%u ms\n",
                workload->name, i, arrival[i], workload->estimate[i],
                start[i], wait_ms, turnaround);
    }

    for (unsigned int i = 1; i < JOB_COUNT; i++)
    {
#if defined(CHALLENGE_FIFO)
        assert(start[i - 1] < start[i]);
#elif defined(CHALLENGE_SJF)
        assert(start[workload->sjf_order[i - 1]] < start[workload->sjf_order[i]]);
#elif defined(CHALLENGE_HRRN)
        assert(start[workload->hrrn_order[i - 1]] < start[workload->hrrn_order[i]]);
#endif
    }
    cprintf("%s avg_wait=%u avg_turnaround=%u max_wait=%u ms\n",
            workload->name, wait_sum / JOB_COUNT, turnaround_sum / JOB_COUNT, max_wait);
}

int
main(void)
{
    for (unsigned int i = 0; i < sizeof(workloads) / sizeof(workloads[0]); i++)
    {
        run_workload(&workloads[i]);
    }
    cprintf("schedbench pass.\n");
    return 0;
}
