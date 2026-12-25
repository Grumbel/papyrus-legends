/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "machine.h"

#include <stdio.h>
#include <sys/mman.h>

static const int register_ids[] = {
    UC_X86_REG_EAX, UC_X86_REG_EBX, UC_X86_REG_ECX, UC_X86_REG_EDX,
    UC_X86_REG_ESI, UC_X86_REG_EDI, UC_X86_REG_EBP, UC_X86_REG_EFLAGS,
};

void machine_get_registers(Machine *m, Registers *r)
{
    uint32_t *values = &r->eax;
    for (int i = 0; i < 8; ++i)
        uc_reg_read(m->uc, register_ids[i], &values[i]);
    uc_reg_read(m->uc, UC_X86_REG_DS, &r->ds);
    uc_reg_read(m->uc, UC_X86_REG_ES, &r->es);
}

void machine_set_registers(Machine *m, const Registers *r)
{
    const uint32_t *values = &r->eax;
    uint16_t es;
    for (int i = 0; i < 8; ++i)
        uc_reg_write(m->uc, register_ids[i], &values[i]);
    uc_reg_read(m->uc, UC_X86_REG_ES, &es);
    if (es != r->es)
        uc_reg_write(m->uc, UC_X86_REG_ES, &r->es);
}

void selector_set(Machine *m, uint16_t selector, uint32_t base, uint32_t limit, bool code)
{
    uint8_t *entry = m->memory + GDT_ADDRESS + (selector & ~7u);
    bool pages = limit > 0xfffff;
    if (pages)
        limit >>= 12;
    entry[0] = (uint8_t)limit;
    entry[1] = (uint8_t)(limit >> 8);
    entry[2] = (uint8_t)base;
    entry[3] = (uint8_t)(base >> 8);
    entry[4] = (uint8_t)(base >> 16);
    entry[5] = code ? 0x9b : 0x93;
    entry[6] = (uint8_t)(0x40 | (pages ? 0x80 : 0) | (limit >> 16 & 15));
    entry[7] = (uint8_t)(base >> 24);
}

static void selector_set_base(Machine *m, uint16_t selector, uint32_t base)
{
    uint8_t *entry = m->memory + GDT_ADDRESS + (selector & 0x1ff8u);
    entry[2] = (uint8_t)base;
    entry[3] = (uint8_t)(base >> 8);
    entry[4] = (uint8_t)(base >> 16);
    entry[7] = (uint8_t)(base >> 24);
}

/* Takes the access byte and the flags in the format of DPMI function 9. */
static void selector_set_rights(Machine *m, uint16_t selector, unsigned rights)
{
    uint8_t *entry = m->memory + GDT_ADDRESS + (selector & 0x1ff8u);
    entry[5] = (uint8_t)((rights & 0x9f) | 0x11); /* Everything runs in ring 0. */
    entry[6] = (uint8_t)((entry[6] & 0x8f) | (rights >> 8 & 0xc0));
}

uint32_t selector_base(const Machine *m, uint16_t selector)
{
    if (selector / 8 >= GDT_ENTRIES)
        return 0;
    const uint8_t *entry = m->memory + GDT_ADDRESS + (selector & ~7u);
    return (uint32_t)entry[2] | (uint32_t)entry[3] << 8 | (uint32_t)entry[4] << 16 |
           (uint32_t)entry[7] << 24;
}

uint16_t selector_allocate(Machine *m, uint32_t base, uint32_t limit)
{
    if (m->next_selector / 8 >= GDT_ENTRIES)
        return 0;
    uint16_t selector = (uint16_t)m->next_selector;
    m->next_selector += 8;
    selector_set(m, selector, base, limit, false);
    return selector;
}

