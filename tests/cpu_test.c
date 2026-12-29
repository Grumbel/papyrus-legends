/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* cpu_test [ROUNDS] [SEED] [LENGTH]: runs random instructions, or sequences
   of LENGTH, and prints the state after each. cpu.sh compiles this for
   Unicorn and for the interpreter and compares the two, and jit.sh does it
   for the interpreter and the translator. */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cpu.h"
#include "platform.h"

enum {
    SIZE = 0x200000,
    CODE = 0x100000,
    DATA = 0x120000, /* Registers point here. */
    STACK = 0x140000,
    GDT = 0x1000,
    C = 1, P = 4, A = 0x10, Z = 0x40, S = 0x80, O = 0x800,
};

typedef struct {
    const char *bytes; /* Hexadecimal, with "m" for a ModRM byte and what
                          follows, "0" to "7" after it for a fixed register
                          field, "b" for a random byte and "r" for a
                          register added to the byte before. */
    unsigned undefined; /* Flags that are not compared. */
} Form;

static const Form forms[] = {
    { "00m", 0 }, { "01m", 0 }, { "02m", 0 }, { "03m", 0 }, { "04b", 0 }, { "05bbbb", 0 },
    { "08m", A }, { "09m", A }, { "0Am", A }, { "0Bm", A }, { "0Cb", A }, { "0Dbbbb", A },
    { "10m", 0 }, { "11m", 0 }, { "12m", 0 }, { "13m", 0 }, { "14b", 0 }, { "15bbbb", 0 },
    { "18m", 0 }, { "19m", 0 }, { "1Am", 0 }, { "1Bm", 0 }, { "1Cb", 0 }, { "1Dbbbb", 0 },
    { "20m", A }, { "21m", A }, { "22m", A }, { "23m", A }, { "24b", A }, { "25bbbb", A },
    { "28m", 0 }, { "29m", 0 }, { "2Am", 0 }, { "2Bm", 0 }, { "2Cb", 0 }, { "2Dbbbb", 0 },
    { "30m", A }, { "31m", A }, { "32m", A }, { "33m", A }, { "34b", A }, { "35bbbb", A },
    { "38m", 0 }, { "39m", 0 }, { "3Am", 0 }, { "3Bm", 0 }, { "3Cb", 0 }, { "3Dbbbb", 0 },
    { "27", O }, { "2F", O }, { "37", O | S | Z | P }, { "3F", O | S | Z | P },
    { "D40A", O | A | C }, { "D50A", O | A | C },
    { "40r", 0 }, { "48r", 0 }, { "50r", 0 }, { "58r", 0 }, { "6640r", 0 }, { "6648r", 0 },
    { "6650r", 0 }, { "6658r", 0 }, { "60", 0 }, { "61", 0 }, { "68bbbb", 0 }, { "6Ab", 0 },
    { "6601m", 0 }, { "6603m", 0 }, { "6605bb", 0 }, { "6611m", 0 }, { "6619m", 0 }, { "6621m", A },
    { "6629m", 0 }, { "662Bm", 0 }, { "6631m", A }, { "6639m", 0 }, { "663Bm", 0 }, { "6609m", A },
    { "69mbbbb", S | Z | A | P }, { "6Bmb", S | Z | A | P }, { "0FAFm", S | Z | A | P },
    { "6669mbb", S | Z | A | P }, { "666Bmb", S | Z | A | P }, { "660FAFm", S | Z | A | P },
    { "80m0b", 0 }, { "80m1b", A }, { "80m2b", 0 }, { "80m3b", 0 }, { "80m4b", A }, { "80m5b", 0 },
    { "80m6b", A }, { "80m7b", 0 }, { "81m0bbbb", 0 }, { "81m2bbbb", 0 }, { "81m3bbbb", 0 },
    { "81m5bbbb", 0 }, { "81m7bbbb", 0 }, { "83m0b", 0 }, { "83m3b", 0 }, { "83m4b", A },
    { "83m5b", 0 }, { "83m7b", 0 }, { "6681m0bb", 0 }, { "6683m7b", 0 }, { "6683m2b", 0 },
    { "84m", A }, { "85m", A }, { "6685m", A }, { "86m", 0 }, { "87m", 0 }, { "6687m", 0 },
    { "88m", 0 }, { "89m", 0 }, { "8Am", 0 }, { "8Bm", 0 }, { "6689m", 0 }, { "668Bm", 0 },
    { "8Dn", 0 }, { "668Dn", 0 }, { "8FC0r", 0 }, { "8Cm3", 0 }, { "90r", 0 }, { "6690r", 0 },
    { "98", 0 }, { "99", 0 }, { "6698", 0 }, { "6699", 0 }, { "9C", 0 }, { "9E", 0 }, { "9F", 0 },
    { "A8b", A }, { "A9bbbb", A }, { "66A9bb", A }, { "B0rb", 0 }, { "B8rbbbb", 0 }, { "66B8rbb", 0 },
    { "A4", 0 }, { "A5", 0 }, { "66A5", 0 }, { "A6", 0 }, { "A7", 0 }, { "AA", 0 }, { "AB", 0 },
    { "AC", 0 }, { "AD", 0 }, { "66AD", 0 }, { "AE", 0 }, { "AF", 0 },
    { "B907000000F3A4", 0 }, { "B905000000F3A5", 0 }, { "B909000000F2AE", 0 }, { "B909000000F3A6", 0 }, { "B903000000F3AB", 0 },
    { "B906000000F3AA", 0 }, { "FDB903000000F3A5", 0 }, { "FDAC", 0 }, { "B90400000066F3AB", 0 },
    { "C0m0b", O }, { "C0m1b", O }, { "C0m4b", O | A | C }, { "C0m5b", O | A | C }, { "C0m7b", O | A },
    { "C1m0b", O }, { "C1m1b", O }, { "C1m2b", O }, { "C1m3b", O }, { "C1m4b", O | A }, { "C1m5b", O | A },
    { "C1m7b", O | A }, { "D0m0", 0 }, { "D0m1", 0 }, { "D0m2", 0 }, { "D0m3", 0 }, { "D0m4", A },
    { "D0m5", A }, { "D0m7", A }, { "D1m0", 0 }, { "D1m1", 0 }, { "D1m2", 0 }, { "D1m3", 0 }, { "D1m4", A },
    { "D1m5", A }, { "D1m7", A }, { "66D1m0", 0 }, { "66D1m1", 0 }, { "66D1m2", 0 }, { "66D1m3", 0 },
    { "66D1m4", A }, { "66D1m5", A }, { "66D1m7", A }, { "D3m0", O }, { "D3m1", O }, { "D3m2", O },
    { "D3m3", O }, { "D3m4", O | A }, { "D3m5", O | A }, { "D3m7", O | A }, { "66C1m203", O },
    { "66C1m30B", O }, { "66C1m405", O | A }, { "66C1m705", O | A }, { "D2m2", O }, { "C0m206", O },
    { "C0m303", O }, { "C6m0b", 0 }, { "C7m0bbbb", 0 }, { "66C7m0bb", 0 }, { "C80400" "00", 0 }, { "D6", 0 },
    { "F6m0b", A }, { "F6m2", 0 }, { "F6m3", 0 }, { "F6m4", S | Z | A | P }, { "F6m5", S | Z | A | P },
    { "F7m0bbbb", A }, { "F7m2", 0 }, { "F7m3", 0 }, { "F7m4", S | Z | A | P }, { "F7m5", S | Z | A | P },
    { "66F7m3", 0 }, { "66F7m4", S | Z | A | P }, { "66F7m5", S | Z | A | P },
    { "31D2F7m6", 0xfff }, { "99F7m7", 0xfff }, { "6699" "66F7m7", 0xfff }, { "30E4F6m6", 0xfff },
    { "F5", 0 }, { "F8", 0 }, { "F9", 0 }, { "FEm0", 0 }, { "FEm1", 0 }, { "FFm0", 0 }, { "FFm1", 0 },
    { "66FFm0", 0 }, { "66FFm1", 0 }, { "FFm6", 0 },
    { "0FA4mb", O | A }, { "0FACmb", O | A }, { "0FA5m", O | A }, { "0FADm", O | A }, { "660FA4m03", O | A },
    { "660FACm07", O | A }, { "0FA3m", O | S | A | P }, { "0FBAm4b", O | S | A | P },
    { "0FBAm5b", O | S | A | P }, { "0FBAm6b", O | S | A | P }, { "0FBAm7b", O | S | A | P },
    { "0FB6m", 0 }, { "0FB7m", 0 }, { "0FBEm", 0 }, { "0FBFm", 0 }, { "660FB6m", 0 }, { "660FBEm", 0 },
    { "0FC0m", 0 }, { "0FC1m", 0 }, { "0FC8r", 0 }, { "0FB0m", 0 }, { "0FB1m", 0 },
    { "0D010000000FBCC0", O | S | A | P | C }, { "0D010000000FBDC8", O | S | A | P | C },
    { "0F90m0", 0 }, { "0F91m0", 0 }, { "0F92m0", 0 }, { "0F93m0", 0 }, { "0F94m0", 0 }, { "0F95m0", 0 },
    { "0F96m0", 0 }, { "0F97m0", 0 }, { "0F98m0", 0 }, { "0F99m0", 0 }, { "0F9Am0", 0 }, { "0F9Bm0", 0 },
    { "0F9Cm0", 0 }, { "0F9Dm0", 0 }, { "0F9Em0", 0 }, { "0F9Fm0", 0 }, { "D5b", O | A | C },
    { "7004", 0 }, { "7204", 0 }, { "7504", 0 }, { "7604", 0 }, { "7804", 0 }, { "7A04", 0 },
    { "7C04", 0 }, { "7E04", 0 }, { "0F8F04000000", 0 }, { "E204", 0 }, { "E004", 0 }, { "E304", 0 },
    { "EB04", 0 }, { "E804000000", 0 }, { "E904000000", 0 }, { "E800000000C3", 0 },
    { "0E" "6887001000" "CB", 0 }, { "1E07", 0 }, 
    { "66B8180064" "8EE0648B03", 0 }, { "0F02C8", 0 },
    /* FPU: values from memory that are small integers and floats. */
    { "DB03DB4304DEC1DB5B08", C | P | A | Z | S | O }, { "DB03DB4304DEE9DB5B08", 0 },
    { "DB03DB4304DEE1DB5B08", 0 }, { "DB03DB4304DEC9DD5B08", 0 }, { "DB03DB4304DEF9DD5B08", 0 },
    { "DB03DB4304DEF1D95B08", 0 }, { "DB03DC4310DD5B08", 0 }, { "DB03D9FADD5B08", 0 },
    { "DB03DB4304D9C9D95B08DB5B0C", 0 }, { "DB03DB4304DED9DFE09E", 0 }, { "DB03DB4304DAE9DFE0", 0 },
    { "DB03D9E0D9E1DB5B08", 0 }, { "DF2BDF7B08", 0 }, { "DF2BDB7B10", 0 }, { "DF03DE4B02DF5B08", 0 },
    { "DB03DA7304DB5308DB5B0C", 0 }, { "DB03DA6304DA6B04DD5B08", 0 }, { "D9E8D9EBDEC9DD5B08", 0 },
    { "DB03DB4304D8D1DFE0DDD8DDD8", 0 }, { "DB03DB4304DCC1DCE9DD5B08DD5B10", 0 },
    { "DB03DB4304DCE1DCF9DD5B08DD5B10", 0 }, { "D9EE" "D9E4DFE0DDD8", 0 }, { "D97B10D96B10", 0 },
    { "DB03DB4304DFF1DDD8", O | S | A }, { "DB03D9E5DFE0DDD8", 0 }, { "DB03DD5B08DD4308DB5B0C", 0 },
    { "DB03DB4304D9F8DB5B08DDD8", 0 }, { "DB03DF7308", 0 },
};

