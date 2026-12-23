/*
Copyright (C) 2025 The Quake II RTX Authors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

//
// gamepad.c -- game controller support via the SDL3 gamepad API
//

#include "client.h"

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_init.h>

/*
===============================================================================

GAMEPAD SUPPORT

The gamepad state is polled once per frame from IN_Frame(). Analog sticks
feed the movement/look code in input.c through the gpad_state structure.

Digital buttons are virtual keys (K_PAD_* in keys.h), so they are ordinary
bindable keys: pressing one sends a key event, and whatever command is bound
to that key is executed through the normal key machinery (kbuttons for held
commands, plain commands otherwise). The default bindings are applied on
initialization for keys that aren't bound yet, and can be changed in the key
binding menus (Options -> input setup / action key bindings / weapon and item
bindings / function key bindings), where gamepad buttons can also be captured
by pressing them.

Default button mapping (Xbox layout / PlayStation layout):

    right trigger (R2)       +attack
    left trigger  (L2)       +moveup (jump / swim up)
    south     (A / Cross)    +moveup (jump / swim up)
    east      (B / Circle)   +movedown (crouch / swim down)
    west      (X / Square)   weaplast
    north     (Y / Triangle) inven
    left btn  (LB / L1)      weapprev
    right btn (RB / R1)      weapnext
    back      (Select)       help computer
    left stick  (L3)         quick load
    right stick (R3)         quick save
    dpad up                  use item
    dpad left                prev item
    dpad right               next item
    start     (Options)      open the game menu / back out of menus

In menus, the dpad navigates (with auto-repeat), south selects (enter), and
east and start back out (escape); while a key binding capture is in progress,
buttons are passed through as raw key events so that they can be rebound
(start cancels the capture, like escape on keyboard; east is itself bindable,
so its press is deferred until release -- tapping it binds it, holding it for
two seconds cancels the capture instead).

Left stick moves, right stick looks. Triggers act as buttons once pressed
past 50%. Sticks go through a radial dead zone with rescaling; the left
stick's response is additionally shaped by a sensitivity curve (full
deflection always runs at full speed).

Gyro aim: with in_gamepad_gyro enabled, physically rotating the controller
turns and tilts the view directly (the right stick keeps working on top of
it). The raw gyro rates are corrected for a calibrated drift offset that
compensates the sensor's natural drift when held still: run the "calibrate
gyro" action in the controller menu (or the gamepad_calibrate_gyro command)
and hold the controller still while it samples for a few seconds; movement
during sampling restarts it. The offset is stored in in_gamepad_gyrooffset_x
/ _y / _z (rad/s per axis) and survives restarts.

The controller rumbles for gameplay feedback: firing the local player's
weapon, taking damage and picking up items (see GPAD_Rumble and the call
sites in effects.c / parse.c).

Console variables:

    in_gamepad                enable/disable gamepad input (default 1)
    in_gamepad_movespeed      left stick sensitivity, shapes the response
                              curve below full deflection (default 1,
                              linear; higher values react more strongly to
                              small deflections, full deflection always runs
                              at full speed)
    in_gamepad_lookspeed      right stick sensitivity, applied on top of
                              cl_yawspeed/cl_pitchspeed (default 1)
    in_gamepad_movedeadzone   left stick dead zone, 0..0.5 (default 0.05)
    in_gamepad_lookdeadzone   right stick dead zone, 0..0.5 (default 0.05)
    in_gamepad_rumble         enable/disable controller rumble (default 1)
    in_gamepad_gyro           enable/disable gyro aim (default 0)
    in_gamepad_gyrospeed      gyro sensitivity, 1 maps the controller
                              rotation 1:1 to the view rotation (default 2.5)
    in_gamepad_gyrooffset_x   calibrated gyro drift offsets in rad/s, one
    in_gamepad_gyrooffset_y   per axis, set by gamepad_calibrate_gyro
    in_gamepad_gyrooffset_z

===============================================================================
*/

#define GPAD_TRIGGER_DOWN     0.5f    // trigger press threshold (normalized axis)
#define GPAD_REPEAT_DELAY     350     // ms before menu key auto-repeat kicks in
#define GPAD_REPEAT_TIME      70      // ms between auto-repeat menu key events
#define GPAD_BIND_HOLD_TIME   2000    // ms east (B) must be held during key
                                      // binding capture to cancel it
