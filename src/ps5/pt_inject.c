/* pt_inject.c -- PTRACE_AUTHID + elfldr injector for SceShellUI (FW 14.00-14.42).
 * Adapted from ps5-payload-dev/elfldr & libonion_elfldr (John Törnblom, GPL-3.0). */
#include "pt_inject.h"
#include "log.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef HOST_TEST
int sc_pt_inject_elf(uint32_t pid, const uint8_t *elf, size_t elf_len) {
    (void)pid; (void)elf; (void)elf_len;
    return 0;
}
#else

#include <elf.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/ptrace.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <unistd.h>
#include <ps5/kernel.h>

#ifndef IPV6_2292PKTOPTIONS
#define IPV6_2292PKTOPTIONS 25
#endif

#define SC_PTRACE_AUTHID 0x4800000000010003ull
#define ROUND_PG(x) (((x) + (PAGE_SIZE - 1u)) & ~(PAGE_SIZE - 1u))
#define TRUNC_PG(x) ((x) & ~(PAGE_SIZE - 1u))
#define PFLAGS(x)   ((((x) & PF_R) ? PROT_READ  : 0) | \
                     (((x) & PF_W) ? PROT_WRITE : 0) | \
                     (((x) & PF_X) ? PROT_EXEC  : 0))

static uintptr_t pt_private_entry_rsp(uintptr_t interrupted_rsp) {
    return (interrupted_rsp & ~(uintptr_t)0xfu) - (uintptr_t)0x108u;
}

static int sys_ptrace(int request, pid_t pid, caddr_t addr, int data) {
    return (int)syscall(SYS_ptrace, request, pid, addr, data);
}

static intptr_t pt_resolve(pid_t pid, const char *nid) {
    intptr_t addr = kernel_dynlib_resolve(pid, 0x1, nid);
    if (addr)
        return addr;
    return kernel_dynlib_resolve(pid, 0x2001, nid);
}

static int pt_attach(pid_t pid) {
    int status = 0;
    if (sys_ptrace(PT_ATTACH, pid, 0, 0) == -1)
        return -1;
    if (waitpid(pid, &status, WUNTRACED) == -1)
        return -1;
    if (!WIFSTOPPED(status)) {
        errno = ESRCH;
        return -1;
    }
    return 0;
}

static int pt_detach(pid_t pid) {
    return sys_ptrace(PT_DETACH, pid, 0, 0);
}

static int pt_step(pid_t pid) {
    int status = 0;
    if (sys_ptrace(PT_STEP, pid, (caddr_t)1, 0) != 0)
        return -1;
    if (waitpid(pid, &status, 0) < 0)
        return -1;
    return 0;
}

static int pt_copyin(pid_t pid, const void *buf, intptr_t addr, size_t len) {
    struct ptrace_io_desc iod = {
        .piod_op = PIOD_WRITE_D,
        .piod_offs = (void *)addr,
        .piod_addr = (void *)buf,
        .piod_len = len
    };
    return sys_ptrace(PT_IO, pid, (caddr_t)&iod, 0);
}

static int pt_copyout(pid_t pid, intptr_t addr, void *buf, size_t len) {
    struct ptrace_io_desc iod = {
        .piod_op = PIOD_READ_D,
        .piod_offs = (void *)addr,
        .piod_addr = buf,
        .piod_len = len
    };
    return sys_ptrace(PT_IO, pid, (caddr_t)&iod, 0);
}

static int pt_setint(pid_t pid, intptr_t addr, int val) {
    return pt_copyin(pid, &val, addr, sizeof(val));
}

static int pt_getint(pid_t pid, intptr_t addr) {
    int val = 0;
    pt_copyout(pid, addr, &val, sizeof(val));
    return val;
}

static int pt_setlong(pid_t pid, intptr_t addr, long val) {
    return pt_copyin(pid, &val, addr, sizeof(val));
}

