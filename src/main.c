/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#define _GNU_SOURCE

#include <ctype.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <epoxy/gl.h>

#include "dos.h"
#include "game.h"
#include "input.h"
#include "le.h"
#include "machine.h"
#include "pad.h"
#include "render.h"
#include "scene.h"
#include "sound.h"
#include "unpatch.h"
#include "video.h"

enum {
    IRQ_TIMER = 0,
    IRQ_KEYBOARD = 1,
    IRQ_SOUND = 7,
    PIT_HZ = 1193182,
    FRAME_NS = 1000000000 / 70,
    CLOCK_INTERVAL = 128, /* Basic blocks between looks at the host clock. */
    MAX_STEPS = 256,
    MAX_EVENTS = 256,
    WATCH_LIMIT = 1000,
};

typedef enum { STEP_KEY_DOWN, STEP_KEY_UP, STEP_SHOT, STEP_DUMP, STEP_AXIS, STEP_BUTTON, STEP_QUIT } StepType;

typedef struct {
    uint64_t time;
    StepType type;
    SDL_Scancode key;
    int number, value; /* Gamepad axis or button. */
    char path[256];
} Step;

/* The emulator runs in a thread of its own. The main thread has the window. */
typedef struct {
    Machine machine;
    Dos dos;
    Input input;
    Pad pad;
    SDL_Joystick *virtual_pad;
    uint64_t last_controls, last_flip;
    unsigned flips;
    bool known;
    Sound *sound;

    uint32_t entry;
    uint64_t start, now, next_frame;
    unsigned countdown;
    uint32_t block_address;
    bool stopping;
    int watch_count;

    /* 8259 */
    uint8_t irq_pending, irq_service, irq_mask;
    /* 8253 channel 0 */
    uint32_t pit_divisor;
    uint8_t pit_control, pit_low;
    bool pit_high_next, pit_latched;
    uint16_t pit_latch;
    uint64_t pit_start, pit_next;

    uint8_t dac[768];
    unsigned dac_write, dac_read;
    SceneCapture capture;

    /* From the main thread to the emulator. */
    SDL_Mutex *lock;
    SDL_Event events[MAX_EVENTS];
    int event_count;
    SDL_AtomicInt quit;
    /* A picture to save, from the emulator to the main thread. */
    char shot[256];
    bool shot_wanted;
    SDL_Condition *shot_saved;

    Step steps[MAX_STEPS];
    int step_count, step_next;
    bool needs_pad;
} Host;

typedef struct {
    Host *host;
    Video video;
    Renderer renderer;
    bool has_renderer;
    unsigned pictures;
} Display;

static uint64_t pit_period(const Host *h)
{
    return (uint64_t)h->pit_divisor * 1000000000 / PIT_HZ;
}

/* Interrupts */

static bool real_mode_interrupt(int vector, Registers *r)
{
    if (vector == 0x21 && (r->eax >> 8 & 0xff) == 0x48) {
        /* The memory manager asks how much conventional memory is left. */
        r->flags = CARRY;
        r->eax = 8;
        r->ebx = 0x6000; /* 384 KiB, which it then allocates through DPMI. */
        return true;
    }
    fprintf(stderr, "indycar: unsupported real-mode interrupt %02x (eax=%08x)\n", vector, r->eax);
    r->flags = CARRY;
    return true;
}

static void mouse_interrupt(Host *h, Registers *r)
{
    Input *in = &h->input;
    switch (r->eax & 0xffff) {
    case 0:
        r->eax = 0xffff;
        r->ebx = 2;
        break;
    case 3:
        r->ebx = in->mouse_buttons;
        r->ecx = (uint32_t)in->mouse_x;
        r->edx = (uint32_t)in->mouse_y;
        break;
    case 4:
        in->mouse_x = (int16_t)r->ecx;
        in->mouse_y = (int16_t)r->edx;
        break;
    case 11: {
        int x = (int)in->motion_x, y = (int)in->motion_y;
        in->motion_x -= (float)x;
        in->motion_y -= (float)y;
        r->ecx = (uint32_t)x & 0xffff;
        r->edx = (uint32_t)y & 0xffff;
        break;
    }
    }
}

static void default_handler(Host *h, int vector)
{
    Machine *m = &h->machine;
    if (vector == 8) {
        store32(m, 0x46c, load32(m, 0x46c) + 1);
        h->irq_service &= (uint8_t)~1;
    } else if (vector >= 9 && vector < 16) {
        h->irq_service &= (uint8_t)~(1 << (vector - 8));
    }
}