#define GPAD_RAD2DEG          (180.0f / M_PI)   // rad/s -> deg/s
#define GPAD_CALIBRATE_TIME   3000    // ms of stillness sampled when
                                      // calibrating the gyro drift
#define GPAD_CALIBRATE_MOVE   0.25f   // rad/s above which movement
                                      // invalidates the calibration samples

#define GPAD_CONTEXT_NONE     0
#define GPAD_CONTEXT_GAME     1
#define GPAD_CONTEXT_MENU     2

// physical buttons, tracked for edge detection; each maps to a K_PAD_*
// virtual key, so buttons are ordinary bindable keys
enum {
    GPAD_BTN_RT,         // right trigger
    GPAD_BTN_LT,         // left trigger
    GPAD_BTN_A,          // south (A / cross)
    GPAD_BTN_B,          // east (B / circle)
    GPAD_BTN_X,          // west (X / square)
    GPAD_BTN_Y,          // north (Y / triangle)
    GPAD_BTN_LB,         // left shoulder
    GPAD_BTN_RB,         // right shoulder
    GPAD_BTN_BACK,       // back / select
    GPAD_BTN_GUIDE,      // guide (PS / Xbox button)
    GPAD_BTN_START,      // start / options
    GPAD_BTN_L3,         // left stick click
    GPAD_BTN_R3,         // right stick click
    GPAD_BTN_DPAD_UP,
    GPAD_BTN_DPAD_DOWN,
    GPAD_BTN_DPAD_LEFT,
    GPAD_BTN_DPAD_RIGHT,
    GPAD_BTN_COUNT
};

// virtual key for each physical button (same order as the enum above)
static const int gpad_keymap[GPAD_BTN_COUNT] = {
    K_PAD_RT,
    K_PAD_LT,
    K_PAD_A,
    K_PAD_B,
    K_PAD_X,
    K_PAD_Y,
    K_PAD_LB,
    K_PAD_RB,
    K_PAD_BACK,
    K_PAD_GUIDE,
    K_PAD_START,
    K_PAD_L3,
    K_PAD_R3,
    K_PAD_DPAD_UP,
    K_PAD_DPAD_DOWN,
    K_PAD_DPAD_LEFT,
    K_PAD_DPAD_RIGHT
};

// default bindings, applied on initialization for keys that aren't bound
// yet (so that user bindings from the config take precedence)
static const struct {
    int             key;
    const char      *cmd;
} gpad_defaults[] = {
    { K_PAD_RT,          "+attack" },
    { K_PAD_LT,          "+moveup" },
    { K_PAD_A,           "+moveup" },
    { K_PAD_B,           "+movedown" },
    { K_PAD_X,           "weaplast" },
    { K_PAD_Y,           "inven" },
    { K_PAD_LB,          "weapprev" },
    { K_PAD_RB,          "weapnext" },
    { K_PAD_BACK,        "help" },
    { K_PAD_L3,          "load quick" },
    { K_PAD_R3,          "save quick" },
    { K_PAD_DPAD_UP,     "invuse" },
    { K_PAD_DPAD_LEFT,   "invprev" },
    { K_PAD_DPAD_RIGHT,  "invnext" },
    { K_PAD_START,       "pushmenu game" }
};

#define GPAD_DEFAULT_COUNT    ((int)(sizeof(gpad_defaults) / sizeof(gpad_defaults[0])))

// rumble presets: low frequency (heavy motor), high frequency (light motor)
// intensities normalized to 0..1, and the effect duration in ms; the caller
// supplied scale multiplies the intensities
static const struct {
    float       low;
    float       high;
    unsigned    duration_ms;
} gpad_rumble_presets[] = {
    { 0.25f, 0.60f,  70 },   // GPAD_RUMBLE_SHOT: a short buzz per shot
    { 0.80f, 0.40f, 200 },   // GPAD_RUMBLE_DAMAGE: a heavy thump, scaled
    { 0.00f, 0.35f,  50 }    // GPAD_RUMBLE_PICKUP: a light tick
};

typedef struct {
    SDL_Gamepad *gamepad;
    bool        inited;
} gpad_t;

