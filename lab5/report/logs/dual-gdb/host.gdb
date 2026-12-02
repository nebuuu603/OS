set pagination off
set breakpoint pending off
set disable-randomization off
break riscv_cpu_do_interrupt if cs->exception_index == 8 && ((RISCVCPU *)cs)->env.pc == 0x800104 && ((RISCVCPU *)cs)->env.gpr[10] == 2
commands
silent
set $state = &((RISCVCPU *)cs)->env
printf "HOST ECALL pc=0x%lx priv=%d cause=%d delegated=%lu\n", $state->pc, $state->priv, cs->exception_index, ($state->medeleg >> 8) & 1
continue
end
break helper_sret if env->sepc == 0x800108
commands
silent
printf "HOST SRET sepc=0x%lx priv=%d spp=%lu a0=%lu\n", env->sepc, env->priv, (env->mstatus >> 8) & 1, env->gpr[10]
continue
end
run