static long pt_call(pid_t pid, intptr_t addr, ...) {
    struct reg jmp_reg, bak_reg;
    uintptr_t entry_rsp;
    va_list ap;

    if (sys_ptrace(PT_GETREGS, pid, (caddr_t)&bak_reg, 0) != 0)
        return -1;

    memcpy(&jmp_reg, &bak_reg, sizeof(jmp_reg));
    jmp_reg.r_rip = addr;
    entry_rsp = pt_private_entry_rsp((uintptr_t)bak_reg.r_rsp);
    jmp_reg.r_rsp = entry_rsp;

    va_start(ap, addr);
    jmp_reg.r_rdi = va_arg(ap, uint64_t);
    jmp_reg.r_rsi = va_arg(ap, uint64_t);
    jmp_reg.r_rdx = va_arg(ap, uint64_t);
    jmp_reg.r_rcx = va_arg(ap, uint64_t);
    jmp_reg.r_r8  = va_arg(ap, uint64_t);
    jmp_reg.r_r9  = va_arg(ap, uint64_t);
    va_end(ap);

    if (sys_ptrace(PT_SETREGS, pid, (caddr_t)&jmp_reg, 0) != 0)
        return -1;

    while ((uintptr_t)jmp_reg.r_rsp <= entry_rsp) {
        if (pt_step(pid) != 0)
            return -1;
        if (sys_ptrace(PT_GETREGS, pid, (caddr_t)&jmp_reg, 0) != 0)
            return -1;
    }

    if (sys_ptrace(PT_SETREGS, pid, (caddr_t)&bak_reg, 0) != 0)
        return -1;

    return jmp_reg.r_rax;
}

static long pt_call_int3(pid_t pid, intptr_t addr, uint64_t arg0) {
    struct reg jmp_reg, bak_reg;
    uintptr_t entry_rsp;
    int status = 0;

    if (sys_ptrace(PT_GETREGS, pid, (caddr_t)&bak_reg, 0) != 0)
        return -1;

    memcpy(&jmp_reg, &bak_reg, sizeof(jmp_reg));
    jmp_reg.r_rip = addr;
    entry_rsp = pt_private_entry_rsp((uintptr_t)bak_reg.r_rsp);
    jmp_reg.r_rsp = entry_rsp;
    jmp_reg.r_rdi = arg0;

    if (sys_ptrace(PT_SETREGS, pid, (caddr_t)&jmp_reg, 0) != 0)
        return -1;

    if (sys_ptrace(PT_CONTINUE, pid, (caddr_t)1, 0) != 0)
        return -1;

    if (waitpid(pid, &status, 0) == -1)
        return -1;
    if (!WIFSTOPPED(status) || WSTOPSIG(status) != SIGTRAP) {
        sc_log("ERR", "inject: unexpected stager status=0x%x", status);
        return -1;
    }

    if (sys_ptrace(PT_SETREGS, pid, (caddr_t)&bak_reg, 0) != 0)
        return -1;

    return 0;
}

static long pt_syscall(pid_t pid, int sysno, ...) {
    intptr_t addr = pt_resolve(pid, "HoLVWNanBBc");
    struct reg jmp_reg, bak_reg;
    uintptr_t entry_rsp;
    va_list ap;

    if (!addr)
        return -1;
    addr += 0xa;

    if (sys_ptrace(PT_GETREGS, pid, (caddr_t)&bak_reg, 0) != 0)
        return -1;

    memcpy(&jmp_reg, &bak_reg, sizeof(jmp_reg));
    jmp_reg.r_rip = addr;
    jmp_reg.r_rax = sysno;
    entry_rsp = pt_private_entry_rsp((uintptr_t)bak_reg.r_rsp);
    jmp_reg.r_rsp = entry_rsp;

    va_start(ap, sysno);
    jmp_reg.r_rdi = va_arg(ap, uint64_t);
    jmp_reg.r_rsi = va_arg(ap, uint64_t);
    jmp_reg.r_rdx = va_arg(ap, uint64_t);
    jmp_reg.r_r10 = va_arg(ap, uint64_t);
    jmp_reg.r_r8  = va_arg(ap, uint64_t);
    jmp_reg.r_r9  = va_arg(ap, uint64_t);
    va_end(ap);

    if (sys_ptrace(PT_SETREGS, pid, (caddr_t)&jmp_reg, 0) != 0)
        return -1;

    while ((uintptr_t)jmp_reg.r_rsp <= entry_rsp) {
        if (pt_step(pid) != 0)
            return -1;
        if (sys_ptrace(PT_GETREGS, pid, (caddr_t)&jmp_reg, 0) != 0)
            return -1;
    }

    if (sys_ptrace(PT_SETREGS, pid, (caddr_t)&bak_reg, 0) != 0)
        return -1;

    return jmp_reg.r_rax;
}