/* Blocks are kept sorted, so free ranges are the gaps between them. */
static uint32_t find_gap(const Machine *m, uint32_t start, uint32_t end, uint32_t size,
                         int *position, uint32_t *largest)
{
    uint32_t at = start, found = 0;
    *largest = 0;
    for (int i = 0; i <= m->block_count; ++i) {
        const Block *block = i < m->block_count ? &m->blocks[i] : NULL;
        if (block && block->address + block->size <= start)
            continue;
        uint32_t stop = block && block->address < end ? block->address : end;
        if (stop > at) {
            if (stop - at > *largest)
                *largest = stop - at;
            if (!found && size && stop - at >= size) {
                found = at;
                *position = i;
            }
        }
        if (!block || block->address >= end)
            break;
        at = block->address + block->size;
    }
    return found;
}

uint32_t memory_largest(const Machine *m, uint32_t start, uint32_t end)
{
    int position;
    uint32_t largest;
    find_gap(m, start, end, 0, &position, &largest);
    return largest;
}

uint32_t memory_allocate(Machine *m, uint32_t start, uint32_t end, uint32_t size)
{
    int position = 0;
    uint32_t largest;
    if (size > MEMORY_SIZE || m->block_count == MAX_BLOCKS)
        return 0;
    size = size ? (size + 4095) & ~4095u : 4096;
    uint32_t address = find_gap(m, start, end, size, &position, &largest);
    if (!address)
        return 0;
    memmove(&m->blocks[position + 1], &m->blocks[position],
            (size_t)(m->block_count - position) * sizeof(Block));
    m->blocks[position] = (Block){ address, size };
    ++m->block_count;
    return address;
}

bool memory_release(Machine *m, uint32_t address)
{
    for (int i = 0; i < m->block_count; ++i) {
        if (m->blocks[i].address == address) {
            --m->block_count;
            memmove(&m->blocks[i], &m->blocks[i + 1],
                    (size_t)(m->block_count - i) * sizeof(Block));
            return true;
        }
    }
    return false;
}

bool memory_resize(Machine *m, uint32_t address, uint32_t size, uint32_t end)
{
    if (size > MEMORY_SIZE)
        return false;
    size = size ? (size + 4095) & ~4095u : 4096;
    for (int i = 0; i < m->block_count; ++i) {
        if (m->blocks[i].address != address)
            continue;
        uint32_t limit = i + 1 < m->block_count && m->blocks[i + 1].address < end
                             ? m->blocks[i + 1].address : end;
        if (address + size > limit)
            return false;
        m->blocks[i].size = size;
        return true;
    }
    return false;
}

