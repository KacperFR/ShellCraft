/* pt_inject.h -- PTRACE_AUTHID + elfldr injector for SceShellUI (FW 14.00-14.42). */
#ifndef SC_PT_INJECT_H
#define SC_PT_INJECT_H

#include <stddef.h>
#include <stdint.h>

/* Inject an ET_DYN (PIE) ELF into target pid and spawn its entry on a remote pthread.
 * Returns 0 on success, -1 on failure. */
int sc_pt_inject_elf(uint32_t pid, const uint8_t *elf, size_t elf_len);

#endif /* SC_PT_INJECT_H */