// menu navigation keys with auto-repeat (dpad)
typedef struct {
    bool        down;
    unsigned    next;   // time of the next auto-repeat event
} gpad_repeat_t;

static gpad_t gpad;
gpad_state_t gpad_state;

cvar_t *in_gamepad;
cvar_t *in_gamepad_movespeed;
cvar_t *in_gamepad_lookspeed;
cvar_t *in_gamepad_movedeadzone;
cvar_t *in_gamepad_lookdeadzone;
cvar_t *in_gamepad_rumble;
cvar_t *in_gamepad_gyro;
cvar_t *in_gamepad_gyrospeed;
cvar_t *in_gamepad_gyrooffset_x;
cvar_t *in_gamepad_gyrooffset_y;
cvar_t *in_gamepad_gyrooffset_z;

// previous frame's state, for edge detection
static struct {
    int             context;
    bool            btn[GPAD_BTN_COUNT];     // raw physical button states
    gpad_repeat_t   repeat[4];               // dpad up, down, left, right
    bool            menu_enter;              // south button as enter in menus
    bool            bind_hold;               // east held during binding capture
    unsigned        bind_hold_time;          // when east went down (ms)
} prev;

// gyro drift calibration state (see GPAD_GyroCalibrate)
static struct {
    unsigned    end_time;     // when the sampling window ends (0 = inactive)
    float       sum[3];       // accumulated raw gyro rates
    int         count;        // number of samples taken
} gyro_cal;

/*
================
GPAD_Axis
================
*/
static float GPAD_Axis(SDL_GamepadAxis axis)
{
    return SDL_GetGamepadAxis(gpad.gamepad, axis) / 32767.0f;
}

/*
================
GPAD_TriggerDown
================
*/
static bool GPAD_TriggerDown(SDL_GamepadAxis axis)
{
    return GPAD_Axis(axis) > GPAD_TRIGGER_DOWN;
}

/*
================
GPAD_DeadzoneStick

Radial dead zone with rescaling: the area inside the dead zone circle maps
to zero, the rest of the stick keeps its full range and diagonal input is
clamped to a unit circle.
================
*/
static void GPAD_DeadzoneStick(float *x, float *y, float dz)
{
    float mag = sqrtf(*x * *x + *y * *y);

    if (mag < dz) {
        *x = 0;
        *y = 0;
        return;
    }

    // remap the magnitude from [dz .. 1] to [0 .. 1], then clamp diagonals
    mag = (mag - dz) / (mag * (1.0f - dz));
    *x *= mag;
    *y *= mag;

    mag = sqrtf(*x * *x + *y * *y);
    if (mag > 1.0f) {
        *x /= mag;
        *y /= mag;
    }
}

/*
================
GPAD_SensitivityStick

Shapes the stick response with a power curve. Full deflection always maps
to full magnitude (the sensitivity never caps the maximum speed), while the
sensitivity changes how the speed ramps up below that: high sensitivity
reacts more strongly to small deflections (concave curve), low sensitivity
is more gradual (convex curve). The curve is applied radially, so diagonal
input keeps its direction and magnitude.
================
*/
static void GPAD_SensitivityStick(float *x, float *y, float sens)
{
    float mag = sqrtf(*x * *x + *y * *y);
    float scaled;

    if (mag <= 0.0f) {
        return;
    }

    sens = Q_clipf(sens, 0.1f, 10.0f);
    scaled = powf(mag, 1.0f / sens);

    *x *= scaled / mag;
    *y *= scaled / mag;
}

/*
================
GPAD_ReadGyro

Reads the raw gyroscope rates (rad/s) of the connected gamepad: rates[0]
is the nod rate (positive = tilting up), rates[1] the turn rate (positive
= turning left) and rates[2] the roll rate, in the controller's frame.
Returns false if no gamepad is connected or the read fails (e.g. the
controller has no gyroscope).
================
*/
static bool GPAD_ReadGyro(float rates[3])
{
    return gpad.inited && gpad.gamepad &&
           SDL_GetGamepadSensorData(gpad.gamepad, SDL_SENSOR_GYRO, rates, 3);
}

