/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef PAPYRUS_CPU_H
#define PAPYRUS_CPU_H

/* The CPU: Unicorn, or interpreter.c where Unicorn cannot generate code
   (WebAssembly). The interpreter has the part of Unicorn's interface that
   this program uses. */

#ifndef PAPYRUS_INTERPRETER

#include <unicorn/unicorn.h>

enum { CPU_BLOCKS_PER_HOOK = 1 };

#else

#include <stddef.h>
#include <stdint.h>

/* The interpreter calls the block hook less often than Unicorn. */
enum { CPU_BLOCKS_PER_HOOK = 128 };

typedef struct uc_struct uc_engine;
typedef size_t uc_hook;

typedef enum { UC_ARCH_X86 = 4 } uc_arch;
typedef enum { UC_MODE_32 = 1 << 2 } uc_mode;
typedef enum {
    UC_ERR_OK,
    UC_ERR_NOMEM,
    UC_ERR_ARG,
    UC_ERR_MEMORY,
    UC_ERR_INSN_INVALID,
    UC_ERR_EXCEPTION,
} uc_err;

typedef enum { UC_MEM_READ_UNMAPPED = 19, UC_MEM_WRITE_UNMAPPED, UC_MEM_FETCH_UNMAPPED } uc_mem_type;

enum {
    UC_PROT_ALL = 7,
    UC_HOOK_INTR = 1 << 0,
    UC_HOOK_INSN = 1 << 1,
    UC_HOOK_CODE = 1 << 2,
    UC_HOOK_BLOCK = 1 << 3,
    UC_HOOK_MEM_INVALID = 1 << 4,
    UC_HOOK_MEM_WRITE = 1 << 11, /* Not supported. */
    UC_X86_INS_IN = 1,
    UC_X86_INS_OUT,
};

enum {
    /* In the order of the instruction encoding. */
    UC_X86_REG_EAX, UC_X86_REG_ECX, UC_X86_REG_EDX, UC_X86_REG_EBX,
    UC_X86_REG_ESP, UC_X86_REG_EBP, UC_X86_REG_ESI, UC_X86_REG_EDI,
    UC_X86_REG_ES, UC_X86_REG_CS, UC_X86_REG_SS, UC_X86_REG_DS, UC_X86_REG_FS, UC_X86_REG_GS,
    UC_X86_REG_EIP, UC_X86_REG_EFLAGS, UC_X86_REG_GDTR,
    UC_X86_REG_FPCW, UC_X86_REG_FPSW, UC_X86_REG_FPTAG,
    UC_X86_REG_FP0, UC_X86_REG_FP7 = UC_X86_REG_FP0 + 7,
};

typedef struct {
    uint16_t selector;
    uint64_t base;
    uint32_t limit, flags;
} uc_x86_mmr;

typedef void (*uc_cb_hookcode_t)(uc_engine *uc, uint64_t address, uint32_t size, void *user);

uc_err uc_open(uc_arch arch, uc_mode mode, uc_engine **uc);
uc_err uc_close(uc_engine *uc);
const char *uc_strerror(uc_err error);
/* Only one range, at address 0. */
uc_err uc_mem_map_ptr(uc_engine *uc, uint64_t address, uint64_t size, uint32_t permissions, void *memory);
uc_err uc_reg_read(uc_engine *uc, int reg, void *value);
uc_err uc_reg_write(uc_engine *uc, int reg, const void *value);
/* One hook of each kind, except for code. */
uc_err uc_hook_add(uc_engine *uc, uc_hook *hook, int type, void *callback, void *user, uint64_t begin,
                   uint64_t end, ...);
uc_err uc_emu_start(uc_engine *uc, uint64_t begin, uint64_t until, uint64_t timeout, size_t count);
uc_err uc_emu_stop(uc_engine *uc);

#ifdef PAPYRUS_JIT
/* After the host has changed code. */
uc_err uc_ctl_remove_cache(uc_engine *uc, uint64_t begin, uint64_t end);
uc_err uc_ctl_flush_tb(uc_engine *uc);
#else
/* Nothing is translated, so there is no cache. */
static inline uc_err uc_ctl_remove_cache(uc_engine *uc, uint64_t begin, uint64_t end)
{
    (void)uc;
    (void)begin;
    (void)end;
    return UC_ERR_OK;
}

static inline uc_err uc_ctl_flush_tb(uc_engine *uc)
{
    (void)uc;
    return UC_ERR_OK;
}
#endif

#endif

#endif
