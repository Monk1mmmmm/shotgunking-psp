/* Input devices as seen by the Sugar input layer (docs/api/input_audio.md part 1). */
#ifndef INPUT_H
#define INPUT_H

/* virtual gamepad buttons (SDL3 gamepad naming) */
enum {
    PB_A, PB_B, PB_X, PB_Y, PB_BACK, PB_GUIDE, PB_START, PB_LSTICKB, PB_RSTICKB, PB_LSHOULDER, PB_RSHOULDER,
    PB_DUP, PB_DDOWN, PB_DLEFT, PB_DRIGHT, PB_TOUCHPAD, PB_COUNT
};
/* virtual gamepad axis directions, value 0..1 */
enum {
    PA_LLEFT, PA_LRIGHT, PA_LUP, PA_LDOWN, PA_RLEFT, PA_RRIGHT, PA_RUP, PA_RDOWN, PA_LTRIG, PA_RTRIG, PA_COUNT
};

typedef struct PadState {
    int connected;
    const char *type;   /* "PS4", "Xbox360", ... */
    unsigned char btn[PB_COUNT];
    float axis[PA_COUNT];
} PadState;

typedef struct InputDevices {
    PadState pad;
    const unsigned char *keys;  /* indexed by platform scancode, may be NULL */
    int nkeys;
    int mouse_btn;              /* bit0 l, bit1 r, bit2 m */
    float mouse_x, mouse_y;     /* game pixels */
    int mouse_moved;
} InputDevices;

extern InputDevices g_in;
int  plat_key_from_name(const char *name);   /* -1 unknown */
void input_frame_update(void);               /* call once per frame after platform polled devices */
#endif