/*
================
GPAD_SetDefaultBindings

Applies the default button bindings for keys that aren't bound yet, so that
bindings restored from the config take precedence.
================
*/
static void GPAD_SetDefaultBindings(void)
{
    int i;

    for (i = 0; i < GPAD_DEFAULT_COUNT; i++) {
        if (!Key_GetBindingForKey(gpad_defaults[i].key)) {
            Key_SetBinding(gpad_defaults[i].key, gpad_defaults[i].cmd);
        }
    }
}

/*
================
GPAD_EscapePair

Sends a complete escape key press (down followed by up) on a button's
rising edge. The engine's escape handling only acts on key down events,
but the key down state must be cleared again or the hardcoded escape
handling would stop working (it ignores autorepeats).
================
*/
static void GPAD_EscapePair(bool down, int idx)
{
    if (down && !prev.btn[idx]) {
        Key_Event(K_ESCAPE, true, com_eventTime);
        Key_Event(K_ESCAPE, false, com_eventTime);
    }
}

/*
================
GPAD_RepeatKey

Holds a menu key down while the button is held, with auto-repeat.
================
*/
static void GPAD_RepeatKey(gpad_repeat_t *rep, bool down, int key)
{
    unsigned t = com_eventTime;

    if (down) {
        if (!rep->down) {
            rep->down = true;
            rep->next = t + GPAD_REPEAT_DELAY;
            Key_Event(key, true, t);
        } else if (t >= rep->next) {
            rep->next = t + GPAD_REPEAT_TIME;
            Key_Event(key, true, t);
        }
    } else if (rep->down) {
        rep->down = false;
        Key_Event(key, false, t);
    }
}

/*
================
GPAD_ReleaseAll

Releases everything that was held or pressed down in the previous context,
so that no button or key stays stuck when the context changes (game <->
menus), the gamepad is disconnected or input gets disabled. The raw
physical button states are intentionally kept so that buttons held across
the transition don't re-trigger.
================
*/
static void GPAD_ReleaseAll(void)
{
    int i;

    // release the virtual keys the engine still considers down, so that
    // held buttons don't stay held across the context switch
    for (i = 0; i < GPAD_BTN_COUNT; i++) {
        if (Key_IsDown(gpad_keymap[i])) {
            Key_Event(gpad_keymap[i], false, com_eventTime);
        }
    }

    GPAD_RepeatKey(&prev.repeat[0], false, K_UPARROW);
    GPAD_RepeatKey(&prev.repeat[1], false, K_DOWNARROW);
    GPAD_RepeatKey(&prev.repeat[2], false, K_LEFTARROW);
    GPAD_RepeatKey(&prev.repeat[3], false, K_RIGHTARROW);

    if (prev.menu_enter) {
        prev.menu_enter = false;
        Key_Event(K_ENTER, false, com_eventTime);
    }
}

/*
================
GPAD_Rumble

Starts a rumble effect on the gamepad. "scale" (0..1) scales the effect
intensity; each call cancels any previous effect. Does nothing when no
gamepad is connected, input is disabled or rumble is turned off.
================
*/
void GPAD_Rumble(gpad_rumble_t effect, float scale)
{
    unsigned low, high;

    if (effect < 0 || effect >= GPAD_RUMBLE_COUNT ||
        !gpad.inited || !gpad.gamepad || !gpad_state.active ||
        !in_gamepad_rumble->integer) {
        return;
    }

    scale = Q_clipf(scale, 0.0f, 1.0f);
    if (scale <= 0.0f) {
        return;
    }

    low = (unsigned)(gpad_rumble_presets[effect].low * scale * 65535.0f + 0.5f);
    high = (unsigned)(gpad_rumble_presets[effect].high * scale * 65535.0f + 0.5f);

    SDL_RumbleGamepad(gpad.gamepad, (Uint16)low, (Uint16)high,
                      gpad_rumble_presets[effect].duration_ms);
}

