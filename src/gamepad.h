#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <ihslib.h>
#include <orbis/Pad.h>

enum {
    GAMEPAD_EXIT = ORBIS_PAD_BUTTON_OPTIONS | ORBIS_PAD_BUTTON_TOUCH_PAD,
    GAMEPAD_SCREEN = ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_R3,
    /* The console keeps the real PS button, so this acts as the Steam button. */
    GAMEPAD_STEAM = ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_R1 | ORBIS_PAD_BUTTON_OPTIONS
};

int gamepad_init(void);
void gamepad_close(void);
unsigned gamepad_prepare_stream(void);
uint32_t gamepad_buttons(void);
void gamepad_set_local(bool local);
/* Send a short press of the Steam (guide) button. */
void gamepad_press_steam(void);
void gamepad_attach(IHS_Session *session);

typedef struct {
    uint16_t x, y;
    uint8_t finger;
    bool tracking, down, visible;
    float cursor[2];
} GamepadPointer;

bool gamepad_pointer_poll(GamepadPointer *pointer, IHS_Session *session, bool enabled);
void gamepad_pointer_release(GamepadPointer *pointer, IHS_Session *session);
