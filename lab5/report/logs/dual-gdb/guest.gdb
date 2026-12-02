set pagination off
set confirm off
set architecture riscv:rv64
add-symbol-file obj/__user_exit.out
target remote 127.0.0.1:23453
hbreak *0x800104 if $a0 == 2
continue
printf "GUEST ECALL pc=0x%lx a0=%lu sp=0x%lx\n", $pc, $a0, $sp
set $user_sp = $sp
disable 1
hbreak do_fork
continue
printf "GUEST FORK epc=0x%lx a0=%lu cause=%lu spp=%lu\n", tf->epc, tf->gpr.a0, tf->cause, (tf->status >> 8) & 1
disable 2
hbreak *0xffffffffc0200f4c if $sp == $user_sp
continue
printf "GUEST PARENT pid=%d a0=%lu sp=0x%lx\n", current->pid, $a0, $sp
set $child_pid = $a0
condition 3 $sp == $user_sp && $a0 == 0 && current->pid == $child_pid
continue
printf "GUEST CHILD pid=%d a0=%lu sp=0x%lx\n", current->pid, $a0, $sp
detach