/*
================
GPAD_GyroCalibrate

Runs the gyro drift calibration started by gamepad_calibrate_gyro: samples
the raw gyro rates while the controller is held still and stores their
average as the drift offset, which is subtracted from all subsequent
readings. Any real movement invalidates the samples and restarts the
sampling window.
================
*/
static void GPAD_GyroCalibrate(void)
{
    float rates[3];
    int i;

    if (!gyro_cal.end_time) {
        return;
    }

    if (GPAD_ReadGyro(rates)) {
        for (i = 0; i < 3; i++) {
            if (fabsf(rates[i]) > GPAD_CALIBRATE_MOVE) {
                // movement: throw the samples away and start over
                gyro_cal.sum[0] = gyro_cal.sum[1] = gyro_cal.sum[2] = 0;
                gyro_cal.count = 0;
                gyro_cal.end_time = com_eventTime + GPAD_CALIBRATE_TIME;
                SCR_CenterPrint("Gyro calibration: movement detected, hold the controller still.");
                return;
            }
        }

        for (i = 0; i < 3; i++) {
            gyro_cal.sum[i] += rates[i];
        }
        gyro_cal.count++;
    }

    if (com_eventTime < gyro_cal.end_time) {
        return;
    }

    gyro_cal.end_time = 0;

    if (!gyro_cal.count) {
        SCR_CenterPrint("Gyro calibration failed: no gyro data.");
        return;
    }

    Cvar_SetValue(in_gamepad_gyrooffset_x, gyro_cal.sum[0] / gyro_cal.count, FROM_CODE);
    Cvar_SetValue(in_gamepad_gyrooffset_y, gyro_cal.sum[1] / gyro_cal.count, FROM_CODE);
    Cvar_SetValue(in_gamepad_gyrooffset_z, gyro_cal.sum[2] / gyro_cal.count, FROM_CODE);
    SCR_CenterPrint("Gyro calibrated.");
}

/*
================
GPAD_CalibrateGyro_f

Starts the gyro drift calibration: hold the controller still while it
samples for GPAD_CALIBRATE_TIME; the average rate is stored as the drift
offset (see GPAD_GyroCalibrate).
================
*/
static void GPAD_CalibrateGyro_f(void)
{
    if (!gpad.inited || !gpad.gamepad) {
        SCR_CenterPrint("Gyro calibration failed: no gamepad connected.");
        return;
    }

    if (!SDL_GamepadHasSensor(gpad.gamepad, SDL_SENSOR_GYRO)) {
        SCR_CenterPrint("Gyro calibration failed: this gamepad has no gyroscope.");
        return;
    }

    gyro_cal.sum[0] = gyro_cal.sum[1] = gyro_cal.sum[2] = 0;
    gyro_cal.count = 0;
    gyro_cal.end_time = com_eventTime + GPAD_CALIBRATE_TIME;
    SCR_CenterPrint("Calibrating gyro: hold the controller still...");
}

/*
================
GPAD_GetContext
================
*/
static int GPAD_GetContext(void)
{
    if (!gpad.inited || !gpad.gamepad || !in_gamepad->integer) {
        return GPAD_CONTEXT_NONE;
    }

    if (cls.active != ACT_ACTIVATED) {
        return GPAD_CONTEXT_NONE;    // the window doesn't have focus
    }

    if (cls.key_dest == KEY_GAME) {
        return GPAD_CONTEXT_GAME;
    }

    if (cls.key_dest & (KEY_MENU | KEY_CONSOLE | KEY_MESSAGE)) {
        return GPAD_CONTEXT_MENU;
    }

    return GPAD_CONTEXT_NONE;
}