static void on_interrupt(uc_engine *uc, uint32_t vector, void *user)
{
    Host *h = user;
    Machine *m = &h->machine;
    Registers r;
    machine_get_registers(m, &r);
    if (m->trace && vector != STUB_INTERRUPT && vector != 0x33)
        fprintf(stderr, "int %02x eax=%08x ebx=%08x ecx=%08x edx=%08x\n", vector, r.eax, r.ebx, r.ecx, r.edx);

    switch (vector) {
    case STUB_INTERRUPT: {
        uint32_t eip;
        uc_reg_read(uc, UC_X86_REG_EIP, &eip);
        default_handler(h, (int)((eip - STUB_ADDRESS) / 4));
        return;
    }
    case 0x10:
        if (!(r.eax >> 8 & 0xff)) {
            m->memory[0x449] = (uint8_t)r.eax;
            if (!(r.eax & 0x80))
                memset(m->memory + 0xa0000, 0, 65536);
        }
        break;
    case 0x11:
        r.eax = load16(m, 0x410);
        break;
    case 0x15:
        r.eax = (r.eax & 0xffff0000) | 0x8600;
        r.flags |= CARRY;
        break;
    case 0x16:
        r.eax = 0;
        r.flags |= 0x40;
        break;
    case 0x21:
        dos_interrupt(&h->dos, m, &r);
        if (m->exited)
            uc_emu_stop(uc);
        break;
    case 0x31:
        dpmi_interrupt(m, &r, real_mode_interrupt);
        break;
    case 0x33:
        mouse_interrupt(h, &r);
        break;
    default: {
        uint32_t eip;
        uc_reg_read(uc, UC_X86_REG_EIP, &eip);
        fprintf(stderr, "indycar: unexpected interrupt %02x at %08x (image %08x)\n", vector, eip,
                eip - IMAGE_DELTA);
        m->exited = true;
        m->exit_code = 1;
        uc_emu_stop(uc);
        return;
    }
    }
    machine_set_registers(m, &r);
}

/* Ports */

static void pit_reload(Host *h, uint32_t divisor)
{
    h->pit_divisor = divisor ? divisor : 65536;
    h->pit_start = SDL_GetTicksNS() - h->start;
    h->pit_next = h->pit_start + pit_period(h);
}

static uint16_t pit_count(const Host *h)
{
    uint64_t ticks = (SDL_GetTicksNS() - h->start - h->pit_start) * PIT_HZ / 1000000000;
    /* Mode 3 counts down by two. */
    if ((h->pit_control >> 1 & 3) == 3)
        ticks *= 2;
    return (uint16_t)(h->pit_divisor - ticks % h->pit_divisor);
}

static uint32_t on_in(uc_engine *uc, uint32_t port, int size, void *user)
{
    (void)uc;
    (void)size;
    Host *h = user;
    if (sound_owns_port(port))
        return sound_read(h->sound, port, h->now);
    switch (port) {
    case 0x20:
        return h->irq_pending;
    case 0x21:
        return h->irq_mask;
    case 0x40: {
        uint16_t count = h->pit_latched ? h->pit_latch : pit_count(h);
        h->pit_high_next = !h->pit_high_next;
        if (h->pit_high_next)
            return count & 0xff;
        h->pit_latched = false;
        return count >> 8;
    }
    case 0x60:
        return h->input.key_data;
    case 0x61:
        return 0x30;
    case 0x64:
        return 0x14;
    case 0x3c9: {
        unsigned at = h->dac_read++ % 768;
        return h->dac[at];
    }
    case 0x3da:
        /* 70 Hz frames with a blanking period of about 1.3 ms. */
        return (h->now % FRAME_NS) > FRAME_NS * 10ull / 11 ? 9 : 0;
    }
    return 0xff;
}

static void on_out(uc_engine *uc, uint32_t port, int size, uint32_t value, void *user)
{
    (void)uc;
    (void)size;
    Host *h = user;
    if (sound_owns_port(port)) {
        sound_write(h->sound, port, (uint8_t)value, h->now);
        return;
    }
    if (port >= 0xe0 && port < 0xe8 && scene_port(&h->capture, port))
        return;
    switch (port) {
    case 0x20:
        if ((value & 0xf8) == 0x60)
            h->irq_service &= (uint8_t)~(1u << (value & 7));
        else if (value & 0x20)
            h->irq_service &= (uint8_t)(h->irq_service - 1); /* Highest priority. */
        break;
    case 0x21:
        h->irq_mask = (uint8_t)value;
        break;
    case 0x40:
        if (h->pit_high_next)
            pit_reload(h, (value & 0xff) << 8 | h->pit_low);
        else
            h->pit_low = (uint8_t)value;
        h->pit_high_next = !h->pit_high_next;
        break;
    case 0x43:
        if (value >> 6)
            break;
        if (value & 0x30) {
            h->pit_control = (uint8_t)value;
        } else {
            h->pit_latch = pit_count(h);
            h->pit_latched = true;
        }
        h->pit_high_next = false;
        break;
    case 0x3c7:
        h->dac_read = (value & 0xff) * 3;
        break;
    case 0x3c8:
        h->dac_write = (value & 0xff) * 3;
        break;
    case 0x3c9:
        h->dac[h->dac_write++ % 768] = value & 63;
        break;
    }
}