static uint32_t seed = 1;

static uint32_t next(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static uint8_t *memory;
static uint8_t code[512];
static int length;

static int digit(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* Memory operands stay near the registers, which point into the data. */
static void add_modrm(int fixed, bool memory_only)
{
    uint8_t modrm = (uint8_t)next();
    if (fixed >= 0)
        modrm = (uint8_t)((modrm & 0xc7) | fixed << 3);
    if (memory_only)
        modrm &= 0x7f;
    int mod = modrm >> 6, rm = modrm & 7;
    code[length++] = modrm;
    if (mod == 3)
        return;
    int displacement = mod == 1 ? 1 : mod == 2 ? 4 : 0;
    if (rm == 4) {
        uint8_t sib = (uint8_t)next();
        sib |= 4 << 3; /* No index, or EBP. */
        if (next() & 1)
            sib = (uint8_t)((sib & 7) | 0x28 | 0x00);
        if ((sib & 7) == 5 && !mod)
            displacement = 4;
        /* Two pointers would leave the memory, but EBP may be the index of
           an absolute address. */
        if ((sib >> 3 & 7) == 5 && !((sib & 7) == 5 && !mod))
            sib |= 0x20 | 4 << 3;
        if ((sib >> 3 & 7) == 5)
            sib &= 0x3f;
        code[length++] = sib;
        if (displacement == 4 && !mod) {
            uint32_t value = (sib >> 3 & 7) == 5 ? next() & 0xff : DATA + (next() & 0xff);
            memcpy(code + length, &value, 4);
            length += 4;
            return;
        }
    } else if (rm == 5 && !mod) {
        uint32_t value = DATA + (next() & 0xff);
        memcpy(code + length, &value, 4);
        length += 4;
        return;
    }
    uint32_t value = (uint32_t)(int32_t)(int8_t)next();
    memcpy(code + length, &value, (size_t)displacement);
    length += displacement;
}

static void assemble(const char *form)
{
    while (*form) {
        if (*form == 'm' || *form == 'n') {
            bool memory_only = *form++ == 'n';
            int fixed = -1;
            /* A single digit is the register field, if no byte starts here. */
            int digits = 0;
            while (digit(form[digits]) >= 0)
                ++digits;
            if (digits & 1)
                fixed = digit(*form++);
            add_modrm(fixed, memory_only);
        } else if (*form == 'b') {
            code[length++] = (uint8_t)next();
            ++form;
        } else if (*form == 'r') {
            code[length - 1] |= next() & 7;
            ++form;
        } else {
            code[length++] = (uint8_t)(digit(form[0]) << 4 | digit(form[1]));
            form += 2;
        }
    }
}

/* Adds more instructions. Returns the flags that are undefined after them. */
static unsigned add_sequence(int count)
{
    unsigned undefined = 0;
    while (count > 0) {
        const Form *form = &forms[next() % (sizeof forms / sizeof *forms)];
        size_t size = strlen(form->bytes);
        /* Those that jump to addresses on the stack, and the FPU. */
        if (!strcmp(form->bytes + size - 2, "C3") || !strcmp(form->bytes + size - 2, "CB") ||
            (form->bytes[0] == 'D' && form->bytes[1] > '7'))
            continue;
        /* The translator loses AF at jumps, so nothing may use it then. */
        static const char *const users[] = { "27", "2F", "37", "3F", "9C", "9F" };
        bool uses = false;
        for (int i = 0; i < 6; ++i)
            uses = uses || !strcmp(form->bytes, users[i]);
        if (uses && undefined & A)
            continue;
        assemble(form->bytes);
        undefined |= form->undefined;
        /* Jumps skip 4 bytes: inc eax, cmc, inc ebx, nop. */
        if (strchr("7E0", form->bytes[0]) && (strstr(form->bytes, "04") == form->bytes + 2 ||
                                              strstr(form->bytes, "04000000"))) {
            assemble("40F54390");
            undefined |= A;
        }
        --count;
    }
    return undefined;
}

static int vector;

static void on_interrupt(uc_engine *uc, uint32_t number, void *user)
{
    (void)user;
    vector = (int)number;
    uc_emu_stop(uc);
}

static void on_block(uc_engine *uc, uint64_t address, uint32_t size, void *user)
{
    (void)uc;
    (void)address;
    (void)size;
    (void)user;
}

static bool on_invalid(uc_engine *uc, uc_mem_type type, uint64_t address, int size, int64_t value, void *user)
{
    (void)uc; (void)type; (void)address; (void)size; (void)value; (void)user;
    return false;
}

static void set_descriptor(int selector, uint32_t base, bool is_code)
{
    uint8_t entry[8] = { 0xff, 0xff, (uint8_t)base, (uint8_t)(base >> 8), (uint8_t)(base >> 16),
                         is_code ? 0x9b : 0x93, 0xcf, (uint8_t)(base >> 24) };
    memcpy(memory + GDT + selector, entry, 8);
}

int main(int argc, char **argv)
{
    int rounds = argc > 1 ? atoi(argv[1]) : 100;
    seed = argc > 2 ? (uint32_t)atoi(argv[2]) : 1;
    int sequence = argc > 3 ? atoi(argv[3]) : 1;
    memory = platform_allocate(SIZE);
    uc_engine *uc;
    uc_hook hook;
    if (!memory || uc_open(UC_ARCH_X86, UC_MODE_32, &uc) || uc_mem_map_ptr(uc, 0, SIZE, UC_PROT_ALL, memory))
        return 1;
    uc_hook_add(uc, &hook, UC_HOOK_INTR, (void *)on_interrupt, NULL, 1, 0);
    uc_hook_add(uc, &hook, UC_HOOK_BLOCK, (void *)on_block, NULL, 1, 0);
    uc_hook_add(uc, &hook, UC_HOOK_MEM_INVALID, (void *)on_invalid, NULL, 1, 0);
    uc_x86_mmr gdt = { .base = GDT, .limit = 0xffff };
    uc_reg_write(uc, UC_X86_REG_GDTR, &gdt);

    static const int registers[] = { UC_X86_REG_EAX, UC_X86_REG_ECX, UC_X86_REG_EDX, UC_X86_REG_EBX,
                                     UC_X86_REG_ESP, UC_X86_REG_EBP, UC_X86_REG_ESI, UC_X86_REG_EDI };
    static const int segments[] = { UC_X86_REG_CS, UC_X86_REG_SS, UC_X86_REG_DS, UC_X86_REG_ES,
                                    UC_X86_REG_FS, UC_X86_REG_GS };
    for (int round = 0; round < rounds; ++round) {
        for (size_t f = 0; f < sizeof forms / sizeof *forms; ++f) {
            if (sequence > 1) /* These write further away. */
                memset(memory, 0, SIZE);
            for (int i = 0; i < 1024; i += 4) {
                uint32_t value = next();
                memcpy(memory + DATA - 256 + i, &value, 4);
                memcpy(memory + STACK - 512 + i, &value, 4);
            }
            bool fpu = forms[f].bytes[0] == 'D' && forms[f].bytes[1] >= '9' && strlen(forms[f].bytes) > 4;
            for (int i = 0; fpu && i < 16; i += 4) {
                int32_t value = (int32_t)next() >> (next() % 28);
                memcpy(memory + DATA + i, &value, 4);
            }
            double number = (double)(int32_t)next() / 4096;
            if (fpu)
                memcpy(memory + DATA + 16, &number, 8);
            length = 0;
            unsigned undefined = forms[f].undefined;
            if (sequence > 1)
                undefined = add_sequence(sequence);
            else
                assemble(forms[f].bytes);
            /* The instruction before may have written anywhere. */
            memset(memory, 0, 0x10000);
            set_descriptor(8, 0, true);
            set_descriptor(16, 0, false);
            set_descriptor(24, 0x40, false);
            memset(memory + CODE, 0xcc, 1024);
            memcpy(memory + CODE + 128, code, (size_t)length);
            uc_ctl_remove_cache(uc, CODE, CODE + 1024);

            uint32_t values[8];
            for (int i = 0; i < 8; ++i) {
                values[i] = i == 4 ? STACK : next() & 3 || i >= 3 ? DATA + (next() & 63) : next();
                /* Some instructions only see interesting values this way. */
                if (forms[f].bytes[0] != 'D' && i < 3 && !strchr(forms[f].bytes, 'm'))
                    values[i] = next();
                if (fpu && i == 3)
                    values[i] = DATA;
                uc_reg_write(uc, registers[i], &values[i]);
            }
            uint32_t flags = 0x202 | (next() & (C | P | A | Z | S | O));
            uint32_t given = flags;
            uc_reg_write(uc, UC_X86_REG_EFLAGS, &flags);
            for (int i = 0; i < 6; ++i) {
                uint16_t selector = i ? 16 : 8;
                uc_reg_write(uc, segments[i], &selector);
            }
            uint16_t control = 0x27f, status = 0, tags = 0xffff;
            uc_reg_write(uc, UC_X86_REG_FPCW, &control);
            uc_reg_write(uc, UC_X86_REG_FPSW, &status);
            uc_reg_write(uc, UC_X86_REG_FPTAG, &tags);
            vector = -1;
            uc_err error = uc_emu_start(uc, CODE + 128, 0xffffffff, 0, 0);

            printf("%s %d:", sequence > 1 ? "sequence" : forms[f].bytes, round);
            for (int i = 0; i < length; ++i)
                printf(" %02x", code[i]);
            printf(" (eax=%x ecx=%x edx=%x fl=%x) ->", values[0], values[1], values[2], given);
            if (error) {
                printf(" error\n");
                continue;
            }
            if (vector != 3) { /* Unicorn does not call the hook for divisions. */
                printf(" exception\n");
                continue;
            }
            for (int i = 0; i < 8; ++i) {
                uint32_t value;
                uc_reg_read(uc, registers[i], &value);
                printf(" %x", value);
            }
            uint32_t eip;
            uc_reg_read(uc, UC_X86_REG_EIP, &eip);
            uc_reg_read(uc, UC_X86_REG_EFLAGS, &flags);
            unsigned mask = C | P | A | Z | S | O | 0x400;
            uint32_t sum = 0;
            for (int i = 0; i < 1024; ++i)
                sum = (sum * 31 + memory[DATA - 256 + i]) * 31 + memory[STACK - 512 + i];
            printf(" ip %x flags %x memory %x\n", eip, flags & mask & ~undefined, sum);
        }
    }
    uc_close(uc);
    return 0;
}
