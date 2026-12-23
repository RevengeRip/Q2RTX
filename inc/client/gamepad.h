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

#pragma once

//
// gamepad.h -- game controller (gamepad) input support
//
// The gamepad state is polled once per frame by GPAD_Frame() and consumed
// by the movement/look code in input.c. Digital buttons are translated into
// ordinary engine commands (key events or text injected into the command
// buffer), so they behave exactly like keyboard/mouse bindings.
//

// analog + digital summary of the gamepad state for the current frame
typedef struct {
    bool    active;     // a gamepad is connected and input is accepted
    float   forward;    // left stick Y axis, -1..1 (analog move fraction,
                        // dead zone + sensitivity curve applied)
    float   side;       // left stick X axis, -1..1 (same processing)
    float   yaw;        // right stick X axis, -1..1 (look, dead zone applied)
    float   pitch;      // right stick Y axis, -1..1 (look, dead zone applied)
    float   gyaw;       // gyro aim yaw rate in degrees per second (positive
                        // = look right, same convention as yaw above); zero
                        // when gyro aim is off
    float   gpitch;     // gyro aim pitch rate in degrees per second (positive
                        // = look down, same convention as pitch above)
    bool    any;        // any action button or trigger is held (BUTTON_ANY)
} gpad_state_t;

extern gpad_state_t gpad_state;

// rumble effects; "scale" (0..1) scales the effect intensity
typedef enum {
    GPAD_RUMBLE_SHOT,      // the local player fired their weapon
    GPAD_RUMBLE_DAMAGE,    // the local player took damage
    GPAD_RUMBLE_PICKUP,    // the local player picked up an item
    GPAD_RUMBLE_COUNT
} gpad_rumble_t;

extern cvar_t *in_gamepad;
extern cvar_t *in_gamepad_movespeed;
extern cvar_t *in_gamepad_lookspeed;
extern cvar_t *in_gamepad_movedeadzone;
extern cvar_t *in_gamepad_lookdeadzone;
extern cvar_t *in_gamepad_rumble;
extern cvar_t *in_gamepad_gyro;
extern cvar_t *in_gamepad_gyrospeed;
extern cvar_t *in_gamepad_gyrooffset_x;
extern cvar_t *in_gamepad_gyrooffset_y;
extern cvar_t *in_gamepad_gyrooffset_z;

void GPAD_Init(void);
void GPAD_Shutdown(void);
void GPAD_Frame(void);
void GPAD_Rumble(gpad_rumble_t effect, float scale);

// type is an SDL_EVENT_GAMEPAD_* event code, which is the gamepad device
// instance id (kept as plain integers so this header stays SDL-free)
void GPAD_DeviceEvent(int type, unsigned int which);