/* Host events */

static void handle_event(Host *h, const SDL_Event *event)
{
    Input *in = &h->input;
    pad_event(&h->pad, in, event, h->now);
    switch (event->type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        input_key(in, event->key.scancode, event->key.down);
        break;
    case SDL_EVENT_MOUSE_MOTION:
        in->mouse_x = SDL_clamp((int)event->motion.x, 0, 639);
        in->mouse_y = SDL_clamp((int)event->motion.y, 0, 199);
        in->motion_x += event->motion.xrel;
        in->motion_y += event->motion.yrel;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
        unsigned bit = event->button.button == SDL_BUTTON_LEFT ? 1
                       : event->button.button == SDL_BUTTON_RIGHT ? 2 : 0;
        if (event->button.down)
            in->mouse_buttons |= bit;
        else
            in->mouse_buttons &= ~bit;
        break;
    }
    }
}

static void handle_events(Host *h)
{
    SDL_LockMutex(h->lock);
    for (int i = 0; i < h->event_count; ++i)
        handle_event(h, &h->events[i]);
    h->event_count = 0;
    SDL_UnlockMutex(h->lock);
}

/* Lets the main thread save the picture that it shows next. */
static void save_shot(Host *h, const char *path)
{
    SDL_LockMutex(h->lock);
    snprintf(h->shot, sizeof h->shot, "%s", path);
    h->shot_wanted = true;
    while (h->shot_wanted && !SDL_GetAtomicInt(&h->quit))
        SDL_WaitConditionTimeout(h->shot_saved, h->lock, 100);
    SDL_UnlockMutex(h->lock);
}

static void run_steps(Host *h)
{
    while (h->step_next < h->step_count && h->steps[h->step_next].time <= h->now) {
        const Step *step = &h->steps[h->step_next++];
        switch (step->type) {
        case STEP_KEY_DOWN:
        case STEP_KEY_UP:
            input_key(&h->input, step->key, step->type == STEP_KEY_DOWN);
            break;
        case STEP_SHOT:
            save_shot(h, step->path);
            break;
        case STEP_DUMP: {
            FILE *file = fopen(step->path, "wb");
            if (!file || fwrite(h->machine.memory, 1, MEMORY_SIZE, file) != MEMORY_SIZE)
                perror(step->path);
            if (file)
                fclose(file);
            break;
        }
        case STEP_AXIS:
            SDL_SetJoystickVirtualAxis(h->virtual_pad, step->number, (Sint16)step->value);
            break;
        case STEP_BUTTON:
            SDL_SetJoystickVirtualButton(h->virtual_pad, step->number, step->value);
            break;
        case STEP_QUIT:
            h->machine.exited = true;
            break;
        }
    }
}

/* Pits and menus use the pad differently. */
static PadMode pad_mode(const Host *h)
{
    const Machine *m = &h->machine;
    if (!h->known)
        return PAD_MENU;
    bool driving = h->last_controls && h->now - h->last_controls < 300000000;
    if (!driving)
        return h->last_controls && game32(m, GAME_PAUSED) && h->pad.mode != PAD_MENU ? h->pad.mode
                                                                                   : PAD_MENU;
    return game32(m, GAME_SPEED) < 20 ? PAD_PIT : PAD_DRIVING;
}

static void service_devices(Host *h)
{
    h->now = SDL_GetTicksNS() - h->start;
    if (h->now >= h->pit_next) {
        h->irq_pending |= 1 << IRQ_TIMER;
        h->pit_next += pit_period(h);
        /* Catch up after short stalls only. */
        if (h->now > h->pit_next + 100000000)
            h->pit_next = h->now;
    }
    if (sound_update(h->sound, h->now))
        h->irq_pending |= 1 << IRQ_SOUND;
    if (input_key_pending(&h->input) && !((h->irq_pending | h->irq_service) & 1 << IRQ_KEYBOARD)) {
        input_key_next(&h->input);
        h->irq_pending |= 1 << IRQ_KEYBOARD;
    }
    if (h->now >= h->next_frame) {
        h->next_frame = SDL_max(h->next_frame + FRAME_NS, h->now);
        if (SDL_GetAtomicInt(&h->quit))
            h->machine.exited = true;
        handle_events(h);
        h->pad.mode = pad_mode(h);
        pad_update(&h->pad, &h->input, h->now);
        /* Between flips the screen may hold parts of two frames. */
        if (!h->last_flip || h->now - h->last_flip > 100000000)
            scene_publish(&h->capture, h->machine.memory + 0xa0000, h->dac, SDL_GetTicksNS(), false);
        run_steps(h);
    }
}

static int deliverable_irq(const Host *h)
{
    unsigned ready = h->irq_pending & ~h->irq_mask;
    for (int irq = 0; irq < 8; ++irq) {
        if (h->irq_service >> irq & 1)
            return -1;
        if (ready >> irq & 1)
            return irq;
    }
    return -1;
}

