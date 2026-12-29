/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "pad.h"

#include "game.h"

enum {
    DEAD_ZONE = 2600,
    STICK_KEY = 18000,
    STICK_KEY_OFF = 12000,
    REPEAT_DELAY = 400000000,
    REPEAT_NEXT = 90000000,
    /* Stick directions follow the buttons in held[]. */
    LEFT_STICK = SDL_GAMEPAD_BUTTON_COUNT,
};

/* In menus and in the pit the pad moves the selection. */
static const SDL_Scancode menu_keys[SDL_GAMEPAD_BUTTON_COUNT] = {
    [SDL_GAMEPAD_BUTTON_SOUTH] = SDL_SCANCODE_RETURN,
    [SDL_GAMEPAD_BUTTON_EAST] = SDL_SCANCODE_ESCAPE,
    [SDL_GAMEPAD_BUTTON_WEST] = SDL_SCANCODE_SPACE,
    [SDL_GAMEPAD_BUTTON_START] = SDL_SCANCODE_ESCAPE,
    [SDL_GAMEPAD_BUTTON_DPAD_UP] = SDL_SCANCODE_UP,
    [SDL_GAMEPAD_BUTTON_DPAD_DOWN] = SDL_SCANCODE_DOWN,
    [SDL_GAMEPAD_BUTTON_DPAD_LEFT] = SDL_SCANCODE_LEFT,
    [SDL_GAMEPAD_BUTTON_DPAD_RIGHT] = SDL_SCANCODE_RIGHT,
};

/* On the track. The shoulder buttons and X are driving controls. */
static const SDL_Scancode driving_keys[SDL_GAMEPAD_BUTTON_COUNT] = {
    [SDL_GAMEPAD_BUTTON_SOUTH] = SDL_SCANCODE_RETURN,
    [SDL_GAMEPAD_BUTTON_EAST] = SDL_SCANCODE_P,
    [SDL_GAMEPAD_BUTTON_NORTH] = SDL_SCANCODE_F2,
    [SDL_GAMEPAD_BUTTON_START] = SDL_SCANCODE_ESCAPE,
    [SDL_GAMEPAD_BUTTON_LEFT_STICK] = SDL_SCANCODE_F1,
    [SDL_GAMEPAD_BUTTON_RIGHT_STICK] = SDL_SCANCODE_PERIOD,
    [SDL_GAMEPAD_BUTTON_DPAD_LEFT] = SDL_SCANCODE_APOSTROPHE,
    [SDL_GAMEPAD_BUTTON_DPAD_RIGHT] = SDL_SCANCODE_SEMICOLON,
    /* The digits set the boost, so up and down pick the next digit. */
};

static const SDL_Scancode stick_keys[4] = {
    SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT, SDL_SCANCODE_UP, SDL_SCANCODE_DOWN,
};

static const SDL_Scancode bar_keys[4] = {
    SDL_SCANCODE_LEFTBRACKET, SDL_SCANCODE_RIGHTBRACKET, /* Rear anti-roll bar. */
    SDL_SCANCODE_MINUS, SDL_SCANCODE_EQUALS,             /* Front anti-roll bar. */
};

static void press(Pad *pad, Input *input, int slot, SDL_Scancode key, uint64_t now)
{
    if (!key || pad->held[slot])
        return;
    pad->held[slot] = key;
    pad->repeat[slot] = now + REPEAT_DELAY;
    input_key(input, key, true);
}

static void release(Pad *pad, Input *input, int slot)
{
    if (pad->held[slot])
        input_key(input, pad->held[slot], false);
    pad->held[slot] = SDL_SCANCODE_UNKNOWN;
}

void pad_release(Pad *pad, Input *input)
{
    for (int i = 0; i < (int)SDL_arraysize(pad->held); ++i)
        release(pad, input, i);
    pad->steer = pad->throttle = pad->brake = 0;
    pad->reverse = pad->shift_up = pad->shift_down = false;
    pad->steer_owner = pad->pedal_owner = false;
}

void pad_close(Pad *pad)
{
    if (pad->gamepad)
        SDL_CloseGamepad(pad->gamepad);
    pad->gamepad = NULL;
}

static float stick(Sint16 value)
{
    int size = SDL_abs((int)value) - DEAD_ZONE;
    if (size <= 0)
        return 0;
    float result = SDL_min((float)size / (32767 - DEAD_ZONE), 1.0f);
    return value < 0 ? -result : result;
}