/*
================
GPAD_Init
================
*/
void GPAD_Init(void)
{
    SDL_JoystickID *gamepads;
    int num_gamepads = 0;
    int i;

    if (gpad.inited) {
        return;
    }

    in_gamepad = Cvar_Get("in_gamepad", "1", CVAR_ARCHIVE);
    in_gamepad_movespeed = Cvar_Get("in_gamepad_movespeed", "1", CVAR_ARCHIVE);
    in_gamepad_lookspeed = Cvar_Get("in_gamepad_lookspeed", "1", CVAR_ARCHIVE);
    in_gamepad_movedeadzone = Cvar_Get("in_gamepad_movedeadzone", "0.05", CVAR_ARCHIVE);
    in_gamepad_lookdeadzone = Cvar_Get("in_gamepad_lookdeadzone", "0.05", CVAR_ARCHIVE);
    in_gamepad_rumble = Cvar_Get("in_gamepad_rumble", "1", CVAR_ARCHIVE);
    in_gamepad_gyro = Cvar_Get("in_gamepad_gyro", "0", CVAR_ARCHIVE);
    in_gamepad_gyrospeed = Cvar_Get("in_gamepad_gyrospeed", "2.5", CVAR_ARCHIVE);
    in_gamepad_gyrooffset_x = Cvar_Get("in_gamepad_gyrooffset_x", "0", CVAR_ARCHIVE);
    in_gamepad_gyrooffset_y = Cvar_Get("in_gamepad_gyrooffset_y", "0", CVAR_ARCHIVE);
    in_gamepad_gyrooffset_z = Cvar_Get("in_gamepad_gyrooffset_z", "0", CVAR_ARCHIVE);

    Cmd_AddCommand("gamepad_calibrate_gyro", GPAD_CalibrateGyro_f);

    GPAD_SetDefaultBindings();

    if (!SDL_WasInit(SDL_INIT_GAMEPAD)) {
        if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
            Com_DPrintf("Couldn't initialize SDL gamepad subsystem: %s\n",
                        SDL_GetError());
        }
    }

    gpad.inited = true;

    // open the first connected gamepad; hot-plugged controllers are picked
    // up through gamepad events (see GPAD_DeviceEvent)
    gamepads = SDL_GetGamepads(&num_gamepads);
    if (gamepads) {
        for (i = 0; i < num_gamepads; i++) {
            gpad.gamepad = SDL_OpenGamepad(gamepads[i]);
            if (gpad.gamepad) {
                // make sure the gyroscope reports data (for gyro aim and
                // drift calibration); harmless on controllers without one
                SDL_SetGamepadSensorEnabled(gpad.gamepad, SDL_SENSOR_GYRO, true);
                Com_Printf("Using gamepad: %s\n", SDL_GetGamepadName(gpad.gamepad));
                break;
            }
        }
        SDL_free(gamepads);
    }

    if (!gpad.gamepad) {
        Com_DPrintf("No gamepad found.\n");
    }
}

/*
================
GPAD_Shutdown
================
*/
void GPAD_Shutdown(void)
{
    if (gpad.gamepad) {
        SDL_CloseGamepad(gpad.gamepad);
        gpad.gamepad = NULL;
    }

    gpad.inited = false;

    GPAD_ReleaseAll();

    memset(&gpad_state, 0, sizeof(gpad_state));
}

/*
================
GPAD_DeviceEvent

Handles SDL_EVENT_GAMEPAD_ADDED / SDL_EVENT_GAMEPAD_REMOVED events fed in
by the video backend's event pump.
================
*/
void GPAD_DeviceEvent(int type, unsigned int which)
{
    if (!gpad.inited) {
        return;
    }

    if (type == SDL_EVENT_GAMEPAD_ADDED) {
        if (!gpad.gamepad) {
            gpad.gamepad = SDL_OpenGamepad((SDL_JoystickID)which);
            if (gpad.gamepad) {
                SDL_SetGamepadSensorEnabled(gpad.gamepad, SDL_SENSOR_GYRO, true);
                Com_Printf("Gamepad connected: %s\n",
                           SDL_GetGamepadName(gpad.gamepad));
            } else {
                Com_DPrintf("Couldn't open gamepad %u: %s\n",
                            which, SDL_GetError());
            }
        }
    } else if (type == SDL_EVENT_GAMEPAD_REMOVED) {
        if (gpad.gamepad && SDL_GetGamepadID(gpad.gamepad) == (SDL_JoystickID)which) {
            Com_Printf("Gamepad disconnected.\n");
            SDL_CloseGamepad(gpad.gamepad);
            gpad.gamepad = NULL;
        }
    }
}