static intptr_t pt_mmap(pid_t pid, intptr_t addr, size_t len, int prot, int flags) {
    return pt_syscall(pid, SYS_mmap, (uint64_t)addr, (uint64_t)len, (uint64_t)prot,
                      (uint64_t)flags, (uint64_t)(int64_t)-1, 0ull);
}

static intptr_t elfldr_load_remote(pid_t pid, const uint8_t *elf, size_t elf_len) {
    const Elf64_Ehdr *ehdr;
    const Elf64_Phdr *phdr;
    const Elf64_Shdr *shdr;
    size_t min_vaddr = (size_t)-1, max_vaddr = 0, base_size;
    intptr_t base_addr;
    uint8_t *mirror;
    int i, err = 0;

    if (!elf || elf_len < sizeof(Elf64_Ehdr))
        return 0;
    ehdr = (const Elf64_Ehdr *)elf;
    if (ehdr->e_ident[0] != 0x7f || ehdr->e_ident[1] != 'E' ||
        ehdr->e_ident[2] != 'L'  || ehdr->e_ident[3] != 'F' ||
        ehdr->e_type != ET_DYN)
        return 0;

    phdr = (const Elf64_Phdr *)(elf + ehdr->e_phoff);
    shdr = (const Elf64_Shdr *)(elf + ehdr->e_shoff);

    for (i = 0; i < ehdr->e_phnum; i++) {
        if (phdr[i].p_type != PT_LOAD)
            continue;
        if (phdr[i].p_vaddr < min_vaddr)
            min_vaddr = phdr[i].p_vaddr;
        if (max_vaddr < phdr[i].p_vaddr + phdr[i].p_memsz)
            max_vaddr = phdr[i].p_vaddr + phdr[i].p_memsz;
    }
    if (max_vaddr <= min_vaddr)
        return 0;

    min_vaddr = TRUNC_PG(min_vaddr);
    max_vaddr = ROUND_PG(max_vaddr);
    base_size = max_vaddr - min_vaddr;

    mirror = (uint8_t *)calloc(1u, base_size);
    if (!mirror)
        return 0;

    base_addr = pt_mmap(pid, 0, base_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS);
    if (base_addr <= 0 || base_addr == -1) {
        free(mirror);
        return 0;
    }

    for (i = 0; i < ehdr->e_phnum; i++) {
        if (phdr[i].p_type == PT_LOAD && phdr[i].p_filesz > 0 &&
            phdr[i].p_offset + phdr[i].p_filesz <= elf_len) {
            memcpy(mirror + (phdr[i].p_vaddr - min_vaddr), elf + phdr[i].p_offset, phdr[i].p_filesz);
        }
    }

    for (i = 0; i < ehdr->e_shnum; i++) {
        if (shdr[i].sh_type == SHT_RELA) {
            const Elf64_Rela *rela = (const Elf64_Rela *)(elf + shdr[i].sh_offset);
            size_t cnt = shdr[i].sh_size / sizeof(Elf64_Rela);
            size_t j;
            for (j = 0u; j < cnt; j++) {
                if ((rela[j].r_info & 0xffffffffull) == R_X86_64_RELATIVE &&
                    rela[j].r_offset >= min_vaddr &&
                    (rela[j].r_offset - min_vaddr) + 8u <= base_size) {
                    intptr_t val = base_addr + (rela[j].r_addend - (intptr_t)min_vaddr);
                    memcpy(mirror + (rela[j].r_offset - min_vaddr), &val, sizeof(val));
                }
            }
        }
    }

    if (pt_copyin(pid, mirror, base_addr, base_size) != 0)
        err = 1;
    free(mirror);

    for (i = 0; i < ehdr->e_phnum && !err; i++) {
        if (phdr[i].p_type != PT_LOAD || phdr[i].p_memsz == 0)
            continue;
        if (phdr[i].p_flags & PF_X) {
            if (kernel_mprotect(pid, base_addr + (intptr_t)(phdr[i].p_vaddr - min_vaddr),
                                ROUND_PG(phdr[i].p_memsz), PFLAGS(phdr[i].p_flags)) != 0)
                err = 1;
        } else {
            if (pt_syscall(pid, SYS_mprotect, (uint64_t)(base_addr + (intptr_t)(phdr[i].p_vaddr - min_vaddr)),
                           (uint64_t)ROUND_PG(phdr[i].p_memsz),
                           (uint64_t)PFLAGS(phdr[i].p_flags), 0, 0, 0) != 0)
                err = 1;
        }
    }

    if (!err)
        pt_syscall(pid, SYS_msync, (uint64_t)base_addr, (uint64_t)base_size, (uint64_t)MS_SYNC, 0, 0, 0);

    if (err) {
        pt_syscall(pid, SYS_munmap, (uint64_t)base_addr, (uint64_t)base_size, 0, 0, 0, 0);
        return 0;
    }
    return base_addr + (intptr_t)(ehdr->e_entry - min_vaddr);
}

