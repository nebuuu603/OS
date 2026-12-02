#include <ulib.h>
#include <stdio.h>
#include <error.h>

static volatile unsigned char data[8192] = {17};
static const unsigned char read_only[] = "read-only";
static int status_slot = -1;

static void check_copyout_and_readonly(void)
{
    int keeper = fork();
    assert(keeper >= 0);
    if (keeper == 0)
    {
        for (;;)
            yield();
    }
    int writer = fork();
    assert(writer >= 0);
    if (writer == 0)
    {
        // Force a real user store to the ELF's read-only data.
        asm volatile("sb zero, 0(%0)" :: "r"(read_only) : "memory");
        exit(99);
    }
    // keeper still maps this data page, so the kernel must split it on copyout.
    assert(waitpid(writer, &status_slot) == 0 && status_slot == -E_FAULT);
    assert(kill(keeper) == 0 && waitpid(keeper, &status_slot) == 0);
    assert(status_slot == -E_KILLED);
    cprintf("module3 COW copyout and read-only fault PASS\n");
}

int main(void)
{
    volatile int local = 23;
    data[4096] = 31;
    int pid = fork();
    assert(pid >= 0);
    if (pid == 0)
    {
        assert(local == 23 && data[0] == 17 && data[4096] == 31);
        local = 99; data[0] = 77; data[4096] = 88;
        int grandchild = fork();
        assert(grandchild >= 0);
        if (grandchild == 0)
        {
            assert(local == 99 && data[4096] == 88);
            data[4096] = 1;
            exit(42);
        }
        int code = -1;
        assert(waitpid(grandchild, &code) == 0 && code == 42);
        assert(data[4096] == 88);
        exit(37);
    }
    int code = -1;
    assert(waitpid(pid, &code) == 0 && code == 37);
    assert(local == 23 && data[0] == 17 && data[4096] == 31);
    cprintf("module3 isolation and nested fork PASS\n");
    check_copyout_and_readonly();
    return 0;
}
