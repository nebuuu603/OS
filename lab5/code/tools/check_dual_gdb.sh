#!/usr/bin/env bash
set -euo pipefail

if [[ $# != 2 ]]; then
    printf 'Usage: bash %s QEMU_4_1_1_WITH_DEBUG_SYMBOLS LOG_DIRECTORY\n' "$0" >&2
    exit 2
fi
qemu=$(realpath "$1")
mkdir -p "$2"
logs=$(realpath "$2")
source_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
work=$(mktemp -d)
host_pid=
cleanup() {
    if [[ -n "$host_pid" ]]; then
        kill "$host_pid" 2>/dev/null || true
        wait "$host_pid" 2>/dev/null || true
    fi
    rm -r -- "$work"
}
trap cleanup EXIT

tar -C "$source_dir" --exclude=./bin --exclude=./obj -cf - . | tar -C "$work" -xf -
cd "$work"
"$qemu" --version > "$logs/qemu-version.log"
grep -q '^QEMU emulator version 4\.1\.1$' "$logs/qemu-version.log"
make -j2 build-exit > "$logs/build.log" 2>&1
ecall=$(riscv64-unknown-elf-objdump -d obj/__user_exit.out | awk '$NF == "ecall" && !seen++ {sub(/:$/, "", $1); print "0x" $1}')
sret=$(riscv64-unknown-elf-objdump --disassemble=__trapret bin/kernel | awk '$NF == "sret" && !seen++ {sub(/:$/, "", $1); print "0x" $1}')
# Older objdump can end a function at the next assembled label.
if [[ -z "$sret" ]]; then
    sret=$(riscv64-unknown-elf-objdump -d bin/kernel | awk '$NF == "sret" && !seen++ {sub(/:$/, "", $1); print "0x" $1}')
fi
[[ -n "$ecall" && -n "$sret" ]]
next_pc=$(printf '0x%x' "$((ecall + 4))")
port=${LAB5_GDB_PORT:-23453}

host_commands() {
    printf '%s\n' 'set pagination off' 'set breakpoint pending off' 'set disable-randomization off'
    printf 'break riscv_cpu_do_interrupt if cs->exception_index == 8 && ((RISCVCPU *)cs)->env.pc == %s && ((RISCVCPU *)cs)->env.gpr[10] == 2\n' "$ecall"
    printf '%s\n' 'commands' 'silent' 'set $state = &((RISCVCPU *)cs)->env'
    printf '%s\n' 'printf "HOST ECALL pc=0x%lx priv=%d cause=%d delegated=%lu\n", $state->pc, $state->priv, cs->exception_index, ($state->medeleg >> 8) & 1' 'continue' 'end'
    printf 'break helper_sret if env->sepc == %s\n' "$next_pc"
    printf '%s\n' 'commands' 'silent' 'printf "HOST SRET sepc=0x%lx priv=%d spp=%lu a0=%lu\n", env->sepc, env->priv, (env->mstatus >> 8) & 1, env->gpr[10]' 'continue' 'end' 'run'
}

guest_commands() {
    printf '%s\n' 'set pagination off' 'set confirm off' 'set architecture riscv:rv64' 'add-symbol-file obj/__user_exit.out'
    printf 'target remote 127.0.0.1:%s\n' "$port"
    printf 'hbreak *%s if $a0 == 2\n' "$ecall"
    printf '%s\n' 'continue' 'printf "GUEST ECALL pc=0x%lx a0=%lu sp=0x%lx\n", $pc, $a0, $sp' 'set $user_sp = $sp' 'disable 1'
    printf '%s\n' 'hbreak do_fork' 'continue' 'printf "GUEST FORK epc=0x%lx a0=%lu cause=%lu spp=%lu\n", tf->epc, tf->gpr.a0, tf->cause, (tf->status >> 8) & 1' 'disable 2'
    printf 'hbreak *%s if $sp == $user_sp\n' "$sret"
    printf '%s\n' 'continue' 'printf "GUEST PARENT pid=%d a0=%lu sp=0x%lx\n", current->pid, $a0, $sp' 'set $child_pid = $a0'
    printf '%s\n' 'condition 3 $sp == $user_sp && $a0 == 0 && current->pid == $child_pid' 'continue'
    printf '%s\n' 'printf "GUEST CHILD pid=%d a0=%lu sp=0x%lx\n", current->pid, $a0, $sp' 'detach'
}

host_commands > host.gdb
guest_commands > guest.gdb
cp host.gdb guest.gdb "$logs/"
timeout -k 2s 50s gdb -q -nx -batch -x host.gdb --args "$qemu" -machine virt -nographic \
    -bios default -kernel bin/ucore.img -serial "file:$logs/serial.log" -monitor none \
    -gdb "tcp:127.0.0.1:$port" -S -d in_asm -D "$work/tcg.log" > "$logs/host-gdb.log" 2>&1 &
host_pid=$!
for _ in {1..50}; do
    if ss -H -ltn "sport = :$port" | grep -q .; then
        break
    fi
    if ! kill -0 "$host_pid" 2>/dev/null; then
        tail -30 "$logs/host-gdb.log" >&2
        exit 1
    fi
    sleep 0.1
done
timeout -k 2s 35s gdb-multiarch -q -nx -batch bin/kernel -x guest.gdb > "$logs/guest-gdb.log" 2>&1 || {
    tail -n 25 "$logs/guest-gdb.log" "$logs/host-gdb.log" >&2
    exit 1
}
wait "$host_pid"
host_pid=

grep -Eq '^HOST ECALL .*priv=0 cause=8 delegated=1$' "$logs/host-gdb.log"
grep -Eq '^HOST SRET .*priv=1 spp=0 a0=[1-9][0-9]*$' "$logs/host-gdb.log"
grep -Eq '^HOST SRET .*priv=1 spp=0 a0=0$' "$logs/host-gdb.log"
grep -Fq "GUEST FORK epc=$next_pc a0=2 cause=8 spp=0" "$logs/guest-gdb.log"
grep -Eq '^GUEST PARENT pid=[0-9]+ a0=[1-9][0-9]* ' "$logs/guest-gdb.log"
grep -Eq '^GUEST CHILD pid=[0-9]+ a0=0 ' "$logs/guest-gdb.log"
grep -Fq 'init check memory pass.' "$logs/serial.log"
grep -E "^0x0*${ecall#0x}:|^0x0*${sret#0x}:" "$work/tcg.log" > "$logs/tcg-instructions.log"
printf 'Host and guest GDB checks passed. Logs: %s\n' "$logs"
