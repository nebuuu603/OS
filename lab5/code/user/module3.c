#include <ulib.h>
#include <stdio.h>

static volatile unsigned char data[8192] = {17};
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
    return 0;
}