static void analog(Pad *pad, SDL_GamepadAxis axis, Sint16 value)
{
    bool throttle = axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
    switch (axis) {
    case SDL_GAMEPAD_AXIS_LEFTX:
        pad->steer = SDL_clamp(stick(value) * pad->sensitivity, -1.0f, 1.0f);
        if (pad->steer != 0)
            pad->steer_owner = true;
        break;
    case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:
    case SDL_GAMEPAD_AXIS_LEFT_TRIGGER: {
        float *pedal = throttle != pad->swap_triggers ? &pad->throttle : &pad->brake;
        *pedal = SDL_max(stick(value), 0);
        if (*pedal > 0)
            pad->pedal_owner = true;
        break;
    }
    default:
        break;
    }
}

void pad_refresh(Pad *pad)
{
    static const SDL_GamepadAxis axes[] = { SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFT_TRIGGER,
                                            SDL_GAMEPAD_AXIS_RIGHT_TRIGGER };
    for (size_t i = 0; pad->gamepad && i < SDL_arraysize(axes); ++i)
        analog(pad, axes[i], SDL_GetGamepadAxis(pad->gamepad, axes[i]));
}

/* A stick pushed far enough holds a key until it returns. */
static void stick_key(Pad *pad, Input *input, int slot, SDL_Scancode key, int amount, uint64_t now)
{
    if (amount > STICK_KEY)
        press(pad, input, slot, key, now);
    else if (amount < STICK_KEY_OFF)
        release(pad, input, slot);
}

static void button(Pad *pad, Input *input, SDL_GamepadButton which, bool down, uint64_t now)
{
    if (which < 0 || which >= SDL_GAMEPAD_BUTTON_COUNT)
        return;
    if (!down) {
        if (which == SDL_GAMEPAD_BUTTON_WEST)
            pad->reverse = false;
        release(pad, input, which);
        return;
    }
    if (pad->mode == PAD_MENU) {
        press(pad, input, which, menu_keys[which], now);
        return;
    }
    switch (which) {
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
        pad->shift_up = true;
        return;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
        pad->shift_down = true;
        return;
    case SDL_GAMEPAD_BUTTON_WEST:
        pad->reverse = true;
        return;
    case SDL_GAMEPAD_BUTTON_NORTH:
    case SDL_GAMEPAD_BUTTON_LEFT_STICK:
        if (game->info_boxes) {
            int step = which == SDL_GAMEPAD_BUTTON_NORTH ? 1 : game->info_boxes - 1;
            pad->box = (pad->box + step) % game->info_boxes;
            press(pad, input, which, (SDL_Scancode)(SDL_SCANCODE_F1 + pad->box), now);
            return;
        }
        break;
    case SDL_GAMEPAD_BUTTON_DPAD_UP:
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
        if (pad->mode == PAD_DRIVING && game_has(GAME_BOOST)) {
            pad->boost_step += which == SDL_GAMEPAD_BUTTON_DPAD_UP ? 1 : -1;
            return;
        }
        break;
    default:
        break;
    }
    bool arrows = (pad->mode == PAD_PIT || game->info_boxes) && which >= SDL_GAMEPAD_BUTTON_DPAD_UP &&
                  which <= SDL_GAMEPAD_BUTTON_DPAD_RIGHT;
    press(pad, input, which, arrows ? menu_keys[which] : driving_keys[which], now);
}

void pad_event(Pad *pad, Input *input, const SDL_Event *event, uint64_t now)
{
    SDL_JoystickID id = pad->gamepad ? SDL_GetGamepadID(pad->gamepad) : 0;
    switch (event->type) {
    case SDL_EVENT_GAMEPAD_ADDED:
        if (!pad->gamepad && (!pad->only || pad->only == event->gdevice.which)) {
            pad->gamepad = SDL_OpenGamepad(event->gdevice.which);
            if (pad->gamepad)
                SDL_Log("Gamepad: %s", SDL_GetGamepadName(pad->gamepad));
        }
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        if (id && id == event->gdevice.which) {
            pad_release(pad, input);
            pad_close(pad);
            int count = 0;
            SDL_JoystickID *others = SDL_GetGamepads(&count);
            if (others && count)
                pad->gamepad = SDL_OpenGamepad(others[0]);
            SDL_free(others);
        }
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        if (event->gbutton.which == id)
            button(pad, input, (SDL_GamepadButton)event->gbutton.button, event->gbutton.down, now);
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        int value = event->gaxis.value;
        if (event->gaxis.which != id)
            break;
        analog(pad, (SDL_GamepadAxis)event->gaxis.axis, (Sint16)value);

        /* The left stick selects in menus, the right one adjusts the
           anti-roll bars on the track. */
        bool menu = pad->mode == PAD_MENU;
        if (!menu && game->info_boxes)
            break;
        const SDL_Scancode *keys = menu ? stick_keys : bar_keys;
        int horizontal = menu ? SDL_GAMEPAD_AXIS_LEFTX : SDL_GAMEPAD_AXIS_RIGHTX;
        if (event->gaxis.axis == horizontal || event->gaxis.axis == horizontal + 1) {
            int first = event->gaxis.axis == horizontal ? 0 : 2;
            stick_key(pad, input, LEFT_STICK + first, keys[first], -value, now);
            stick_key(pad, input, LEFT_STICK + first + 1, keys[first + 1], value, now);
        }
        break;
    }
    }
}