static intptr_t build_payload_args(pid_t pid) {
    intptr_t buf = pt_mmap(pid, 0, PAGE_SIZE, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE);
    int master_sock, victim_sock, pipe0, pipe1;
    intptr_t pipe_fn, getpid_fn, kpipe_addr;
    intptr_t args, rwpipe, rwpair, payloadout;

    if (buf <= 0 || buf == -1)
        return 0;

    master_sock = (int)pt_syscall(pid, SYS_socket, AF_INET6, SOCK_DGRAM, IPPROTO_UDP, 0, 0, 0);
    if (master_sock < 0) return 0;

    pt_setint(pid, buf + 0x00, 20);
    pt_setint(pid, buf + 0x04, IPPROTO_IPV6);
    pt_setint(pid, buf + 0x08, IPV6_TCLASS);
    pt_setint(pid, buf + 0x0c, 0);
    pt_setint(pid, buf + 0x10, 0);
    pt_setint(pid, buf + 0x14, 0);
    if (pt_syscall(pid, SYS_setsockopt, master_sock, IPPROTO_IPV6, IPV6_2292PKTOPTIONS, buf, 24, 0) != 0)
        return 0;

    victim_sock = (int)pt_syscall(pid, SYS_socket, AF_INET6, SOCK_DGRAM, IPPROTO_UDP, 0, 0, 0);
    if (victim_sock < 0) return 0;

    pt_setint(pid, buf + 0x00, 0);
    pt_setint(pid, buf + 0x04, 0);
    pt_setint(pid, buf + 0x08, 0);
    pt_setint(pid, buf + 0x0c, 0);
    pt_setint(pid, buf + 0x10, 0);
    if (pt_syscall(pid, SYS_setsockopt, victim_sock, IPPROTO_IPV6, IPV6_PKTINFO, buf, 20, 0) != 0)
        return 0;

    if (kernel_overlap_sockets(pid, master_sock, victim_sock) != 0)
        return 0;

    pipe_fn = pt_resolve(pid, "-Jp7F+pXxNg");
    if (!pipe_fn || pt_call(pid, pipe_fn, (uint64_t)buf) != 0)
        return 0;
    pipe0 = pt_getint(pid, buf);
    pipe1 = pt_getint(pid, buf + 4);

    args       = buf;
    rwpipe     = buf + 0x100;
    rwpair     = buf + 0x200;
    kpipe_addr = kernel_get_proc_file(pid, pipe0);
    payloadout = buf + 0x300;
    getpid_fn  = pt_resolve(pid, "HoLVWNanBBc");

    pt_setlong(pid, args + 0x00, getpid_fn);
    pt_setlong(pid, args + 0x08, rwpipe);
    pt_setlong(pid, args + 0x10, rwpair);
    pt_setlong(pid, args + 0x18, kpipe_addr);
    pt_setlong(pid, args + 0x20, KERNEL_ADDRESS_DATA_BASE);
    pt_setlong(pid, args + 0x28, payloadout);
    pt_setint(pid, rwpipe + 0, pipe0);
    pt_setint(pid, rwpipe + 4, pipe1);
    pt_setint(pid, rwpair + 0, master_sock);
    pt_setint(pid, rwpair + 4, victim_sock);
    pt_setint(pid, payloadout, 0);
    return args;
}

