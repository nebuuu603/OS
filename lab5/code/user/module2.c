#include <ulib.h>
#include <stdio.h>
#include <string.h>
#include <elf.h>
#include <unistd.h>
#include <error.h>

static volatile unsigned char bss_bytes[3 * 4096 + 13];
static volatile unsigned int data_word = 0x12345678;

// 跨越原先常见的四页预分配边界，验证整个可用用户栈均已建立。
static __noinline void check_stack(int depth)
{
    volatile unsigned char buffer[4096];
    buffer[0] = (unsigned char)depth;
    buffer[4095] = (unsigned char)(depth + 1);
    yield();
    if (depth > 0) { check_stack(depth - 1); }
    assert(buffer[0] == depth && buffer[4095] == depth + 1);
}

static int exec_image(const char *name, unsigned char *binary, size_t size)
{
    size_t len = strlen(name);
    register uintptr_t a0 asm("a0") = SYS_exec;
    register uintptr_t a1 asm("a1") = (uintptr_t)name;
    register uintptr_t a2 asm("a2") = len;
    register uintptr_t a3 asm("a3") = (uintptr_t)binary;
    register uintptr_t a4 asm("a4") = size;
    asm volatile("ecall" : "+r"(a0) : "r"(a1), "r"(a2), "r"(a3), "r"(a4) : "memory");
    return (int)a0;
}

static struct {
    struct elfhdr elf;
    struct proghdr ph;
    uint32_t code[128];
} replacement;

int main(void)
{
    for (size_t i = 0; i < sizeof(bss_bytes); i++) { assert(bss_bytes[i] == 0); }
    assert(data_word == 0x12345678);
    bss_bytes[sizeof(bss_bytes) - 1] = 0x5a;
    check_stack(8);
    assert(bss_bytes[sizeof(bss_bytes) - 1] == 0x5a);
    assert(exec_image("bad-pointer", (unsigned char *)0x1000, 64) == -E_INVAL);
    assert(getpid() == 2);
    cprintf("[Module B] user BSS data deep stack and invalid exec PASS\n");

    // 构造仅含 putc/exit 的小 ELF；它位于旧用户地址空间中，exec 必须先复制。
    replacement.elf.e_magic = ELF_MAGIC;
    replacement.elf.e_elf[0] = 2;
    replacement.elf.e_elf[1] = replacement.elf.e_elf[2] = 1;
    replacement.elf.e_type = 2;
    replacement.elf.e_machine = 243;
    replacement.elf.e_version = 1;
    replacement.elf.e_ehsize = sizeof(struct elfhdr);
    replacement.elf.e_phoff = sizeof(struct elfhdr);
    replacement.elf.e_phentsize = sizeof(struct proghdr);
    replacement.elf.e_phnum = 1;
    replacement.elf.e_entry = replacement.ph.p_va = 0x1000000;
    replacement.ph.p_type = ELF_PT_LOAD;
    replacement.ph.p_flags = ELF_PF_R | ELF_PF_X;
    replacement.ph.p_offset = offsetof(typeof(replacement), code);
    replacement.ph.p_align = 4;
    const char *message = "[Module B] user exec replacement PASS\n";
    size_t n = 0;
    for (const char *s = message; *s != '\0'; s++)
    {
        // addi a0, zero, SYS_putc; addi a1, zero, 字符; ecall。
        replacement.code[n++] = (SYS_putc << 20) | (10 << 7) | 0x13;
        replacement.code[n++] = ((uint32_t)*s << 20) | (11 << 7) | 0x13;
        replacement.code[n++] = 0x00000073;
    }
    replacement.code[n++] = (SYS_exit << 20) | (10 << 7) | 0x13;
    replacement.code[n++] = (11 << 7) | 0x13;
    replacement.code[n++] = 0x00000073;
    replacement.code[n++] = 0x0000006f;
    assert(n <= sizeof(replacement.code) / sizeof(replacement.code[0]));
    replacement.ph.p_filesz = replacement.ph.p_memsz = n * sizeof(uint32_t);
    int ret = exec_image("replacement", (unsigned char *)&replacement, sizeof(replacement));
    panic("exec returned to the old image: %d", ret);
}