static void on_block(uc_engine *uc, uint64_t address, uint32_t size, void *user)
{
    (void)size;
    Host *h = user;
    if (--h->countdown)
        return;
    h->countdown = CLOCK_INTERVAL;
    service_devices(h);
    /* Stopping costs several microseconds, so only do it for a reason. */
    uint32_t flags;
    uc_reg_read(uc, UC_X86_REG_EFLAGS, &flags);
    if (!h->machine.exited && (!(flags & INTERRUPT_FLAG) || deliverable_irq(h) < 0))
        return;
    h->block_address = (uint32_t)address;
    h->stopping = true;
    uc_emu_stop(uc);
}

static bool on_invalid(uc_engine *uc, uc_mem_type type, uint64_t address, int size, int64_t value,
                       void *user)
{
    (void)value;
    (void)user;
    uint32_t eip;
    uc_reg_read(uc, UC_X86_REG_EIP, &eip);
    fprintf(stderr, "indycar: invalid memory access %d to %08llx (%d bytes) at %08x (image %08x)\n",
            (int)type, (unsigned long long)address, size, eip, eip - IMAGE_DELTA);
    return false;
}

static void enter_irq(Host *h, int irq, uint32_t *eip)
{
    Machine *m = &h->machine;
    uint32_t esp, flags;
    uint16_t cs, ss;
    uc_reg_read(m->uc, UC_X86_REG_ESP, &esp);
    uc_reg_read(m->uc, UC_X86_REG_EFLAGS, &flags);
    uc_reg_read(m->uc, UC_X86_REG_CS, &cs);
    uc_reg_read(m->uc, UC_X86_REG_SS, &ss);
    uint32_t base = selector_base(m, ss);
    store32(m, base + esp - 4, flags);
    store32(m, base + esp - 8, cs);
    store32(m, base + esp - 12, *eip);
    esp -= 12;
    flags &= ~(uint32_t)INTERRUPT_FLAG;
    uc_reg_write(m->uc, UC_X86_REG_ESP, &esp);
    uc_reg_write(m->uc, UC_X86_REG_EFLAGS, &flags);
    *eip = m->vectors[8 + irq].offset;
    h->irq_pending &= (uint8_t)~(1u << irq);
    h->irq_service |= (uint8_t)(1u << irq);
}

static bool run(Host *h, uint32_t entry)
{
    Machine *m = &h->machine;
    uint32_t eip = entry;
    while (!m->exited) {
        h->stopping = false;
        uc_err error = uc_emu_start(m->uc, eip, 0xffffffff, 0, 0);
        if (error) {
            uc_reg_read(m->uc, UC_X86_REG_EIP, &eip);
            fprintf(stderr, "indycar: CPU stopped at %08x (image %08x): %s\n", eip,
                    eip - IMAGE_DELTA, uc_strerror(error));
            return false;
        }
        eip = h->block_address;
        if (!h->stopping)
            uc_reg_read(m->uc, UC_X86_REG_EIP, &eip);
        if (m->exited && m->trace)
            fprintf(stderr, "stopped at image %08x, irq pending %02x service %02x mask %02x\n",
                    eip - IMAGE_DELTA, h->irq_pending, h->irq_service, h->irq_mask);
        uint32_t flags;
        uc_reg_read(m->uc, UC_X86_REG_EFLAGS, &flags);
        int irq = flags & INTERRUPT_FLAG ? deliverable_irq(h) : -1;
        if (irq >= 0)
            enter_irq(h, irq, &eip);
    }
    return true;
}

/* INDY_WATCH=ADDRESS[,ADDRESS...] logs executed instructions and memory
   writes at image addresses. */
static void on_watch(uc_engine *uc, uint64_t address, uint32_t size, void *user)
{
    (void)size;
    Host *h = user;
    if (h->watch_count++ >= WATCH_LIMIT)
        return;
    Registers r;
    uint32_t esp;
    machine_get_registers(&h->machine, &r);
    uc_reg_read(uc, UC_X86_REG_ESP, &esp);
    fprintf(stderr, "%8.3f at %05x: eax=%x ebx=%x ecx=%x edx=%x esi=%x edi=%x ebp=%x from %05x\n",
            (double)h->now / 1e9, (unsigned)address - IMAGE_DELTA, r.eax, r.ebx, r.ecx, r.edx, r.esi,
            r.edi, r.ebp, load32(&h->machine, esp) - IMAGE_DELTA);
}

static void on_watch_write(uc_engine *uc, uc_mem_type type, uint64_t address, int size,
                           int64_t value, void *user)
{
    (void)type;
    Host *h = user;
    if (h->watch_count++ >= WATCH_LIMIT)
        return;
    uint32_t eip;
    uc_reg_read(uc, UC_X86_REG_EIP, &eip);
    fprintf(stderr, "%8.3f %05x = %llx (%d bytes) near %05x\n", (double)h->now / 1e9,
            (unsigned)address - IMAGE_DELTA, (unsigned long long)value, size, eip - IMAGE_DELTA);
}