/* Tiny x86-64 stager:
 *   rdi = struct { void *pthread_create; void *entry; void *args; } *
 *   sub rsp, 16
 *   lea rdi_thr, [rsp]
 *   xor esi, esi
 *   mov rdx, [rdi + 8]    (entry)
 *   mov rcx, [rdi + 16]   (args)
 *   mov rax, [rdi + 0]    (pthread_create)
 *   mov rdi, rsp
 *   call rax
 *   add rsp, 16
 *   int3
 */
static const uint8_t k_stager_code[] = {
    0x48, 0x83, 0xEC, 0x18,             /* sub rsp, 24 (aligns rsp%16==0 before call) */
    0x48, 0x8B, 0x57, 0x08,             /* mov rdx, [rdi+8] */
    0x48, 0x8B, 0x4F, 0x10,             /* mov rcx, [rdi+16] */
    0x48, 0x8B, 0x07,                   /* mov rax, [rdi] */
    0x48, 0x89, 0xE7,                   /* mov rdi, rsp */
    0x31, 0xF6,                         /* xor esi, esi */
    0xFF, 0xD0,                         /* call rax */
    0x48, 0x83, 0xC4, 0x18,             /* add rsp, 24 */
    0xCC                                /* int3 */
};

struct remote_stager_args {
    uint64_t fn_pthread_create;
    uint64_t fn_entry;
    uint64_t payload_args;
};

int sc_pt_inject_elf(uint32_t pid, const uint8_t *elf, size_t elf_len) {
    uint64_t orig_authid = kernel_get_ucred_authid(getpid());
    int attached = 0;
    int rc = -1;
    intptr_t entry, args, pcreate, stager_va, sargs_va;
    struct remote_stager_args sa;

    if (pid == 0u || !elf || elf_len < sizeof(Elf64_Ehdr))
        return -1;

    kernel_set_ucred_authid(getpid(), SC_PTRACE_AUTHID);
    if (pt_attach((pid_t)pid) != 0) {
        sc_log("ERR", "inject: pt_attach(%u) failed errno=%d", (unsigned)pid, errno);
        goto out;
    }
    attached = 1;

    pcreate = pt_resolve((pid_t)pid, "OxhIB8LB-PQ"); /* pthread_create */
    if (!pcreate) {
        sc_log("ERR", "inject: pthread_create NID resolve failed");
        goto out;
    }

    entry = elfldr_load_remote((pid_t)pid, elf, elf_len);
    if (entry <= 0) {
        sc_log("ERR", "inject: elfldr_load_remote failed");
        goto out;
    }

    args = build_payload_args((pid_t)pid);
    if (args <= 0) {
        sc_log("ERR", "inject: build_payload_args failed");
        goto out;
    }

    stager_va = pt_mmap((pid_t)pid, 0, PAGE_SIZE, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE);
    sargs_va  = pt_mmap((pid_t)pid, 0, PAGE_SIZE, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE);
    if (stager_va <= 0 || stager_va == -1 || sargs_va <= 0 || sargs_va == -1) {
        sc_log("ERR", "inject: stager mmap failed");
        goto out;
    }

    sa.fn_pthread_create = (uint64_t)pcreate;
    sa.fn_entry          = (uint64_t)entry;
    sa.payload_args      = (uint64_t)args;
    if (pt_copyin((pid_t)pid, k_stager_code, stager_va, sizeof(k_stager_code)) != 0 ||
        pt_copyin((pid_t)pid, &sa, sargs_va, sizeof(sa)) != 0 ||
        kernel_mprotect((pid_t)pid, stager_va, PAGE_SIZE, PROT_READ | PROT_EXEC) != 0) {
        sc_log("ERR", "inject: stager copy/mprotect failed");
        goto out;
    }

    if (pt_call_int3((pid_t)pid, stager_va, (uint64_t)sargs_va) != 0) {
        sc_log("ERR", "inject: stager pt_call_int3 failed");
        goto out;
    }

    sc_log("OK", "inject: loaded UI module into SceShellUI pid=%u (entry=0x%lx)",
           (unsigned)pid, (unsigned long)entry);
    rc = 0;

out:
    if (attached)
        pt_detach((pid_t)pid);
    if (orig_authid)
        kernel_set_ucred_authid(getpid(), orig_authid);
    return rc;
}

#endif
