#include "kzl_twinstick.h"
#include "recomp.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define TEST_RAM_SIZE 0x01000000u
#define PROFILE_OWNER_GLOBAL 0x08ea04a0u
#define FUNCTION_BUTTONS_OFFSET 0x000003d4u
#define DPAD_MOVEMENT_OFFSET 0x000004b0u
#define SAVE_SIZE 0x00000680u

static uint8_t s_ram[TEST_RAM_SIZE];
uint8_t *g_mem = s_ram;
uint8_t g_scratchpad[SR_SCRATCHPAD_SIZE];
int g_sr_gpu_vram_read_watch;
int g_sr_gpu_vram_write_watch;

static int failures;
static int out_of_range_access;
static int aim_active;
static float aim_x;
static float aim_y;

static const uint8_t s_indices[] = {
    3, 7, 8, 9, 13, 41, 42, 43, 44, 45, 46, 47, 48,
};

static const uint8_t s_injected[] = {
    19, 18, 17, 16, 18, 2, 3, 1, 0, 18, 19, 17, 16,
};

static const uint32_t s_standard[] = {
    3, 2, 1, 0, 3, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu,
    2, 3, 1, 0,
};

static const uint8_t s_standard_md5[16] = {
    0x62, 0xf9, 0x6c, 0x41, 0xc7, 0x15, 0xf3, 0xec,
    0xe6, 0xe0, 0xb2, 0x62, 0xfd, 0x77, 0x28, 0x66,
};
static const uint8_t s_injected_md5[16] = {
    0xac, 0x81, 0x3d, 0xc2, 0xad, 0x5f, 0x2f, 0x3b,
    0xc8, 0x11, 0xcd, 0xe5, 0x03, 0x69, 0x0b, 0xc8,
};
static const uint8_t s_original_md5[16] = {
    0x61, 0xcc, 0x8a, 0x08, 0x0e, 0xa8, 0x4d, 0xcc,
    0x13, 0xab, 0x0b, 0x5f, 0xb3, 0x22, 0x98, 0x8e,
};

void sr_gpu_vram_read(uint32_t address, uint32_t bytes) {
    (void)address;
    (void)bytes;
}

void sr_gpu_vram_dirty(uint32_t address, uint32_t bytes) {
    (void)address;
    (void)bytes;
}

void sr_gpu_vram_prepare_write(uint32_t address, uint32_t bytes) {
    (void)address;
    (void)bytes;
}

void sr_oor(uint32_t address, uint32_t value, int store) {
    (void)address;
    (void)value;
    (void)store;
    out_of_range_access++;
}

int sr_input_twin_stick_aim(float *x, float *y) {
    if (!aim_active) return 0;
    if (x) *x = aim_x;
    if (y) *y = aim_y;
    return 1;
}

static void check_u32(const char *name, uint32_t got, uint32_t expected) {
    if (got != expected) {
        fprintf(
            stderr,
            "FAIL: %s: got 0x%08x, expected 0x%08x\n",
            name,
            got,
            expected);
        failures++;
    }
}

static void check_float(const char *name, float got, float expected) {
    if (fabsf(got - expected) > 0.0001f) {
        fprintf(
            stderr,
            "FAIL: %s: got %.6f, expected %.6f\n",
            name,
            got,
            expected);
        failures++;
    }
}

static void write_float(uint32_t address, float value) {
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    sr_w32(address, bits);
}