static void add_watches(Host *h, const char *list)
{
    while (list && *list) {
        char *end;
        uint64_t address = strtoul(list, &end, 16) + IMAGE_DELTA;
        uc_hook hook;
        uc_hook_add(h->machine.uc, &hook, UC_HOOK_CODE, (void *)on_watch, h, address, address);
        uc_hook_add(h->machine.uc, &hook, UC_HOOK_MEM_WRITE, (void *)on_watch_write, h, address,
                    address + 3);
        list = *end ? end + 1 : end;
    }
}

static void on_flag_sync(uc_engine *uc, uint64_t address, uint32_t size, void *user)
{
    (void)uc;
    (void)address;
    (void)size;
    (void)user;
}

/* Unicorn 2.1.4 loses the zero flag when LOOPE ends because ECX reached
   zero. The joystick loop tests it next and would start over with 2^32
   rounds. Any code hook on the instruction stores the flags first. */
static void work_around_loope(Host *h, uint32_t end)
{
    static const uint8_t code[] = {
        0x3a, 0xc4, /* cmp al,ah */
        0xe1, 0xdc, /* loope */
        0x74, 0x12, /* je */
    };
    const uint8_t *found = memmem(h->machine.memory + IMAGE_DELTA, end - IMAGE_DELTA, code, sizeof code);
    if (!found)
        return;
    uint64_t address = (uint64_t)(found - h->machine.memory) + 2;
    uc_hook hook;
    uc_hook_add(h->machine.uc, &hook, UC_HOOK_CODE, (void *)on_flag_sync, NULL, address, address);
}

static void on_controls(uc_engine *uc, uint64_t address, uint32_t size, void *user)
{
    (void)uc;
    (void)size;
    Host *h = user;
    if (address == GAME_CONTROLS + IMAGE_DELTA) {
        pad_controls_begin(&h->machine);
    } else {
        h->last_controls = h->now;
        pad_controls_apply(&h->pad, &h->machine, &h->input);
    }
}

static void on_flipped(uc_engine *uc, uint64_t address, uint32_t size, void *user)
{
    (void)uc;
    (void)address;
    (void)size;
    Host *h = user;
    scene_publish(&h->capture, h->machine.memory + 0xa0000, h->dac, SDL_GetTicksNS(), true);
    h->last_flip = h->now;
    ++h->flips;
}

static void on_set_view(uc_engine *uc, uint64_t address, uint32_t size, void *user)
{
    (void)uc;
    (void)address;
    (void)size;
    scene_view_changed(&((Host *)user)->capture);
}

static void on_push(uc_engine *uc, uint64_t address, uint32_t size, void *user)
{
    (void)uc;
    (void)size;
    scene_push(&((Host *)user)->capture, (uint32_t)address - IMAGE_DELTA);
}

static void add_game_hook(Host *h, uint32_t address, uc_cb_hookcode_t callback)
{
    uc_hook hook;
    address += IMAGE_DELTA;
    uc_hook_add(h->machine.uc, &hook, UC_HOOK_CODE, (void *)callback, h, address, address);
}

/* Hooks inside the game itself, which need the release they were made for. */
static void add_game_hooks(Host *h)
{
    h->known = game_known(&h->machine);
    if (!h->known) {
        fprintf(stderr, "indycar: this is not version 1.05, so 3D and analog driving are off\n");
        return;
    }
    add_game_hook(h, GAME_CONTROLS, on_controls);
    add_game_hook(h, GAME_CONTROLS_READ, on_controls);
    add_game_hook(h, GAME_FLIPPED, on_flipped);
    add_game_hook(h, GAME_SET_VIEW, on_set_view);
    add_game_hook(h, GAME_PUSH_CAMERA, on_push);
    add_game_hook(h, GAME_PUSH_OBJECT, on_push);
    add_game_hook(h, GAME_PUSHED, on_push);
}

static bool add_hooks(Host *h)
{
    uc_engine *uc = h->machine.uc;
    uc_hook hook;
    return !uc_hook_add(uc, &hook, UC_HOOK_INTR, (void *)on_interrupt, h, 1, 0) &&
           !uc_hook_add(uc, &hook, UC_HOOK_INSN, (void *)on_in, h, 1, 0, UC_X86_INS_IN) &&
           !uc_hook_add(uc, &hook, UC_HOOK_INSN, (void *)on_out, h, 1, 0, UC_X86_INS_OUT) &&
           !uc_hook_add(uc, &hook, UC_HOOK_BLOCK, (void *)on_block, h, 1, 0) &&
           !uc_hook_add(uc, &hook, UC_HOOK_MEM_INVALID, (void *)on_invalid, h, 1, 0);
}