/*
================
GPAD_Frame
================
*/
void GPAD_Frame(void)
{
    bool btn[GPAD_BTN_COUNT];
    int context;
    int i;

    // clear the analog state; it is refilled below when active
    gpad_state.forward = 0;
    gpad_state.side = 0;
    gpad_state.yaw = 0;
    gpad_state.pitch = 0;
    gpad_state.gyaw = 0;
    gpad_state.gpitch = 0;
    gpad_state.any = false;

    context = GPAD_GetContext();

    if (context != prev.context) {
        if (prev.context != GPAD_CONTEXT_NONE) {
            GPAD_ReleaseAll();
        }
        prev.context = context;
    }

    // the deferred east press only matters during key binding capture
    if (context != GPAD_CONTEXT_MENU || !Key_IsWaitingKey()) {
        prev.bind_hold = false;
    }

    // gyro drift calibration runs in any context (it is typically started
    // from the controller menu) and needs only a connected gamepad
    GPAD_GyroCalibrate();

    gpad_state.active = (context != GPAD_CONTEXT_NONE);

    if (context == GPAD_CONTEXT_NONE) {
        return;
    }

    // ---------------- read buttons ----------------

    btn[GPAD_BTN_RT] = GPAD_TriggerDown(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    btn[GPAD_BTN_LT] = GPAD_TriggerDown(SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
    btn[GPAD_BTN_A] = SDL_GetGamepadButton(gpad.gamepad, SDL_GAMEPAD_BUTTON_SOUTH);
    btn[GPAD_BTN_B] = SDL_GetGamepadButton(gpad.gamepad, SDL_GAMEPAD_BUTTON_EAST);
    btn[GPAD_BTN_X] = SDL_GetGamepadButton(gpad.gamepad, SDL_GAMEPAD_BUTTON_WEST);
    btn[GPAD_BTN_Y] = SDL_GetGamepadButton(gpad.gamepad, SDL_GAMEPAD_BUTTON_NORTH);
    btn[GPAD_BTN_LB] = SDL_GetGamepadButton(gpad.gamepad, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
    btn[GPAD_BTN_RB] = SDL_GetGamepadButton(gpad.gamepad, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    btn[GPAD_BTN_BACK] = SDL_GetGamepadButton(gpad.gamepad, SDL_GAMEPAD_BUTTON_BACK);
    btn[GPAD_BTN_GUIDE] = SDL_GetGamepadButton(gpad.gamepad, SDL_GAMEPAD_BUTTON_GUIDE);
    btn[GPAD_BTN_START] = SDL_GetGamepadButton(gpad.gamepad, SDL_GAMEPAD_BUTTON_START);
    btn[GPAD_BTN_L3] = SDL_GetGamepadButton(gpad.gamepad, SDL_GAMEPAD_BUTTON_LEFT_STICK);
    btn[GPAD_BTN_R3] = SDL_GetGamepadButton(gpad.gamepad, SDL_GAMEPAD_BUTTON_RIGHT_STICK);
    btn[GPAD_BTN_DPAD_UP] = SDL_GetGamepadButton(gpad.gamepad, SDL_GAMEPAD_BUTTON_DPAD_UP);
    btn[GPAD_BTN_DPAD_DOWN] = SDL_GetGamepadButton(gpad.gamepad, SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    btn[GPAD_BTN_DPAD_LEFT] = SDL_GetGamepadButton(gpad.gamepad, SDL_GAMEPAD_BUTTON_DPAD_LEFT);
    btn[GPAD_BTN_DPAD_RIGHT] = SDL_GetGamepadButton(gpad.gamepad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT);

    // ---------------- game context ----------------

    if (context == GPAD_CONTEXT_GAME) {
        float lx = GPAD_Axis(SDL_GAMEPAD_AXIS_LEFTX);
        float ly = GPAD_Axis(SDL_GAMEPAD_AXIS_LEFTY);
        float rx = GPAD_Axis(SDL_GAMEPAD_AXIS_RIGHTX);
        float ry = GPAD_Axis(SDL_GAMEPAD_AXIS_RIGHTY);

        GPAD_DeadzoneStick(&lx, &ly, Q_clipf(in_gamepad_movedeadzone->value, 0.0f, 0.5f));
        GPAD_DeadzoneStick(&rx, &ry, Q_clipf(in_gamepad_lookdeadzone->value, 0.0f, 0.5f));

        // shape the left stick response; the right stick stays linear
        GPAD_SensitivityStick(&lx, &ly, in_gamepad_movespeed->value);

        // stick up is forward, stick down is backward
        gpad_state.forward = -ly;
        gpad_state.side = lx;
        gpad_state.yaw = rx;
        gpad_state.pitch = ry;

        // gyro aim: physically rotating the controller drives the view on
        // top of the right stick; the calibrated drift offset is subtracted
        // from the raw rates and the result is converted to degrees per
        // second scaled by the sensitivity. Positive yaw means look right
        // and positive pitch means look down (same convention as the right
        // stick), while a positive gyro rate means turn left / tilt up.
        if (in_gamepad_gyro->integer) {
            float rates[3];
            float sens = Q_clipf(in_gamepad_gyrospeed->value, 0.1f, 10.0f);

            if (GPAD_ReadGyro(rates)) {
                gpad_state.gyaw = (in_gamepad_gyrooffset_y->value - rates[1]) *
                                  GPAD_RAD2DEG * sens;
                gpad_state.gpitch = (in_gamepad_gyrooffset_x->value - rates[0]) *
                                    GPAD_RAD2DEG * sens;
            }
        }

        for (i = 0; i < GPAD_BTN_COUNT; i++) {
            gpad_state.any |= btn[i];
        }

        // buttons are ordinary keys: send key events so that whatever is
        // bound to them gets executed (see the key binding menus)
        for (i = 0; i < GPAD_BTN_COUNT; i++) {
            if (btn[i] != prev.btn[i]) {
                Key_Event(gpad_keymap[i], btn[i], com_eventTime);
            }
        }
    } else if (Key_IsWaitingKey()) {
        // ---------------- menu context, binding capture ----------------

        // a key binding capture is in progress: pass raw button events so
        // that gamepad buttons can be bound from the key binding menus.
        // start cancels the capture, like escape on keyboard. east (B) is
        // itself bindable, so its press is deferred until release: tapping
        // it binds it (the events are sent together on release), holding it
        // for GPAD_BIND_HOLD_TIME cancels the capture instead.
        if (btn[GPAD_BTN_B]) {
            if (!prev.bind_hold) {
                prev.bind_hold = true;
                prev.bind_hold_time = com_eventTime;
            } else if (com_eventTime - prev.bind_hold_time >= GPAD_BIND_HOLD_TIME) {
                prev.bind_hold = false;
                Key_Event(K_ESCAPE, true, com_eventTime);
                Key_Event(K_ESCAPE, false, com_eventTime);
            }
        } else if (prev.bind_hold) {
            prev.bind_hold = false;
            Key_Event(K_PAD_B, true, com_eventTime);
            Key_Event(K_PAD_B, false, com_eventTime);
        }

        for (i = 0; i < GPAD_BTN_COUNT; i++) {
            if (btn[i] != prev.btn[i]) {
                int key = gpad_keymap[i];

                if (i == GPAD_BTN_B) {
                    continue;   // deferred, handled above
                }

                if (btn[i] && i == GPAD_BTN_START) {
                    key = K_ESCAPE;
                }

                Key_Event(key, btn[i], com_eventTime);
            }
        }
    } else {
        // ---------------- menu context ----------------

        // dpad navigates menus
        GPAD_RepeatKey(&prev.repeat[0], btn[GPAD_BTN_DPAD_UP], K_UPARROW);
        GPAD_RepeatKey(&prev.repeat[1], btn[GPAD_BTN_DPAD_DOWN], K_DOWNARROW);
        GPAD_RepeatKey(&prev.repeat[2], btn[GPAD_BTN_DPAD_LEFT], K_LEFTARROW);
        GPAD_RepeatKey(&prev.repeat[3], btn[GPAD_BTN_DPAD_RIGHT], K_RIGHTARROW);

        // south selects (enter), east and start back out (escape)
        if (btn[GPAD_BTN_A]) {
            if (!prev.btn[GPAD_BTN_A] && !prev.menu_enter) {
                prev.menu_enter = true;
                Key_Event(K_ENTER, true, com_eventTime);
            }
        } else if (prev.menu_enter) {
            prev.menu_enter = false;
            Key_Event(K_ENTER, false, com_eventTime);
        }

        GPAD_EscapePair(btn[GPAD_BTN_B], GPAD_BTN_B);
        GPAD_EscapePair(btn[GPAD_BTN_START], GPAD_BTN_START);
    }

    // remember the raw physical states for next frame's edge detection
    memcpy(prev.btn, btn, sizeof(btn));
}