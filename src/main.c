/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE

#include <ctype.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#include "display.h"
#include "dos.h"
#include "game.h"
#include "input.h"
#include "le.h"
#include "machine.h"
#include "menu.h"
#include "pad.h"
#include "picker.h"
#include "platform.h"
#include "scene.h"
#include "settings.h"
#include "sound.h"
#include "state.h"
#include "svga.h"
#include "unpatch.h"
#include "video.h"

enum {
    IRQ_TIMER = 0,
    IRQ_KEYBOARD = 1,
    IRQ_SOUND = 7,
    PIT_HZ = 1193182,
    FRAME_NS = 1000000000 / 70,
    CLOCK_INTERVAL = 128 / CPU_BLOCKS_PER_HOOK, /* Least number of blocks between looks at the clock, */
    MOST_INTERVALS = 8,
    LOOK_NS = 10000, /* which are at least this long apart if that allows. */
    MAX_STEPS = 256,
    MAX_EVENTS = 256,
    WATCH_LIMIT = 1000,
};

typedef enum { STEP_KEY_DOWN, STEP_KEY_UP, STEP_SHOT, STEP_DUMP, STEP_AXIS, STEP_BUTTON, STEP_MOUSE, STEP_CLICK, STEP_QUIT } StepType;

typedef struct {
    uint64_t time;
    StepType type;
    SDL_Scancode key;
    int number, value; /* Gamepad axis or button. */
    char path[256];
} Step;

typedef enum { REQUEST_NONE, REQUEST_SAVE, REQUEST_LOAD } Request;

/* The emulator runs in a thread of its own. The main thread has the window. */
typedef struct {
    Machine machine;
    Dos dos;
    Input input;
    Pad pad;
    SDL_Joystick *virtual_pad;
    uint64_t last_controls, last_flip;
    unsigned flips;
    SDL_AtomicInt slowest; /* Microseconds between two flips, for PAPYRUS_STATS. */
    uint64_t flip_clock;
    bool stats;
    bool known;
    Sound *sound;

    uint32_t entry;
    uint64_t start, now, next_frame, port_time;
    uint64_t script_start; /* Scripts go on while the game is paused. */
    unsigned countdown, interval;
    uint32_t block_address;
    bool stopping;
    bool pausing; /* Stop for the menu. */
    unsigned pause_flips;
    int watch_count;

    /* 8259 */
    uint8_t irq_pending, irq_service, irq_mask;
    /* 8253 channel 0 */
    uint32_t pit_divisor;
    uint8_t pit_control, pit_low;
    bool pit_high_next, pit_latched;
    uint16_t pit_latch;
    uint64_t pit_read, pit_ticks; /* Clock and count at the last look. */
    uint64_t pit_start, pit_next;

    uint8_t dac[768];
    unsigned dac_write, dac_read;
    Svga svga;
    SceneCapture capture;

    /* From the main thread to the emulator. */
    SDL_Mutex *lock;
    SDL_Event events[MAX_EVENTS];
    int event_count;
    SDL_AtomicInt quit;
    bool pause;
    bool swap_triggers;
    float sensitivity;
    /* Done by the emulator while it is paused. */
    Request request;
    char request_path[4096];
    StateInfo request_info;
    uint32_t program; /* Checksum. */
    bool request_done;
    const char *request_error;
    SDL_Condition *requested;
    /* A picture to save, from the emulator to the main thread. */
    char shot[256];
    bool shot_wanted;
    SDL_Condition *shot_saved;

    Step steps[MAX_STEPS];
    int step_count, step_next;
    bool needs_pad;
} Host;

static uint64_t pit_period(const Host *h)
{
    return (uint64_t)h->pit_divisor * 1000000000 / PIT_HZ;
}

/* Interrupts */