/* Each line is "SECONDS key NAME", "down NAME", "up NAME", "shot FILE",
   "dump FILE" for guest memory, "axis NAME VALUE" and "button NAME" for a
   virtual gamepad, or "quit". A key press lasts 80 ms. */
static bool load_script(Host *h, const char *path)
{
    FILE *file = fopen(path, "r");
    if (!file) {
        perror(path);
        return false;
    }
    char line[512];
    int number = 0;
    bool ok = true;
    while (ok && fgets(line, sizeof line, file)) {
        ++number;
        double seconds;
        char command[16] = "", argument[256] = "";
        if (line[strspn(line, " \t\r\n")] == '\0' || line[0] == '#')
            continue;
        if (sscanf(line, "%lf %15s %255[^\r\n]", &seconds, command, argument) < 2 ||
            h->step_count + 2 > MAX_STEPS) {
            ok = false;
            break;
        }
        Step step = { .time = (uint64_t)(seconds * 1e9) };
        snprintf(step.path, sizeof step.path, "%s", argument);
        step.key = SDL_GetScancodeFromName(argument);
        bool press = !strcmp(command, "key") || !strcmp(command, "button");
        if (!strcmp(command, "axis") || !strcmp(command, "button")) {
            char name[32] = "";
            float amount = 1;
            bool axis = command[0] == 'a';
            int count = sscanf(argument, "%31s %f", name, &amount);
            step.type = axis ? STEP_AXIS : STEP_BUTTON;
            step.value = axis ? (int)(amount * 32767) : 1;
            step.number = axis ? (int)SDL_GetGamepadAxisFromString(name)
                               : (int)SDL_GetGamepadButtonFromString(name);
            ok = count >= 1 && step.number >= 0;
            h->needs_pad = true;
        } else if (press || !strcmp(command, "down"))
            step.type = STEP_KEY_DOWN;
        else if (!strcmp(command, "up"))
            step.type = STEP_KEY_UP;
        else if (!strcmp(command, "shot"))
            step.type = STEP_SHOT;
        else if (!strcmp(command, "dump"))
            step.type = STEP_DUMP;
        else if (!strcmp(command, "quit"))
            step.type = STEP_QUIT;
        else
            ok = false;
        if ((step.type == STEP_KEY_DOWN || step.type == STEP_KEY_UP) && !step.key)
            ok = false;
        h->steps[h->step_count++] = step;
        if (press) {
            step.time += 80000000;
            step.value = 0;
            if (step.type == STEP_KEY_DOWN)
                step.type = STEP_KEY_UP;
            h->steps[h->step_count++] = step;
        }
    }
    fclose(file);
    if (!ok)
        fprintf(stderr, "%s:%d: invalid script line\n", path, number);
    /* Insertion sort keeps lines with the same time in order. */
    for (int i = 1; i < h->step_count; ++i) {
        Step step = h->steps[i];
        int at = i;
        for (; at > 0 && h->steps[at - 1].time > step.time; --at)
            h->steps[at] = h->steps[at - 1];
        h->steps[at] = step;
    }
    return ok;
}

static uint8_t *read_file(const char *path, size_t *size)
{
    FILE *file = fopen(path, "rb");
    if (!file) {
        perror(path);
        return NULL;
    }
    struct stat info;
    uint8_t *data = NULL;
    if (fstat(fileno(file), &info) == 0 && S_ISREG(info.st_mode) && info.st_size > 0) {
        *size = (size_t)info.st_size;
        data = malloc(*size);
        if (data && fread(data, 1, *size, file) != *size) {
            free(data);
            data = NULL;
        }
    }
    if (!data)
        fprintf(stderr, "indycar: could not read %s\n", path);
    fclose(file);
    return data;
}

static int emulate(void *user)
{
    Host *h = user;
    h->start = SDL_GetTicksNS();
    pit_reload(h, 0);
    bool ok = run(h, h->entry);
    SDL_SetAtomicInt(&h->quit, 1);
    return ok;
}

/* The main thread */

static void window_event(Display *d, SDL_Event *event)
{
    Host *h = d->host;
    switch (event->type) {
    case SDL_EVENT_QUIT:
        SDL_SetAtomicInt(&h->quit, 1);
        return;
    case SDL_EVENT_KEY_DOWN:
        if (event->key.mod & SDL_KMOD_ALT && event->key.scancode == SDL_SCANCODE_RETURN) {
            bool fullscreen = SDL_GetWindowFlags(d->video.window) & SDL_WINDOW_FULLSCREEN;
            if (!event->key.repeat)
                SDL_SetWindowFullscreen(d->video.window, !fullscreen);
            return;
        }
        if (event->key.scancode == SDL_SCANCODE_F12) {
            if (!event->key.repeat && d->has_renderer && h->known)
                h->capture.wanted = !h->capture.wanted;
            return;
        }
        break;
    case SDL_EVENT_MOUSE_MOTION: {
        /* The game sees 640x200 positions. */
        int x, y, width, height;
        float scale = SDL_GetWindowPixelDensity(d->video.window);
        video_viewport(&d->video, &x, &y, &width, &height);
        if (!width || !height)
            return;
        event->motion.x = (event->motion.x * scale - (float)x) * 640 / (float)width;
        event->motion.y = (event->motion.y * scale - (float)y) * 200 / (float)height;
        break;
    }
    }
    SDL_LockMutex(h->lock);
    if (h->event_count < MAX_EVENTS)
        h->events[h->event_count++] = *event;
    SDL_UnlockMutex(h->lock);
}