void pad_update(Pad *pad, Input *input, uint64_t now)
{
    for (int i = 0; i < (int)SDL_arraysize(pad->held); ++i) {
        /* The left stick steers as soon as the car drives. */
        if (i >= LEFT_STICK && pad->mode != PAD_MENU && pad->held[i] >= SDL_SCANCODE_RIGHT &&
            pad->held[i] <= SDL_SCANCODE_UP)
            release(pad, input, i);
        if (pad->held[i] && pad->mode != PAD_DRIVING && now >= pad->repeat[i]) {
            pad->repeat[i] = now + REPEAT_NEXT;
            input_key(input, pad->held[i], true);
        }
    }
}

static bool is_axis(uint32_t device)
{
    return device == 1 || device == 2 || device == 5 || device == 6 || device == 9 || device == 10;
}

void pad_controls_begin(Machine *m)
{
    /* Undo the changes that pad_controls_apply made for the physics. */
    game_set32(m, GAME_STEER_DIGITAL, !is_axis(game32(m, GAME_STEER_DEVICE)));
    game_set32(m, GAME_THROTTLE_DIGITAL, !is_axis(game32(m, GAME_THROTTLE_DEVICE)));
}

void pad_controls_apply(Pad *pad, Machine *m, Input *input)
{
    uint32_t esp, throttle, brake, reverse;
    if (!pad->gamepad)
        return;
    int throttle_register = game->brake_in_esi ? UC_X86_REG_ECX : UC_X86_REG_ESI;
    int brake_register = game->brake_in_esi ? UC_X86_REG_ESI : UC_X86_REG_ECX;
    uc_reg_read(m->uc, UC_X86_REG_ESP, &esp);
    uc_reg_read(m->uc, throttle_register, &throttle);
    uc_reg_read(m->uc, brake_register, &brake);
    uc_reg_read(m->uc, UC_X86_REG_EDI, &reverse);

    /* The device that was used last steers. Digital steering turns the
       wheel at a fixed rate, which an analog stick must not. */
    if (pad->steer == 0 && load32(m, esp + game->steer_slot))
        pad->steer_owner = false;
    if (pad->steer_owner) {
        store32(m, esp + game->steer_slot, (uint32_t)(int32_t)(pad->steer * GAME_FULL_CONTROL));
        game_set32(m, GAME_STEER_DIGITAL, 0);
    }

    if (pad->throttle == 0 && pad->brake == 0 && (throttle || brake))
        pad->pedal_owner = false;
    if (pad->pedal_owner) {
        uint32_t level = (uint32_t)(pad->brake * GAME_FULL_CONTROL);
        throttle = SDL_max(throttle, (uint32_t)(pad->throttle * GAME_FULL_CONTROL));
        if (level > brake)
            brake = level;
        if (brake && game_has(GAME_BRAKE_LEVEL))
            game_set32(m, GAME_BRAKE_LEVEL, brake);
        game_set32(m, GAME_THROTTLE_DIGITAL, 0);
    }
    if (pad->reverse)
        reverse = GAME_FULL_CONTROL;
    uc_reg_write(m->uc, throttle_register, &throttle);
    uc_reg_write(m->uc, brake_register, &brake);
    uc_reg_write(m->uc, UC_X86_REG_EDI, &reverse);

    /* -1 leaves shifting to the game. */
    if (game32(m, GAME_SHIFT_UP) != 0xffffffff) {
        if (pad->shift_up)
            game_set32(m, GAME_SHIFT_UP, 1);
        if (pad->shift_down)
            game_set32(m, GAME_SHIFT_DOWN, 1);
    }
    pad->shift_up = pad->shift_down = false;

    if (pad->boost_step && game->boost_steps) {
        SDL_Scancode key = pad->boost_step > 0 ? SDL_SCANCODE_L : SDL_SCANCODE_K;
        input_key(input, key, true);
        input_key(input, key, false);
        pad->boost_step = 0;
    } else if (pad->boost_step && game_has(GAME_BOOST)) {
        int level = SDL_clamp((int)game32(m, GAME_BOOST) + pad->boost_step, 1, 9);
        input_key(input, (SDL_Scancode)(SDL_SCANCODE_1 + level - 1), true);
        input_key(input, (SDL_Scancode)(SDL_SCANCODE_1 + level - 1), false);
        pad->boost_step = 0;
    }
}
