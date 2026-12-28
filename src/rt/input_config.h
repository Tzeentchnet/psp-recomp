#ifndef PSP_RECOMP_INPUT_CONFIG_H
#define PSP_RECOMP_INPUT_CONFIG_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SR_INPUT_ACTIONS 12
#define SR_INPUT_ANALOG_DIRECTIONS 4
#define SR_INPUT_MAX_BINDINGS 4

enum SrInputAction {
    SR_INPUT_SELECT,
    SR_INPUT_START,
    SR_INPUT_UP,
    SR_INPUT_RIGHT,
    SR_INPUT_DOWN,
    SR_INPUT_LEFT,
    SR_INPUT_L,
    SR_INPUT_R,
    SR_INPUT_TRIANGLE,
    SR_INPUT_CIRCLE,
    SR_INPUT_CROSS,
    SR_INPUT_SQUARE,
};

enum SrInputAnalogDirection {
    SR_INPUT_ANALOG_UP,
    SR_INPUT_ANALOG_RIGHT,
    SR_INPUT_ANALOG_DOWN,
    SR_INPUT_ANALOG_LEFT,
};

enum SrInputKey {
    SR_KEY_NONE = 0,
    SR_KEY_ENTER = 256,
    SR_KEY_LEFT_SHIFT,
    SR_KEY_RIGHT_SHIFT,
    SR_KEY_UP,
    SR_KEY_RIGHT,
    SR_KEY_DOWN,
    SR_KEY_LEFT,
    SR_KEY_SPACE,
    SR_KEY_TAB,
    SR_KEY_BACKSPACE,
    SR_KEY_LEFT_CTRL,
    SR_KEY_RIGHT_CTRL,
};

enum SrInputPad {
    SR_PAD_NONE = 0,
    SR_PAD_SOUTH,
    SR_PAD_EAST,
    SR_PAD_WEST,
    SR_PAD_NORTH,
    SR_PAD_START,
    SR_PAD_BACK,
    SR_PAD_LEFT_SHOULDER,
    SR_PAD_RIGHT_SHOULDER,
    SR_PAD_LEFT_TRIGGER,
    SR_PAD_RIGHT_TRIGGER,
    SR_PAD_DPAD_UP,
    SR_PAD_DPAD_RIGHT,
    SR_PAD_DPAD_DOWN,
    SR_PAD_DPAD_LEFT,
    SR_PAD_LEFT_STICK,
    SR_PAD_RIGHT_STICK,
};

enum SrInputMouse {
    SR_MOUSE_NONE = 0,
    SR_MOUSE_LEFT,
    SR_MOUSE_RIGHT,
    SR_MOUSE_MIDDLE,
    SR_MOUSE_X1,
    SR_MOUSE_X2,
};

typedef struct SrInputBinding {
    int values[SR_INPUT_MAX_BINDINGS];
    int count;
} SrInputBinding;

typedef struct SrInputSticks {
    int movement_x;
    int movement_y;
    int aim_x;
    int aim_y;
} SrInputSticks;

typedef struct SrInputTwinStickState {
    uint32_t dpad_buttons;
    float aim_x;
    float aim_y;
    int aim_active;
} SrInputTwinStickState;

typedef struct SrInputConfig {
    SrInputBinding keyboard[SR_INPUT_ACTIONS];
    SrInputBinding mouse[SR_INPUT_ACTIONS];
    SrInputBinding gamepad[SR_INPUT_ACTIONS];
    SrInputBinding analog_keyboard[SR_INPUT_ANALOG_DIRECTIONS];
    double deadzone;
    double curve;
    int invert_y;
    int twin_stick_enabled;
    double movement_deadzone;
    double movement_curve;
    int movement_invert_y;
    double aim_deadzone;
    double aim_curve;
    int aim_invert_x;
    int aim_invert_y;
} SrInputConfig;

typedef int (*SrInputDownFn)(void *context, int value);

/* The standard PSP controls, with twin-stick off. */
void sr_input_config_defaults(SrInputConfig *config);
/* What a player without an input.ini gets: twin-stick where the title has it. */
void sr_input_config_first_run_defaults(SrInputConfig *config);
void sr_input_config_apply_twin_stick_defaults(SrInputConfig *config);
void sr_input_config_remove_twin_stick_defaults(SrInputConfig *config);
int sr_input_config_parse(
    SrInputConfig *config, const char *text, char *error, size_t error_size);
uint32_t sr_input_config_buttons(
    const SrInputConfig *config,
    SrInputDownFn key_down, void *key_context,
    SrInputDownFn mouse_down, void *mouse_context,
    SrInputDownFn pad_down, void *pad_context);
void sr_input_config_keyboard_axis(
    const SrInputConfig *config, SrInputDownFn key_down, void *context,
    int *x, int *y);
void sr_input_config_analog(
    const SrInputConfig *config, int raw_x, int raw_y,
    uint8_t *lx, uint8_t *ly);
uint32_t sr_input_config_gamepad_sticks(
    const SrInputConfig *config,
    SrInputTwinStickState *state,
    uint32_t buttons,
    const SrInputSticks *sticks,
    uint8_t *lx,
    uint8_t *ly);

int sr_input_init(void);
uint32_t sr_input_buttons(
    SrInputDownFn key_down, void *key_context,
    SrInputDownFn mouse_down, void *mouse_context,
    SrInputDownFn pad_down, void *pad_context);
void sr_input_keyboard_axis(
    SrInputDownFn key_down, void *context, int *x, int *y);
void sr_input_analog(int raw_x, int raw_y, uint8_t *lx, uint8_t *ly);
uint32_t sr_input_gamepad_sticks(
    uint32_t buttons,
    const SrInputSticks *sticks,
    uint8_t *lx,
    uint8_t *ly);
void sr_input_gamepad_disconnected(void);
int sr_input_twin_stick_enabled(void);
int sr_input_twin_stick_aim(float *x, float *y);
const SrInputConfig *sr_input_config_get(void);
const char *sr_input_action_name(int action);
int sr_input_config_format_gamepad_binding(
    const SrInputConfig *config,
    int action,
    char *text,
    size_t text_size);
int sr_input_config_save(
    const SrInputConfig *config,
    char *error,
    size_t error_size);
int sr_input_config_reload(char *error, size_t error_size);
int sr_input_start_hot_reload(void);
void sr_input_stop_hot_reload(void);
void sr_input_poll_reload(void);
const char *sr_input_config_path(void);

#ifdef __cplusplus
}
#endif

#endif