static void draw(Display *d)
{
    Host *h = d->host;
    Video *v = &d->video;
    const Scene *scene = h->capture.current;
    video_palette(v, scene->dac);
    if (!v->program)
        return;
    video_begin(v);
    if (d->has_renderer && scene->segment_count) {
        int left, top, width, height;
        video_viewport(v, &left, &top, &width, &height);
        render_pose(&d->renderer, h->capture.previous, scene, SDL_GetTicksNS());
        for (int i = 0; i < scene->segment_count; ++i) {
            const SceneSegment *segment = &scene->segments[i];
            video_draw(v, segment->background, KEY_COLOR);
            int x = left + segment->x * width / VGA_WIDTH;
            int y = top + (VGA_HEIGHT - segment->y - segment->height) * height / VGA_HEIGHT;
            glViewport(x, y, segment->width * width / VGA_WIDTH, segment->height * height / VGA_HEIGHT);
            render_segment(&d->renderer, &h->capture, scene, segment, v->colors, NULL);
            glViewport(left, top, width, height);
        }
        video_draw(v, scene->screen, KEY_COLOR);
    } else {
        video_draw(v, scene->screen, -1);
    }
}

static void show(Display *d)
{
    Host *h = d->host;
    while (!SDL_GetAtomicInt(&h->quit)) {
        SDL_Event event;
        while (SDL_PollEvent(&event))
            window_event(d, &event);
        /* Read the wish first, so that the picture is at least as new. */
        SDL_LockMutex(h->lock);
        bool shot = h->shot_wanted;
        SDL_UnlockMutex(h->lock);
        uint64_t start = SDL_GetTicksNS();
        scene_take(&h->capture);
        if (h->capture.current) {
            draw(d);
            if (shot) {
                if (!video_save(&d->video, h->capture.current->screen, h->shot))
                    fprintf(stderr, "indycar: %s: %s\n", h->shot, SDL_GetError());
                SDL_LockMutex(h->lock);
                h->shot_wanted = false;
                SDL_SignalCondition(h->shot_saved);
                SDL_UnlockMutex(h->lock);
            }
            if (d->video.program)
                video_end(&d->video);
        }
        /* Without vertical sync, limit the rate. */
        uint64_t used = SDL_GetTicksNS() - start;
        if (used < 4000000)
            SDL_DelayNS(4000000 - used);
        ++d->pictures;
    }
}

static void usage(void)
{
    puts("Run the DOS version of IndyCar Racing (1993) on Linux.\n\n"
         "Usage: indycar [OPTIONS] GAME_DIRECTORY|INDYCAR.EXE [DOS_ARGUMENTS...]\n\n"
         "  --fullscreen    Start in fullscreen mode.\n"
         "  --mute          Run without sound.\n"
         "  --software      Draw the 3D views like the original. F12 switches.\n"
         "  --script FILE   Press keys and save screenshots at set times.\n"
         "  -h, --help      Show this help and exit.\n\n"
         "Settings are kept in $XDG_CONFIG_HOME/indycar-racing, other files that\n"
         "the game writes in $XDG_STATE_HOME/indycar-racing. The game directory is\n"
         "never changed. INDY_TRACE=1 logs DOS calls.");
}