static float read_float(uint32_t address) {
    uint32_t bits = sr_r32(address);
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static uint32_t mapping_address(uint32_t profile, int slot) {
    return profile + FUNCTION_BUTTONS_OFFSET +
           (uint32_t)s_indices[slot] * sizeof(uint32_t);
}

static void setup_profile(
    uint32_t owner,
    uint32_t profile,
    uint32_t originals[sizeof(s_indices)]) {
    memset(s_ram, 0, sizeof(s_ram));
    sr_w32(PROFILE_OWNER_GLOBAL, owner);
    sr_w32(owner + 0x0cu, profile);
    sr_w8(owner + 0x14u, 0x5au);
    for (int i = 0; i < (int)sizeof(s_indices); i++) {
        originals[i] = (uint32_t)(i % 10);
        sr_w32(mapping_address(profile, i), originals[i]);
    }
    sr_w8(profile + DPAD_MOVEMENT_OFFSET, 0);
}

static uint32_t read_le32(const uint8_t *data) {
    return (uint32_t)data[0] | (uint32_t)data[1] << 8 |
           (uint32_t)data[2] << 16 | (uint32_t)data[3] << 24;
}

static void write_le32(uint8_t *data, uint32_t value) {
    for (int i = 0; i < 4; i++) data[i] = (uint8_t)(value >> (8 * i));
}

/* A KZL.BIN whose profile is all zero except for the control mappings. The checksums were
 * computed with an independent MD5. */
static void make_save(
    uint8_t save[SAVE_SIZE], const uint32_t mappings[sizeof(s_indices)],
    uint8_t dpad_movement, const uint8_t checksum[16]) {
    memset(save, 0, SAVE_SIZE);
    write_le32(save, 0x50505a4bu);
    write_le32(save + 4, 0x5fu);
    write_le32(save + 8, 0x664u);
    for (int i = 0; i < (int)sizeof(s_indices); i++)
        write_le32(save + 0xcu + mapping_address(0, i), mappings[i]);
    save[0xcu + DPAD_MOVEMENT_OFFSET] = dpad_movement;
    memcpy(save + SAVE_SIZE - 16, checksum, 16);
}

static void check_save(
    const char *name, const uint8_t *got, const uint8_t *expected) {
    if (memcmp(got, expected, SAVE_SIZE) != 0) {
        fprintf(stderr, "FAIL: %s\n", name);
        failures++;
    }
}

static void test_saves(uint32_t owner, uint32_t profile) {
    static uint8_t save[SAVE_SIZE], standard[SAVE_SIZE], original[SAVE_SIZE];
    uint32_t injected[sizeof(s_indices)];
    uint32_t originals[sizeof(s_indices)];
    for (int i = 0; i < (int)sizeof(s_indices); i++) injected[i] = s_injected[i];

    /* No controller any more: the standard table goes back in. */
    make_save(standard, s_standard, 0, s_standard_md5);
    make_save(save, injected, 1, s_injected_md5);
    check_u32("clean a save", (uint32_t)sr_kzl_twinstick_clean_save(save, SAVE_SIZE), 1);
    check_save("cleaned save has the standard controls", save, standard);
    check_u32(
        "clean save is left alone",
        (uint32_t)sr_kzl_twinstick_clean_save(save, SAVE_SIZE), 0);
    check_save("clean save is unchanged", save, standard);

    /* Controller in use: the player's own mappings go back in. */
    setup_profile(owner, profile, originals);
    make_save(original, originals, 0, s_original_md5);
    sr_kzl_twinstick_update(1);
    make_save(save, injected, 1, s_injected_md5);
    check_u32(
        "clean a save in play",
        (uint32_t)sr_kzl_twinstick_clean_save(save, SAVE_SIZE), 1);
    check_save("cleaned save has the player's controls", save, original);
    check_u32(
        "saving leaves the controller profile active",
        sr_r8(profile + DPAD_MOVEMENT_OFFSET), 1);
    sr_kzl_twinstick_reset();

    /* Anything that is not exactly this save is not touched. */
    make_save(save, injected, 1, s_injected_md5);
    save[SAVE_SIZE - 1] ^= 1u;
    memcpy(original, save, SAVE_SIZE);
    check_u32(
        "unknown checksum",
        (uint32_t)sr_kzl_twinstick_clean_save(save, SAVE_SIZE), 0);
    check_save("unknown checksum is unchanged", save, original);
    make_save(save, injected, 1, s_injected_md5);
    check_u32(
        "other size",
        (uint32_t)sr_kzl_twinstick_clean_save(save, SAVE_SIZE - 16u), 0);
    check_u32(
        "short data", (uint32_t)sr_kzl_twinstick_clean_save(save, 4u), 0);
    write_le32(save, 0x53505a4bu);
    check_u32(
        "other content",
        (uint32_t)sr_kzl_twinstick_clean_save(save, SAVE_SIZE), 0);
    check_u32("rejected save is unchanged", read_le32(save), 0x53505a4bu);

    /* A profile loaded from a save that already has the controller profile in it. */
    for (int active = 0; active < 2; active++) {
        setup_profile(owner, profile, originals);
        for (int i = 0; i < (int)sizeof(s_indices); i++)
            sr_w32(mapping_address(profile, i), s_injected[i]);
        sr_w8(profile + DPAD_MOVEMENT_OFFSET, 1);
        sr_kzl_twinstick_update(active);
        if (active) {
            check_u32(
                "controller profile applied over a loaded one",
                sr_r8(profile + DPAD_MOVEMENT_OFFSET), 1);
            sr_kzl_twinstick_update(0);
        }
        for (int i = 0; i < (int)sizeof(s_indices); i++)
            check_u32(
                "repaired mapping",
                sr_r32(mapping_address(profile, i)), s_standard[i]);
        check_u32(
            "repaired D-pad movement",
            sr_r8(profile + DPAD_MOVEMENT_OFFSET), 0);
    }

    /* A profile that only partly matches is the player's own. */
    setup_profile(owner, profile, originals);
    sr_w8(profile + DPAD_MOVEMENT_OFFSET, 1);
    sr_kzl_twinstick_update(0);
    for (int i = 0; i < (int)sizeof(s_indices); i++)
        check_u32(
            "own mapping kept",
            sr_r32(mapping_address(profile, i)), originals[i]);
    check_u32(
        "own D-pad movement kept", sr_r8(profile + DPAD_MOVEMENT_OFFSET), 1);
}

int main(void) {
    const uint32_t owner = 0x08810000u;
    const uint32_t profile = 0x08820000u;
    const uint32_t controller = 0x08830000u;
    uint32_t originals[sizeof(s_indices)];
    CpuState state;

    setup_profile(owner, profile, originals);
    sr_kzl_twinstick_update(1);
    for (int i = 0; i < (int)sizeof(s_indices); i++)
        check_u32("injected mapping", sr_r32(mapping_address(profile, i)), s_injected[i]);
    check_u32(
        "enabled D-pad movement",
        sr_r8(profile + DPAD_MOVEMENT_OFFSET),
        1);
    check_u32("profile not marked dirty", sr_r8(owner + 0x14u), 0x5a);

    memset(&state, 0, sizeof(state));
    state.r[17] = controller;
    write_float(controller + 0xc0u, 1.0f);
    write_float(controller + 0xc4u, 0.0f);
    write_float(controller + 0xd0u, 0.0f);
    write_float(controller + 0xd4u, 1.0f);
    write_float(controller + 0xe0u, 0.0f);
    write_float(controller + 0xe4u, 0.0f);
    aim_active = 1;
    aim_x = 1.0f;
    aim_y = 0.0f;
    sr_kzl_twinstick_apply_aim(&state);
    check_float(
        "right-stick facing x",
        read_float(controller + 0x114u),
        1.0f);
    check_float(
        "right-stick facing y",
        read_float(controller + 0x118u),
        0.0f);
    aim_x = 0.0f;
    aim_y = -1.0f;
    sr_kzl_twinstick_apply_aim(&state);
    check_float(
        "up-stick facing x",
        read_float(controller + 0x114u),
        0.0f);
    check_float(
        "up-stick facing y",
        read_float(controller + 0x118u),
        -1.0f);
    write_float(controller + 0x114u, 0.25f);
    aim_active = 0;
    sr_kzl_twinstick_apply_aim(&state);
    check_float(
        "centered aim preserves original facing",
        read_float(controller + 0x114u),
        0.25f);

    sr_w32(mapping_address(profile, 0), 7);
    sr_kzl_twinstick_update(1);
    check_u32(
        "reapplied changed mapping",
        sr_r32(mapping_address(profile, 0)),
        s_injected[0]);
    sr_kzl_twinstick_update(0);
    originals[0] = 7;
    for (int i = 0; i < (int)sizeof(s_indices); i++)
        check_u32("restored mapping", sr_r32(mapping_address(profile, i)), originals[i]);
    check_u32(
        "restored D-pad movement",
        sr_r8(profile + DPAD_MOVEMENT_OFFSET),
        0);

    sr_w32(PROFILE_OWNER_GLOBAL, 0);
    sr_kzl_twinstick_update(1);
    sr_w32(PROFILE_OWNER_GLOBAL, owner);
    sr_kzl_twinstick_update(1);
    check_u32(
        "late profile activation",
        sr_r8(profile + DPAD_MOVEMENT_OFFSET),
        1);
    sr_kzl_twinstick_reset();
    check_u32(
        "reset restores profile",
        sr_r8(profile + DPAD_MOVEMENT_OFFSET),
        0);

    test_saves(owner, profile);
    check_u32("no out-of-range access", (uint32_t)out_of_range_access, 0);

    if (failures) {
        fprintf(stderr, "KZL twin-stick tests: %d failure(s)\n", failures);
        return 1;
    }
    printf("KZL twin-stick tests passed\n");
    return 0;
}