bool machine_init(Machine *m, const char *program, const char *arguments)
{
    m->memory = mmap(NULL, MEMORY_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (m->memory == MAP_FAILED) {
        m->memory = NULL;
        perror("papyrus-legends: guest memory");
        return false;
    }
    uc_err error = uc_open(UC_ARCH_X86, UC_MODE_32, &m->uc);
    if (!error)
        error = uc_mem_map_ptr(m->uc, 0, MEMORY_SIZE, UC_PROT_ALL, m->memory);
    if (error) {
        fprintf(stderr, "papyrus-legends: Unicorn: %s\n", uc_strerror(error));
        return false;
    }

    m->next_selector = SELECTOR_FIRST_FREE;
    selector_set(m, SELECTOR_CODE, 0, 0xffffffff, true);
    selector_set(m, SELECTOR_DATA, 0, 0xffffffff, false);
    selector_set(m, SELECTOR_PSP, PSP_ADDRESS, 0xff, false);
    selector_set(m, SELECTOR_ENVIRONMENT, ENVIRONMENT_ADDRESS, 0xfff, false);

    selector_set(m, SELECTOR_BIOS, 0x400, 0xffff, false);

    for (int i = 0; i < 256; ++i) {
        uint8_t *stub = m->memory + STUB_ADDRESS + 4 * i;
        stub[0] = 0xcd; /* int STUB_INTERRUPT; iretd */
        stub[1] = STUB_INTERRUPT;
        stub[2] = 0xcf;
        m->vectors[i] = (Vector){ SELECTOR_CODE, STUB_ADDRESS + 4 * (uint32_t)i };
    }

    /* BIOS data: the video mode, equipment and one LPT-free machine. */
    store16(m, 0x410, 0x0021);
    store16(m, 0x413, 639);
    m->memory[0x449] = 3;
    store16(m, 0x44a, 80);
    store16(m, 0x463, 0x3d4); /* CRT controller port. */
    m->memory[0x484] = 24;

    size_t length = strlen(arguments);
    if (length > 126)
        length = 126;
    uint8_t *psp = m->memory + PSP_ADDRESS;
    psp[0] = 0xcd;
    psp[1] = 0x20;
    store16(m, PSP_ADDRESS + 0x2c, SELECTOR_ENVIRONMENT);
    psp[0x80] = (uint8_t)length;
    memcpy(psp + 0x81, arguments, length);
    psp[0x81 + length] = '\r';

    static const char environment[] = "PATH=C:\\\0COMSPEC=C:\\COMMAND.COM\0\0\1\0C:\\";
    memcpy(m->memory + ENVIRONMENT_ADDRESS, environment, sizeof environment);
    snprintf((char *)m->memory + ENVIRONMENT_ADDRESS + sizeof environment - 1, 128, "%s", program);

    uc_x86_mmr gdt = { .base = GDT_ADDRESS, .limit = GDT_ENTRIES * 8 - 1 };
    uc_reg_write(m->uc, UC_X86_REG_GDTR, &gdt);
    uint16_t code = SELECTOR_CODE, data = SELECTOR_DATA, psp_selector = SELECTOR_PSP;
    uc_reg_write(m->uc, UC_X86_REG_CS, &code);
    uc_reg_write(m->uc, UC_X86_REG_SS, &data);
    uc_reg_write(m->uc, UC_X86_REG_DS, &data);
    uc_reg_write(m->uc, UC_X86_REG_FS, &data);
    uc_reg_write(m->uc, UC_X86_REG_GS, &data);
    uc_reg_write(m->uc, UC_X86_REG_ES, &psp_selector);
    uint32_t flags = 0x202;
    uc_reg_write(m->uc, UC_X86_REG_EFLAGS, &flags);
    return true;
}

void machine_close(Machine *m)
{
    if (m->uc)
        uc_close(m->uc);
    if (m->memory)
        munmap(m->memory, MEMORY_SIZE);
}

static void set_pair(uint32_t *high, uint32_t *low, uint32_t value)
{
    *high = (*high & 0xffff0000) | value >> 16;
    *low = (*low & 0xffff0000) | (value & 0xffff);
}

static uint32_t pair(uint32_t high, uint32_t low)
{
    return high << 16 | (low & 0xffff);
}

void dpmi_interrupt(Machine *m, Registers *r, RealModeInterrupt real_mode, void *user)
{
    unsigned function = r->eax & 0xffff;
    bool failed = false;
    switch (function) {
    case 0x0000: { /* Allocate descriptors. */
        unsigned count = r->ecx & 0xffff;
        uint16_t first = selector_allocate(m, 0, 0);
        for (unsigned i = 1; i < count; ++i)
            selector_allocate(m, 0, 0);
        failed = !first;
        r->eax = first;
        break;
    }
    case 0x0001: /* Free descriptor. The table is large enough to leak. */
        break;
    case 0x0002: { /* Segment to descriptor. */
        uint16_t selector = selector_allocate(m, (r->ebx & 0xffff) << 4, 0xffff);
        failed = !selector;
        r->eax = selector;
        break;
    }
    case 0x0003:
        r->eax = 8;
        break;
    case 0x0006:
        set_pair(&r->ecx, &r->edx, selector_base(m, (uint16_t)r->ebx));
        break;
    case 0x0007:
        selector_set_base(m, (uint16_t)r->ebx, pair(r->ecx, r->edx));
        break;
    case 0x0008: {
        uint16_t selector = (uint16_t)r->ebx;
        selector_set(m, selector, selector_base(m, selector), pair(r->ecx, r->edx), false);
        break;
    }
    case 0x0009:
        selector_set_rights(m, (uint16_t)r->ebx, r->ecx & 0xffff);
        break;
    case 0x000a: { /* A data descriptor for the same memory. */
        uint16_t alias = selector_allocate(m, 0, 0);
        failed = !alias;
        if (alias)
            memcpy(m->memory + GDT_ADDRESS + alias, m->memory + GDT_ADDRESS + (r->ebx & 0x1ff8), 8);
        if (alias)
            m->memory[GDT_ADDRESS + alias + 5] = 0x93;
        r->eax = alias;
        break;
    }
    case 0x0100: { /* Allocate conventional memory. */
        uint32_t size = (r->ebx & 0xffff) << 4;
        uint32_t address = memory_allocate(m, DOS_HEAP_START, DOS_HEAP_END, size);
        if (address) {
            r->eax = (r->eax & 0xffff0000) | address >> 4;
            r->edx = (r->edx & 0xffff0000) | selector_allocate(m, address, size - 1);
        } else {
            failed = true;
            r->eax = 8;
            r->ebx = (r->ebx & 0xffff0000) | memory_largest(m, DOS_HEAP_START, DOS_HEAP_END) >> 4;
        }
        break;
    }
    case 0x0101:
        failed = !memory_release(m, selector_base(m, (uint16_t)r->edx));
        break;
    case 0x0200:
        set_pair(&r->ecx, &r->edx, m->real_vectors[r->ebx & 0xff]);
        break;
    case 0x0201:
        m->real_vectors[r->ebx & 0xff] = pair(r->ecx, r->edx);
        break;
    case 0x0204:
        r->ecx = m->vectors[r->ebx & 0xff].selector;
        r->edx = m->vectors[r->ebx & 0xff].offset;
        break;
    case 0x0205:
        m->vectors[r->ebx & 0xff] = (Vector){ (uint16_t)r->ecx, r->edx };
        break;
    case 0x0300: { /* Simulate a real-mode interrupt with registers at ES:EDI. */
        uint32_t frame = selector_base(m, r->es) + r->edi;
        Registers real = {
            .edi = load32(m, frame), .esi = load32(m, frame + 4), .ebp = load32(m, frame + 8),
            .ebx = load32(m, frame + 16), .edx = load32(m, frame + 20),
            .ecx = load32(m, frame + 24), .eax = load32(m, frame + 28),
        };
        /* Real-mode segments get descriptors, so that ES works as usual. */
        real.es = SELECTOR_REAL;
        selector_set(m, SELECTOR_REAL, (uint32_t)load16(m, frame + 0x22) << 4, 0xffff, false);
        failed = !real_mode(user, (int)(r->ebx & 0xff), &real);
        store32(m, frame, real.edi);
        store32(m, frame + 4, real.esi);
        store32(m, frame + 8, real.ebp);
        store32(m, frame + 16, real.ebx);
        store32(m, frame + 20, real.edx);
        store32(m, frame + 24, real.ecx);
        store32(m, frame + 28, real.eax);
        store16(m, frame + 32, (uint16_t)real.flags);
        store16(m, frame + 0x22, (uint16_t)(selector_base(m, real.es) >> 4));
        break;
    }
    case 0x0400:
        r->eax = 0x5a;
        r->ebx = 1;
        r->ecx = 4;
        r->edx = 0x0870;
        break;
    case 0x0500: { /* Free memory information. */
        uint32_t buffer = selector_base(m, r->es) + r->edi;
        if (buffer <= MEMORY_SIZE - 0x30)
            memset(m->memory + buffer, 0xff, 0x30);
        uint32_t largest = memory_largest(m, m->extended_start, MEMORY_SIZE);
        store32(m, buffer, largest);
        for (int i = 1; i < 9; ++i)
            store32(m, buffer + 4 * (uint32_t)i, largest / 4096);
        break;
    }
    case 0x0501: {
        uint32_t address = memory_allocate(m, m->extended_start, MEMORY_SIZE, pair(r->ebx, r->ecx));
        failed = !address;
        if (address) {
            set_pair(&r->ebx, &r->ecx, address);
            set_pair(&r->esi, &r->edi, address);
        }
        break;
    }
    case 0x0502:
        failed = !memory_release(m, pair(r->esi, r->edi));
        break;
    case 0x0503: {
        uint32_t address = pair(r->esi, r->edi), size = pair(r->ebx, r->ecx);
        failed = !memory_resize(m, address, size, MEMORY_SIZE);
        if (!failed)
            set_pair(&r->ebx, &r->ecx, address);
        break;
    }
    case 0x0600: case 0x0601: case 0x0602: case 0x0603: case 0x0702: case 0x0703:
        break; /* All memory is present and locked. */
    case 0x0800:
        break; /* Physical addresses are linear addresses. */
    case 0x0900: case 0x0901: case 0x0902: { /* Virtual interrupt state. */
        uint32_t old = r->flags & INTERRUPT_FLAG ? 1 : 0;
        if (function == 0x0900)
            r->flags &= ~(uint32_t)INTERRUPT_FLAG;
        else if (function == 0x0901)
            r->flags |= INTERRUPT_FLAG;
        r->eax = (r->eax & ~0xffu) | old;
        break;
    }
    default:
        fprintf(stderr, "papyrus-legends: unsupported DPMI function %04x\n", function);
        failed = true;
    }
    r->flags = failed ? r->flags | CARRY : r->flags & ~(uint32_t)CARRY;
}

void machine_state(Machine *m, State *s)
{
    static const int wide[] = {
        UC_X86_REG_EAX, UC_X86_REG_EBX, UC_X86_REG_ECX, UC_X86_REG_EDX, UC_X86_REG_ESI,
        UC_X86_REG_EDI, UC_X86_REG_EBP, UC_X86_REG_ESP, UC_X86_REG_EFLAGS,
    };
    static const int narrow[] = {
        UC_X86_REG_CS, UC_X86_REG_SS, UC_X86_REG_DS, UC_X86_REG_ES, UC_X86_REG_FS, UC_X86_REG_GS,
        UC_X86_REG_FPCW, UC_X86_REG_FPSW, UC_X86_REG_FPTAG,
    };
    /* The segments are loaded from the descriptors in memory. */
    state_io(s, m->memory, MEMORY_SIZE);
    if (s->loading)
        uc_ctl_flush_tb(m->uc);
    for (size_t i = 0; i < sizeof wide / sizeof *wide; ++i) {
        uint32_t value = 0;
        uc_reg_read(m->uc, wide[i], &value);
        STATE_IO(s, value);
        if (s->loading)
            uc_reg_write(m->uc, wide[i], &value);
    }
    for (size_t i = 0; i < sizeof narrow / sizeof *narrow; ++i) {
        uint16_t value = 0;
        uc_reg_read(m->uc, narrow[i], &value);
        STATE_IO(s, value);
        if (s->loading)
            uc_reg_write(m->uc, narrow[i], &value);
    }
    for (int i = 0; i < 8; ++i) {
        uint8_t value[16] = { 0 };
        uc_reg_read(m->uc, UC_X86_REG_FP0 + i, value);
        STATE_IO(s, value);
        if (s->loading)
            uc_reg_write(m->uc, UC_X86_REG_FP0 + i, value);
    }
    STATE_IO(s, m->vectors);
    STATE_IO(s, m->real_vectors);
    STATE_IO(s, m->next_selector);
    STATE_IO(s, m->blocks);
    STATE_IO(s, m->block_count);
    STATE_IO(s, m->extended_start);
}