int main(int argc, char **argv)
{
    enum { OPTION_MUTE = 256, OPTION_SCRIPT, OPTION_FULLSCREEN, OPTION_SOFTWARE };
    static const struct option options[] = {
        { "fullscreen", no_argument, NULL, OPTION_FULLSCREEN },
        { "help", no_argument, NULL, 'h' },
        { "mute", no_argument, NULL, OPTION_MUTE },
        { "script", required_argument, NULL, OPTION_SCRIPT },
        { "software", no_argument, NULL, OPTION_SOFTWARE },
        { 0 },
    };
    const char *script = NULL;
    bool software = false, mute = false, fullscreen = false;
    int option;
    while ((option = getopt_long(argc, argv, "+h", options, NULL)) != -1) {
        switch (option) {
        case 'h': usage(); return 0;
        case OPTION_MUTE: mute = true; break;
        case OPTION_SCRIPT: script = optarg; break;
        case OPTION_SOFTWARE: software = true; break;
        case OPTION_FULLSCREEN: fullscreen = true; break;
        default: return 2;
        }
    }
    if (optind >= argc) {
        usage();
        return 2;
    }

    /* Accept the executable or its directory. */
    char *directory = strdup(argv[optind]);
    char *program = NULL;
    struct stat info;
    if (!directory || stat(directory, &info) < 0) {
        perror(argv[optind]);
        return 1;
    }
    if (S_ISDIR(info.st_mode)) {
        static const char *const names[] = { "INDYCAR.EXE", "indycar.exe", "Indycar.exe" };
        for (size_t i = 0; i < SDL_arraysize(names) && !program; ++i) {
            SDL_asprintf(&program, "%s/%s", directory, names[i]);
            if (program && stat(program, &info) < 0) {
                SDL_free(program);
                program = NULL;
            }
        }
        if (!program) {
            fprintf(stderr, "indycar: no INDYCAR.EXE in %s\n", directory);
            return 1;
        }
    } else {
        program = SDL_strdup(directory);
        char *slash = strrchr(directory, '/');
        if (slash == directory)
            slash[1] = '\0';
        else if (slash)
            *slash = '\0';
        else
            strcpy(directory, ".");
    }

    char arguments[127] = "";
    for (int i = optind + 1; i < argc; ++i) {
        size_t used = strlen(arguments);
        snprintf(arguments + used, sizeof arguments - used, " %s", argv[i]);
    }

    static Host host;
    Host *h = &host;
    size_t size = 0;
    uint8_t *file = read_file(program, &size);
    char *config = dos_user_directory("XDG_CONFIG_HOME", "/.config");
    char *state = dos_user_directory("XDG_STATE_HOME", "/.local/state");
    LeImage image;
    if (!file || !config || !state || (script && !load_script(h, script)) ||
        !machine_init(&h->machine, arguments) ||
        !le_load(file, size, h->machine.memory, MEMORY_SIZE, IMAGE_DELTA, SELECTOR_DATA, &image) ||
        !dos_init(&h->dos, directory, config, state) || !add_hooks(h))
        return 1;
    free(file);
    h->machine.trace = getenv("INDY_TRACE") != NULL;
    int changed = getenv("INDY_NO_UNPATCH") ? 0 : unpatch_code(&h->machine, &image, &image.end);
    if (h->machine.trace)
        fprintf(stderr, "rewrote %d self-modified instructions\n", changed);
    free(image.fixups);
    h->machine.extended_start = (image.end + 0xffff) & ~0xffffu;
    uc_reg_write(h->machine.uc, UC_X86_REG_ESP, &image.stack);

    SDL_SetAppMetadata("IndyCar Racing", "0.1.0", "indycar-racing");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        fprintf(stderr, "indycar: SDL: %s\n", SDL_GetError());
        return 1;
    }
    static Display display;
    Display *d = &display;
    d->host = h;
    h->lock = SDL_CreateMutex();
    h->shot_saved = SDL_CreateCondition();
    if (!h->lock || !h->shot_saved || !scene_open(&h->capture, &h->machine))
        return 1;
    d->has_renderer = video_open(&d->video, false) && render_open(&d->renderer);
    if (h->needs_pad) {
        SDL_VirtualJoystickDesc desc;
        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
        desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        desc.name = "Script";
        h->pad.only = SDL_AttachVirtualJoystick(&desc);
        h->virtual_pad = SDL_OpenJoystick(h->pad.only);
        /* Trigger axes rest at their minimum. */
        SDL_SetJoystickVirtualAxis(h->virtual_pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, -32768);
        SDL_SetJoystickVirtualAxis(h->virtual_pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, -32768);
    }
    if (fullscreen && d->video.window)
        SDL_SetWindowFullscreen(d->video.window, true);
    if (d->video.window)
        SDL_HideCursor();
    h->sound = sound_open(h->machine.memory, MEMORY_SIZE, mute);
    if (!h->sound)
        return 1;

    work_around_loope(h, image.end);
    add_game_hooks(h);
    add_watches(h, getenv("INDY_WATCH"));
    h->countdown = CLOCK_INTERVAL;
    h->pit_control = 0x36;
    h->entry = image.entry;
    if (h->known && d->has_renderer && !software)
        scene_enable(&h->capture, true);
    SDL_Thread *thread = SDL_CreateThread(emulate, "emulator", h);
    if (!thread)
        return 1;
    show(d);
    int ok = 0;
    SDL_WaitThread(thread, &ok);

    if (h->machine.trace)
        fprintf(stderr, "%u frames, %u pictures, %d textures in %.1f s\n", h->flips,
                d->pictures, h->capture.texture_count, (double)h->now / 1e9);
    pad_close(&h->pad);
    sound_close(h->sound);
    dos_close(&h->dos);
    machine_close(&h->machine);
    scene_close(&h->capture);
    render_close(&d->renderer);
    video_close(&d->video);
    SDL_Quit();
    free(config);
    free(state);
    free(directory);
    SDL_free(program);
    return ok ? h->machine.exit_code : 1;
}