static bool real_mode_interrupt(void *user, int vector, Registers *r)
{
    Host *h = user;
    if (vector == 0x10 && (r->eax >> 8 & 0xff) == 0x4f) {
        svga_interrupt(&h->svga, &h->machine, r);
        return true;
    }
    if (vector == 0x21 && (r->eax >> 8 & 0xff) == 0x48) {
        /* The memory manager asks how much conventional memory is left. */
        r->flags = CARRY;
        r->eax = 8;
        r->ebx = 0x6000; /* 384 KiB, which it then allocates through DPMI. */
        return true;
    }
    if (vector == 0x21 && (r->eax >> 8 & 0xff) == 0x2f) {
        r->es = SELECTOR_PSP;
        r->ebx = REAL_TRANSFER_AREA;
        return true;
    }
    fprintf(stderr, "papyrus-legends: unsupported real-mode interrupt %02x (eax=%08x)\n", vector, r->eax);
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
        r->edx = (uint32_t)in->mouse_y * 200 / 480; /* Like in mode 13h. */
        break;
    case 4:
        in->mouse_x = (int16_t)r->ecx;
        in->mouse_y = (int16_t)r->edx * 480 / 200;
        break;
    case 11: {
        int x = (int)in->motion_x, y = (int)in->motion_y;
        in->motion_x -= (float)x;
        in->motion_y -= (float)y;
        if (h->known && game_has(GAME_MOUSE_X)) {
            /* Keep the game's cursor where the real one is. */
            x = in->mouse_x - (int)game32(&h->machine, GAME_MOUSE_X);
            y = in->mouse_y - (int)game32(&h->machine, GAME_MOUSE_Y);
        }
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

/* The sound driver divides by the pitch of a sound, which the later games
   write a little after they start it. On a slow computer, an interrupt of
   the sound card may come between. Then this is the pitch that they are
   about to write. */
static bool repair_pitch(Host *h, Registers *r)
{
    static const uint8_t code[] = { 0x8b, 0x5e, 0x44, 0x8b, 0xd0, 0xc1, 0xea, 0x10, 0xc1, 0xe0, 0x10, 0xf7, 0xf3 };
    uint32_t eip;
    uint16_t selector;
    uc_reg_read(h->machine.uc, UC_X86_REG_EIP, &eip);
    uc_reg_read(h->machine.uc, UC_X86_REG_CS, &selector);
    uint32_t end = selector_base(&h->machine, selector) + eip + 2;
    if (r->ebx || end < sizeof code || end > MEMORY_SIZE ||
        memcmp(h->machine.memory + end - sizeof code, code, sizeof code))
        return false;
    r->ebx = 0x10000;
    return true;
}

static void on_interrupt(uc_engine *uc, uint32_t vector, void *user)
{
    Host *h = user;
    Machine *m = &h->machine;
    Registers r;
    machine_get_registers(m, &r);
    if (m->trace && vector != STUB_INTERRUPT && vector != 0x33)
        fprintf(stderr, "int %02x eax=%08x ebx=%08x ecx=%08x edx=%08x\n", vector, r.eax, r.ebx, r.ecx, r.edx);

    if (!vector && repair_pitch(h, &r)) {
        machine_set_registers(m, &r);
        return;
    }
    switch (vector) {
    case STUB_INTERRUPT: {
        uint32_t eip;
        uc_reg_read(uc, UC_X86_REG_EIP, &eip);
        default_handler(h, (int)((eip - STUB_ADDRESS) / 4));
        return;
    }
    case 0x10:
        if ((r.eax >> 8 & 0xff) == 0x4f) {
            svga_interrupt(&h->svga, m, &r);
        } else if (!(r.eax >> 8 & 0xff)) {
            svga_leave(&h->svga);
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
    case 0x21: {
        uint32_t reads = h->dos.reads;
        dos_interrupt(&h->dos, m, &r);
        if (h->dos.reads != reads)
            scene_files_read(&h->capture);
        if (m->exited)
            uc_emu_stop(uc);
        break;
    }
    case 0x2f: /* No Windows and no other resident program answers. */
        break;
    case 0x31:
        dpmi_interrupt(m, &r, real_mode_interrupt, h);
        break;
    case 0x33:
        mouse_interrupt(h, &r);
        break;
    default: {
        uint32_t eip;
        uc_reg_read(uc, UC_X86_REG_EIP, &eip);
        fprintf(stderr, "papyrus-legends: unexpected interrupt %02x at %08x (image %08x)\n", vector, eip,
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
    h->pit_read = h->pit_ticks = 0;
}

static uint16_t pit_count(Host *h)
{
    /* The clocks of browsers stand still for 5 to 20 us, in which the later
       games finish their speed test, and then they divide by zero. */
    enum { STEP = 16, STEPS_END = 23 };
    uint64_t now = SDL_GetTicksNS() - h->start - h->pit_start;
    uint64_t ticks = now * PIT_HZ / 1000000000;
    if (now == h->pit_read)
        ticks = SDL_min(h->pit_ticks + STEP, ticks + STEPS_END);
    ticks = SDL_max(ticks, h->pit_ticks);
    h->pit_read = now;
    h->pit_ticks = ticks;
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
    /* The last look at the clock may be too long ago for those who wait. */
    if (sound_owns_port(port) || port == 0x3da)
        h->port_time = SDL_GetTicksNS() - h->start;
    if (sound_owns_port(port))
        return sound_read(h->sound, port, h->port_time);
    uint32_t value;
    if (port >= 0xe0 && port < 0xe8 && scene_port_in(&h->capture, port, &value))
        return value;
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
        return (h->port_time % FRAME_NS) > FRAME_NS * 10ull / 11 ? 9 : 0;
    }
    return 0xff;
}

static void on_out(uc_engine *uc, uint32_t port, int size, uint32_t value, void *user)
{
    (void)uc;
    (void)size;
    Host *h = user;
    if (sound_owns_port(port)) {
        sound_write(h->sound, port, (uint8_t)value, SDL_GetTicksNS() - h->start);
        return;
    }
    if (port >= 0xe0 && port < 0xf0 && (scene_port(&h->capture, port) || svga_port(&h->machine, port)))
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
        in->mouse_y = SDL_clamp((int)event->motion.y, 0, 479);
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
    h->pad.swap_triggers = h->swap_triggers;
    h->pad.sensitivity = h->sensitivity;
    if (!h->pause)
        h->pause_flips = 0;
    else if (!h->pause_flips)
        h->pause_flips = h->flips + 1;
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

static void handle_event(Host *h, const SDL_Event *event);

static void run_steps(Host *h)
{
    uint64_t now = SDL_GetTicksNS() - h->script_start;
    while (h->step_next < h->step_count && h->steps[h->step_next].time <= now) {
        const Step *step = &h->steps[h->step_next++];
        switch (step->type) {
        case STEP_KEY_DOWN:
        case STEP_KEY_UP: {
            /* Through the window, which has keys of its own. */
            bool down = step->type == STEP_KEY_DOWN;
            SDL_PushEvent(&(SDL_Event){ .key = {
                .type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP,
                .scancode = step->key,
                .down = down,
            } });
            break;
        }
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
        case STEP_MOUSE:
            handle_event(h, &(SDL_Event){ .motion = { .type = SDL_EVENT_MOUSE_MOTION,
                .x = (float)step->number, .y = (float)step->value } });
            break;
        case STEP_CLICK:
            handle_event(h, &(SDL_Event){ .button = {
                .type = step->value ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP,
                .button = SDL_BUTTON_LEFT, .down = step->value } });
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
        return h->last_controls && game_paused(m) && h->pad.mode != PAD_MENU ? h->pad.mode
                                                                                   : PAD_MENU;
    return game_speed(m) < 20 ? PAD_PIT : PAD_DRIVING;
}

static void publish(Host *h, bool flip)
{
    const uint8_t *screen = h->machine.memory + 0xa0000;
    uint64_t now = SDL_GetTicksNS();
    if (h->svga.active)
        scene_publish(&h->capture, SVGA_WIDTH, SVGA_HEIGHT, svga_screen(&h->svga, &h->machine), h->dac,
                      now, flip);
    else
        scene_publish(&h->capture, VGA_WIDTH, VGA_HEIGHT, screen, h->dac, now, flip);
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
            publish(h, false);
        run_steps(h);
    }
    /* Pause for the menu after a flip, when no frame is half drawn. */
    if (h->pause_flips && (h->flips + 1 != h->pause_flips || h->now - h->last_flip > 200000000))
        h->pausing = true;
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
    uint64_t last = h->now;
    service_devices(h);
    if (h->now - last < LOOK_NS)
        h->interval = SDL_min(h->interval + CLOCK_INTERVAL, MOST_INTERVALS * CLOCK_INTERVAL);
    else if (h->now - last > 3 * LOOK_NS)
        h->interval = SDL_max(h->interval / 2, CLOCK_INTERVAL);
    h->countdown = h->interval;
    /* Stopping costs several microseconds, so only do it for a reason. */
    uint32_t flags;
    uc_reg_read(uc, UC_X86_REG_EFLAGS, &flags);
    if (!h->machine.exited && !h->pausing && (!(flags & INTERRUPT_FLAG) || deliverable_irq(h) < 0))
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
    fprintf(stderr, "papyrus-legends: invalid memory access %d to %08llx (%d bytes) at %08x (image %08x)\n",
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
    const Vector *vector = &m->vectors[8 + irq];
    if (vector->selector != cs)
        uc_reg_write(m->uc, UC_X86_REG_CS, &vector->selector);
    *eip = vector->offset;
    h->irq_pending &= (uint8_t)~(1u << irq);
    h->irq_service |= (uint8_t)(1u << irq);
}

/* The menu */

static bool host_state(Host *h, State *s, uint32_t *eip)
{
    /* First what can fail. */
    if (!dos_state(&h->dos, s))
        return false;
    machine_state(&h->machine, s);
    sound_state(h->sound, s);
    svga_state(&h->svga, s);
    STATE_IO(s, *eip);
    STATE_IO(s, h->input);
    STATE_IO(s, h->now);
    STATE_IO(s, h->next_frame);
    STATE_IO(s, h->last_controls);
    STATE_IO(s, h->irq_pending);
    STATE_IO(s, h->irq_service);
    STATE_IO(s, h->irq_mask);
    STATE_IO(s, h->pit_divisor);
    STATE_IO(s, h->pit_control);
    STATE_IO(s, h->pit_low);
    STATE_IO(s, h->pit_high_next);
    STATE_IO(s, h->pit_latched);
    STATE_IO(s, h->pit_latch);
    STATE_IO(s, h->pit_start);
    STATE_IO(s, h->pit_next);
    STATE_IO(s, h->dac);
    STATE_IO(s, h->dac_write);
    STATE_IO(s, h->dac_read);
    if (s->loading) {
        svga_patch(&h->machine);
        scene_reload(&h->capture);
        h->last_flip = h->now;
        /* A paused game draws nothing, so its 3D view would be missing. */
        if (h->known && game_paused(&h->machine)) {
            input_key(&h->input, SDL_SCANCODE_P, true);
            input_key(&h->input, SDL_SCANCODE_P, false);
        }
    }
    return true;
}

static const char *handle_request(Host *h, uint32_t *eip)
{
    State state = { 0 };
    const char *error;
    host_state(h, &state, eip); /* Only counts. */
    if (h->request == REQUEST_LOAD) {
        error = state_read(h->request_path, h->program, state.at, &state);
        if (!error && !host_state(h, &state, eip))
            error = "A file that the game had open is gone";
    } else {
        state = (State){ .size = state.at, .data = malloc(state.at) };
        if (!state.data)
            return "Not enough memory";
        host_state(h, &state, eip);
        error = state_write(h->request_path, h->program, &h->request_info, &state);
    }
    free(state.data);
    return error;
}

static void wait_for_menu(Host *h, uint32_t *eip)
{
    pad_release(&h->pad, &h->input);
    sound_pause(h->sound, true);
    SDL_LockMutex(h->lock);
    while (h->pause && !h->machine.exited && !SDL_GetAtomicInt(&h->quit)) {
        if (h->request && !h->request_done) {
            SDL_UnlockMutex(h->lock);
            const char *error = handle_request(h, eip);
            SDL_LockMutex(h->lock);
            h->request_error = error;
            h->request_done = true;
        } else {
            SDL_WaitConditionTimeout(h->requested, h->lock, 10);
        }
        SDL_UnlockMutex(h->lock);
        run_steps(h);
        SDL_LockMutex(h->lock);
    }
    h->pause_flips = 0;
    SDL_UnlockMutex(h->lock);
    /* The guest's clock goes on where it was. */
    h->start = SDL_GetTicksNS() - h->now;
    h->pit_read = h->pit_ticks = 0;
    sound_pause(h->sound, false);
    pad_refresh(&h->pad);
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
            fprintf(stderr, "papyrus-legends: CPU stopped at %08x (image %08x): %s\n", eip,
                    eip - IMAGE_DELTA, uc_strerror(error));
            return false;
        }
        if (h->stopping) {
            /* Hooks get linear addresses, but sound drivers have segments of their own. */
            uint16_t cs;
            uc_reg_read(m->uc, UC_X86_REG_CS, &cs);
            eip = h->block_address - selector_base(m, cs);
        } else {
            uc_reg_read(m->uc, UC_X86_REG_EIP, &eip);
        }
        if (m->exited && m->trace)
            fprintf(stderr, "stopped at %08x, irq pending %02x service %02x mask %02x\n", h->block_address, h->irq_pending, h->irq_service, h->irq_mask);
        if (h->pausing) {
            h->pausing = false;
            wait_for_menu(h, &eip);
        }
        uint32_t flags;
        uc_reg_read(m->uc, UC_X86_REG_EFLAGS, &flags);
        int irq = flags & INTERRUPT_FLAG ? deliverable_irq(h) : -1;
        if (irq >= 0)
            enter_irq(h, irq, &eip);
    }
    return true;
}

/* PAPYRUS_WATCH=ADDRESS[,ADDRESS...] logs executed instructions and memory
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

#ifndef PAPYRUS_INTERPRETER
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
    static const uint8_t start[] = {
        0x22, 0xc4, /* and al,ah */
        0x3a, 0xc4, /* cmp al,ah */
        0xe1,       /* loope */
    };
    const uint8_t *memory = h->machine.memory;
    const uint8_t *found = memmem(memory + IMAGE_DELTA, end - IMAGE_DELTA, start, sizeof start);
    if (!found || found[6] != 0x74) /* je */
        return;
    uint64_t address = (uint64_t)(found - memory) + 4;
    uc_hook hook;
    uc_hook_add(h->machine.uc, &hook, UC_HOOK_CODE, (void *)on_flag_sync, NULL, address, address);
}
#endif

static void on_controls(uc_engine *uc, uint64_t address, uint32_t size, void *user)
{
    (void)uc;
    (void)size;
    Host *h = user;
    if (address == game_at(GAME_CONTROLS)) {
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
    publish(h, true);
    /* The clock of the devices is only as new as their last turn. */
    uint64_t now = SDL_GetTicksNS() - h->start;
    if (h->stats) {
        int took = (int)((now - h->flip_clock) / 1000);
        if (h->flip_clock && took > SDL_GetAtomicInt(&h->slowest))
            SDL_SetAtomicInt(&h->slowest, took);
        h->flip_clock = now;
    }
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
    scene_push(&((Host *)user)->capture, (uint32_t)address);
}

static void on_track(uc_engine *uc, uint64_t address, uint32_t size, void *user)
{
    (void)uc;
    (void)size;
    scene_track(&((Host *)user)->capture, (uint32_t)address);
}

static void on_wheels(uc_engine *uc, uint64_t address, uint32_t size, void *user)
{
    (void)uc;
    (void)address;
    (void)size;
    scene_driver(&((Host *)user)->capture);
}

static void add_game_hook(Host *h, GameAddress place, uc_cb_hookcode_t callback)
{
    uc_hook hook;
    if (!game_has(place))
        return;
    uint32_t address = game_at(place);
    uc_hook_add(h->machine.uc, &hook, UC_HOOK_CODE, (void *)callback, h, address, address);
}

/* Hooks inside the game itself, which need the release they were made for. */
static void add_game_hooks(Host *h)
{
    if (!h->known) {
        fprintf(stderr, "papyrus-legends: this release is unknown, so 3D and analog driving are off\n");
        return;
    }
    add_game_hook(h, GAME_CONTROLS, on_controls);
    add_game_hook(h, GAME_CONTROLS_READ, on_controls);
    add_game_hook(h, GAME_FLIPPED, on_flipped);
    add_game_hook(h, GAME_FLIPPED_SVGA, on_flipped);
    add_game_hook(h, GAME_WHEELS_CHOSEN, on_wheels);
    add_game_hook(h, GAME_SET_VIEW, on_set_view);
    add_game_hook(h, GAME_PUSH_CAMERA, on_push);
    add_game_hook(h, GAME_PUSH_OBJECT, on_push);
    add_game_hook(h, GAME_PUSHED, on_push);
    add_game_hook(h, GAME_TRACK_AHEAD, on_track);
    add_game_hook(h, GAME_TRACK_BEHIND, on_track);
    add_game_hook(h, GAME_TRACK_NEAR, on_track);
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
        } else if (!strcmp(command, "mouse")) {
            step.type = STEP_MOUSE;
            ok = sscanf(argument, "%d %d", &step.number, &step.value) == 2;
        } else if (!strcmp(command, "click")) {
            step.type = STEP_CLICK;
            step.value = press = true;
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
        fprintf(stderr, "papyrus-legends: could not read %s\n", path);
    fclose(file);
    return data;
}

static int emulate(void *user)
{
    Host *h = user;
    h->start = h->script_start = SDL_GetTicksNS();
    pit_reload(h, 0);
    bool ok = run(h, h->entry);
    SDL_SetAtomicInt(&h->quit, 1);
    return ok;
}

/* The main thread */

typedef struct {
    Host *host;
    Display *display;
    Settings settings;
    char *settings_path;
    Menu menu;
    bool opening; /* The menu opens after the next picture. */
    bool held[SDL_SCANCODE_COUNT]; /* Keys that the game knows of. */
    int stick; /* The menu direction of the gamepad's stick. */
    uint32_t picture[STATE_PICTURE_WIDTH * STATE_PICTURE_HEIGHT];
    unsigned pictures; /* Drawn. */
    uint64_t stats_time; /* PAPYRUS_STATS=1 logs the speed each second. */
    unsigned stats_pictures, stats_flips;
    SDL_Thread *thread;
} Window;

static void send_event(Host *h, const SDL_Event *event)
{
    SDL_LockMutex(h->lock);
    if (h->event_count < MAX_EVENTS)
        h->events[h->event_count++] = *event;
    SDL_UnlockMutex(h->lock);
}

static void send_key(Window *w, const SDL_KeyboardEvent *key)
{
    if (key->scancode >= SDL_SCANCODE_COUNT)
        return;
    /* The menu had the key, or the game was told that it is up. */
    if (!w->held[key->scancode] && (!key->down || key->repeat))
        return;
    w->held[key->scancode] = key->down;
    send_event(w->host, &(SDL_Event){ .key = *key });
}

static void apply_settings(Window *w)
{
    Host *h = w->host;
    const Settings *s = &w->settings;
    if (w->display->has_renderer && h->known && game_has_3d())
        h->capture.wanted = s->opengl;
    sound_volume(h->sound, s->volume);
    SDL_LockMutex(h->lock);
    h->swap_triggers = s->swap_triggers;
    h->sensitivity = (float)s->steering / 100;
    SDL_UnlockMutex(h->lock);
    SDL_Window *window = w->display->video.window;
    if (window && s->fullscreen != !!(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN))
        SDL_SetWindowFullscreen(window, s->fullscreen);
}

static void start_menu(Window *w)
{
    if (w->menu.depth || w->opening || !w->display->video.program)
        return;
    w->opening = true;
    /* The game gets no keys while the menu is open. */
    for (int i = 0; i < SDL_SCANCODE_COUNT; ++i) {
        SDL_KeyboardEvent up = { .type = SDL_EVENT_KEY_UP, .scancode = (SDL_Scancode)i };
        if (w->held[i])
            send_key(w, &up);
    }
}

static void show_menu(Window *w)
{
    Menu *menu = &w->menu;
    SDL_Window *window = w->display->video.window;
    w->opening = false;
    display_picture(w->display, &w->host->capture, w->picture);
    w->settings.fullscreen = !!(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN);
    int count = 0;
    SDL_JoystickID *pads = SDL_GetGamepads(&count);
    const char *name = pads && count ? SDL_GetGamepadNameForID(pads[0]) : NULL;
    snprintf(menu->gamepad, sizeof menu->gamepad, "%s", name ? name : "none");
    SDL_free(pads);
    menu_open(menu);
    SDL_LockMutex(w->host->lock);
    w->host->pause = true;
    SDL_UnlockMutex(w->host->lock);
}

static void close_menu(Window *w)
{
    SDL_LockMutex(w->host->lock);
    w->host->pause = false;
    SDL_SignalCondition(w->host->requested);
    SDL_UnlockMutex(w->host->lock);
}

static void use_menu(Window *w, MenuKey key)
{
    Menu *menu = &w->menu;
    Host *h = w->host;
    MenuAction action = menu_key(menu, key);
    switch (action) {
    case MENU_SAVE:
    case MENU_LOAD:
        SDL_LockMutex(h->lock);
        menu_slot_path(menu, menu->slot, h->request_path, sizeof h->request_path);
        SDL_Time now;
        SDL_GetCurrentTime(&now);
        h->request_info.time = now / SDL_NS_PER_SECOND;
        memcpy(h->request_info.picture, w->picture, sizeof w->picture);
        h->request = action == MENU_SAVE ? REQUEST_SAVE : REQUEST_LOAD;
        h->request_done = false;
        SDL_SignalCondition(h->requested);
        SDL_UnlockMutex(h->lock);
        break;
    case MENU_CHANGED:
        apply_settings(w);
        if (!settings_save(&w->settings, w->settings_path))
            snprintf(menu->message, sizeof menu->message, "Cannot write the settings");
        break;
    case MENU_RECENTER:
        vr_recenter(w->display->vr);
        break;
    case MENU_QUIT:
        SDL_SetAtomicInt(&h->quit, 1);
        break;
    case MENU_NOTHING:
        break;
    }
    if (!menu->depth)
        close_menu(w);
}

/* Shows the result of saving or loading. */
static void finish_request(Window *w)
{
    Host *h = w->host;
    SDL_LockMutex(h->lock);
    bool done = h->request && h->request_done;
    if (done)
        h->request = REQUEST_NONE;
    SDL_UnlockMutex(h->lock);
    if (!done)
        return;
    menu_done(&w->menu, h->request_error);
    if (!w->menu.depth)
        close_menu(w);
}

/* Returns whether the event was for the menu. */
static bool menu_event(Window *w, const SDL_Event *event)
{
    static const struct {
        SDL_Scancode key;
        MenuKey menu;
    } keys[] = {
        { SDL_SCANCODE_UP, MENU_UP }, { SDL_SCANCODE_KP_8, MENU_UP },
        { SDL_SCANCODE_DOWN, MENU_DOWN }, { SDL_SCANCODE_KP_2, MENU_DOWN },
        { SDL_SCANCODE_LEFT, MENU_LEFT }, { SDL_SCANCODE_KP_4, MENU_LEFT },
        { SDL_SCANCODE_RIGHT, MENU_RIGHT }, { SDL_SCANCODE_KP_6, MENU_RIGHT },
        { SDL_SCANCODE_RETURN, MENU_SELECT }, { SDL_SCANCODE_KP_ENTER, MENU_SELECT },
        { SDL_SCANCODE_SPACE, MENU_SELECT }, { SDL_SCANCODE_ESCAPE, MENU_BACK },
        { SDL_SCANCODE_BACKSPACE, MENU_BACK },
    };
    static const struct {
        int button;
        MenuKey menu;
    } buttons[] = {
        { SDL_GAMEPAD_BUTTON_DPAD_UP, MENU_UP }, { SDL_GAMEPAD_BUTTON_DPAD_DOWN, MENU_DOWN },
        { SDL_GAMEPAD_BUTTON_DPAD_LEFT, MENU_LEFT }, { SDL_GAMEPAD_BUTTON_DPAD_RIGHT, MENU_RIGHT },
        { SDL_GAMEPAD_BUTTON_SOUTH, MENU_SELECT }, { SDL_GAMEPAD_BUTTON_EAST, MENU_BACK },
    };
    Menu *menu = &w->menu;
    switch (event->type) {
    case SDL_EVENT_KEY_DOWN:
        if (event->key.scancode == SDL_SCANCODE_F12 && !event->key.repeat && !menu->busy) {
            menu->depth = 0;
            close_menu(w);
            return true;
        }
        for (size_t i = 0; i < SDL_arraysize(keys); ++i)
            if (event->key.scancode == keys[i].key && (!event->key.repeat || keys[i].menu < MENU_SELECT)) {
                use_menu(w, keys[i].menu);
                break;
            }
        return true;
    case SDL_EVENT_KEY_UP:
        return true;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: {
        int button = event->gbutton.button;
        if ((button == SDL_GAMEPAD_BUTTON_BACK || button == SDL_GAMEPAD_BUTTON_GUIDE) && !menu->busy) {
            menu->depth = 0;
            close_menu(w);
            return true;
        }
        for (size_t i = 0; i < SDL_arraysize(buttons); ++i)
            if (button == buttons[i].button) {
                use_menu(w, buttons[i].menu);
                break;
            }
        return true;
    }
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        int value = event->gaxis.value;
        bool across = event->gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX;
        if (!across && event->gaxis.axis != SDL_GAMEPAD_AXIS_LEFTY)
            return true;
        int bit = across ? 1 : 2;
        if (SDL_abs(value) < 12000) {
            w->stick &= ~bit;
        } else if (SDL_abs(value) > 20000 && !(w->stick & bit)) {
            w->stick |= bit;
            use_menu(w, across ? (value < 0 ? MENU_LEFT : MENU_RIGHT) : (value < 0 ? MENU_UP : MENU_DOWN));
        }
        return true;
    }
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        return true;
    }
    return false;
}

static void window_event(Window *w, SDL_Event *event)
{
    Host *h = w->host;
    Display *d = w->display;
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
        if (event->key.scancode == SDL_SCANCODE_F11 && d->vr) {
            vr_recenter(d->vr);
            return;
        }
        break;
    }
    if (w->menu.depth) {
        if (menu_event(w, event))
            return;
    }
    switch (event->type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        if (event->key.scancode != SDL_SCANCODE_F12)
            send_key(w, &event->key);
        else if (event->key.down && !event->key.repeat)
            start_menu(w);
        return;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        if (event->gbutton.button == SDL_GAMEPAD_BUTTON_BACK ||
            event->gbutton.button == SDL_GAMEPAD_BUTTON_GUIDE) {
            start_menu(w);
            return;
        }
        break;
    case SDL_EVENT_MOUSE_MOTION: {
        /* The game sees positions in 640x480. */
        int x, y, width, height;
        float scale = SDL_GetWindowPixelDensity(d->video.window);
        video_viewport(&d->video, &x, &y, &width, &height);
        if (!width || !height)
            return;
        event->motion.x = (event->motion.x * scale - (float)x) * 640 / (float)width;
        event->motion.y = (event->motion.y * scale - (float)y) * 480 / (float)height;
        break;
    }
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
    case SDL_EVENT_GAMEPAD_ADDED:
    case SDL_EVENT_GAMEPAD_REMOVED:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        break;
    default:
        return; /* The queue is short. */
    }
    send_event(h, event);
}

static void show_stats(Window *w)
{
    Host *h = w->host;
    uint64_t now = SDL_GetTicksNS();
    if (now - w->stats_time < 1000000000)
        return;
    double seconds = (double)(now - w->stats_time) / 1e9;
    unsigned flips = h->flips;
    if (w->stats_time)
        fprintf(stderr, "stats: %6.1f s, game %5.1f frames/s, slowest %5.1f ms, window %5.1f pictures/s\n",
                (double)(now - h->script_start) / 1e9, (flips - w->stats_flips) / seconds,
                SDL_GetAtomicInt(&h->slowest) / 1e3, (w->pictures - w->stats_pictures) / seconds);
    SDL_SetAtomicInt(&h->slowest, 0);
    w->stats_time = now;
    w->stats_flips = flips;
    w->stats_pictures = w->pictures;
}

/* One turn of the main loop. */
static void show_picture(Window *w)
{
    Host *h = w->host;
    Display *d = w->display;
    SDL_Event event;
    while (SDL_PollEvent(&event))
        window_event(w, &event);
    finish_request(w);
    /* Read the wish first, so that the picture is at least as new. */
    SDL_LockMutex(h->lock);
    bool shot = h->shot_wanted;
    SDL_UnlockMutex(h->lock);
    uint64_t start = SDL_GetTicksNS();
    if (display_draw(d, &h->capture, w->menu.depth ? &w->menu : NULL)) {
        if (shot) {
            if (!display_save(d, &h->capture, h->shot))
                fprintf(stderr, "papyrus-legends: %s: %s\n", h->shot, SDL_GetError());
            SDL_LockMutex(h->lock);
            h->shot_wanted = false;
            SDL_SignalCondition(h->shot_saved);
            SDL_UnlockMutex(h->lock);
        }
        if (w->opening)
            show_menu(w);
        display_end(d);
    }
    if (d->vr && vr_exit_requested(d->vr))
        SDL_SetAtomicInt(&h->quit, 1);
#ifdef __EMSCRIPTEN__
    (void)start;
#else
    /* Without vertical sync, limit the rate. */
    uint64_t used = SDL_GetTicksNS() - start;
    if (used < 4000000)
        SDL_DelayNS(4000000 - used);
#endif
    ++w->pictures;
    if (h->stats)
        show_stats(w);
}

static void usage(void)
{
    puts("Run the DOS version of IndyCar Racing, IndyCar Racing II, NASCAR Racing or\n"
         "NASCAR Racing 2.\n\n"
         "Usage: papyrus-legends [OPTIONS] [GAME_DIRECTORY|GAME.EXE [DOS_ARGUMENTS...]]\n\n"
         "Without a game, look for games in the current directory and next to the program.\n\n"
         "  --fullscreen    Start in fullscreen mode.\n"
         "  --mute          Run without sound.\n"
         "  --software      Draw the 3D views like the original.\n"
         "  --vr            Show the game in a headset through OpenXR.\n"
         "  --vr-sim        Draw like for a headset, without one.\n"
         "  --script FILE   Press keys and save screenshots at set times.\n"
         "  --version       Show the version and exit.\n"
         "  -h, --help      Show this help and exit.\n\n"
         "F12 opens a menu with save states and settings.\n\n"
         
#ifdef _WIN32
         "Settings are kept in %APPDATA%\\papyrus-legends, in indycar-racing,\n"
         "indycar-racing-2, nascar-racing or nascar-racing-2. Other files that the game\n"
         "writes are in %LOCALAPPDATA%\\papyrus-legends. "
#else
         "Settings are kept in $XDG_CONFIG_HOME, in indycar-racing, indycar-racing-2,\n"
         "nascar-racing or nascar-racing-2. Other files that the game writes are in\n"
         "$XDG_STATE_HOME. "
#endif
         "The game directory is never changed. PAPYRUS_TRACE=1 logs DOS calls.");
}

#ifdef __EMSCRIPTEN__
EM_JS(void, game_ended, (int code), { Module.gameEnded(code); })

static void browser_turn(void *user)
{
    Window *w = user;
    if (!SDL_GetAtomicInt(&w->host->quit)) {
        show_picture(w);
        return;
    }
    emscripten_cancel_main_loop();
    int ok = 0;
    SDL_WaitThread(w->thread, &ok);
    sound_close(w->host->sound);
    dos_close(&w->host->dos);
    game_ended(ok ? w->host->machine.exit_code : 1);
}
#endif

int main(int argc, char **argv)
{
    enum { OPTION_MUTE = 256, OPTION_SCRIPT, OPTION_FULLSCREEN, OPTION_SOFTWARE, OPTION_VR, OPTION_VR_SIM,
           OPTION_VERSION };
    static const struct option options[] = {
        { "fullscreen", no_argument, NULL, OPTION_FULLSCREEN },
        { "help", no_argument, NULL, 'h' },
        { "mute", no_argument, NULL, OPTION_MUTE },
        { "script", required_argument, NULL, OPTION_SCRIPT },
        { "software", no_argument, NULL, OPTION_SOFTWARE },
        { "version", no_argument, NULL, OPTION_VERSION },
        { "vr", no_argument, NULL, OPTION_VR },
        { "vr-sim", no_argument, NULL, OPTION_VR_SIM },
        { 0 },
    };
    VrMode vr = VR_OFF;
    const char *script = NULL;
    bool software = false, mute = false, fullscreen = false;
    int option;
    while ((option = getopt_long(argc, argv, "+h", options, NULL)) != -1) {
        switch (option) {
        case 'h': usage(); return 0;
        case OPTION_VERSION: puts("papyrus-legends " PAPYRUS_VERSION); return 0;
        case OPTION_MUTE: mute = true; break;
        case OPTION_SCRIPT: script = optarg; break;
        case OPTION_VR: vr = VR_HEADSET; break;
        case OPTION_VR_SIM: vr = VR_SIMULATED; break;
        case OPTION_SOFTWARE: software = true; break;
        case OPTION_FULLSCREEN: fullscreen = true; break;
        default: return 2;
        }
    }

    /* Accept the executable or its directory. */
    bool high = false;
    char *directory = optind < argc ? SDL_strdup(argv[optind]) : picker_choose(&high, fullscreen);
    if (!directory)
        return optind < argc;
    platform_slashes(directory);
    char *program = NULL;
    struct stat info;
    if (stat(directory, &info) < 0) {
        perror(directory);
        return 1;
    }
    if (S_ISDIR(info.st_mode)) {
        program = picker_program(directory);
        if (!program) {
            fprintf(stderr, "papyrus-legends: no INDYCAR.EXE, NASCAR.EXE or NASCAR2.EXE in %s\n", directory);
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
    if (high)
        strcpy(arguments, " -h");
    for (int i = optind + 1; i < argc; ++i) {
        size_t used = strlen(arguments);
        snprintf(arguments + used, sizeof arguments - used, " %s", argv[i]);
    }

    static Host host;
    Host *h = &host;
    size_t size = 0;
    uint8_t *file = read_file(program, &size);
    LeImage image;
    if (!file || (script && !load_script(h, script)) || !machine_init(&h->machine, strrchr(program, '/') ? strrchr(program, '/') + 1 : program, arguments) ||
        !le_load(file, size, h->machine.memory, MEMORY_SIZE, IMAGE_DELTA, SELECTOR_DATA, &image))
        return 1;
    game_find(&h->machine);
    h->known = game != NULL;
    const char *title = h->known ? game->title : "IndyCar Racing";
    const char *name = h->known ? game->directory : "indycar-racing";
    char *config = dos_user_directory("XDG_CONFIG_HOME", "/.config", true, name);
    char *state = dos_user_directory("XDG_STATE_HOME", "/.local/state", false, name);
    if (!config || !state || !dos_init(&h->dos, directory, config, state) || !add_hooks(h))
        return 1;
    h->program = state_checksum(file, size);
    free(file);
    h->machine.trace = getenv("PAPYRUS_TRACE") != NULL;
    h->stats = getenv("PAPYRUS_STATS") != NULL;
    int changed = getenv("PAPYRUS_NO_UNPATCH") ? 0 : unpatch_code(&h->machine, &image, &image.end);
    if (h->machine.trace)
        fprintf(stderr, "rewrote %d self-modified instructions\n", changed);
    free(image.fixups);
    h->machine.extended_start = (image.end + 0xffff) & ~0xffffu;
    uc_reg_write(h->machine.uc, UC_X86_REG_ESP, &image.stack);

    SDL_SetAppMetadata(title, PAPYRUS_VERSION, name);
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        fprintf(stderr, "papyrus-legends: SDL: %s\n", SDL_GetError());
        return 1;
    }
    static Display display;
    static Window window;
    Window *w = &window;
    w->host = h;
    w->display = &display;
    settings_default(&w->settings);
    if (SDL_asprintf(&w->settings_path, "%s/port.settings", config) < 0 ||
        SDL_asprintf(&w->menu.directory, "%s/savestates", state) < 0 ||
        !dos_make_directories(w->menu.directory)) {
        fprintf(stderr, "papyrus-legends: cannot create the directory for save states\n");
        return 1;
    }
    settings_load(&w->settings, w->settings_path);
    if (software)
        w->settings.opengl = 0;
    if (fullscreen)
        w->settings.fullscreen = 1;
    Display *d = &display;
    h->lock = SDL_CreateMutex();
    h->shot_saved = SDL_CreateCondition();
    h->requested = SDL_CreateCondition();
    if (!h->lock || !h->shot_saved || !h->requested || !scene_open(&h->capture, &h->machine))
        return 1;
    if (!display_open(d, title, vr, &w->settings))
        return 1;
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
    if (d->video.window)
        SDL_HideCursor();
    h->sound = sound_open(h->machine.memory, MEMORY_SIZE, mute);
    if (!h->sound)
        return 1;

#ifndef PAPYRUS_INTERPRETER
    work_around_loope(h, image.end);
#endif
    add_game_hooks(h);
    add_watches(h, getenv("PAPYRUS_WATCH"));
    svga_patch(&h->machine);
    h->countdown = h->interval = CLOCK_INTERVAL;
    h->pit_control = 0x36;
    h->entry = image.entry;
    apply_settings(w);
    if (h->capture.wanted)
        scene_enable(&h->capture, true);
    w->menu.settings = &w->settings;
    w->menu.vr = vr != VR_OFF;
    w->menu.opengl = h->known && game_has_3d() && d->has_renderer;
    w->thread = SDL_CreateThread(emulate, "emulator", h);
    if (!w->thread)
        return 1;
#ifdef __EMSCRIPTEN__
    /* Does not return. The page is loaded again for another game. */
    emscripten_set_main_loop_arg(browser_turn, w, 0, true);
#endif
    while (!SDL_GetAtomicInt(&h->quit))
        show_picture(w);
    int ok = 0;
    SDL_WaitThread(w->thread, &ok);
    if (h->machine.trace)
        fprintf(stderr, "%u frames, %u pictures, %d textures in %.1f s\n", h->flips,
                w->pictures, h->capture.texture_count, (double)h->now / 1e9);
    pad_close(&h->pad);
    sound_close(h->sound);
    dos_close(&h->dos);
    machine_close(&h->machine);
    scene_close(&h->capture);
    display_close(d);
    SDL_Quit();
    SDL_free(w->settings_path);
    SDL_free(w->menu.directory);
    free(config);
    free(state);
    SDL_free(directory);
    SDL_free(program);
    return ok ? h->machine.exit_code : 1;
}
