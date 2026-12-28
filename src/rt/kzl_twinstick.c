#include "kzl_twinstick.h"
#include "input_config.h"
#include "recomp.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define KZL_PROFILE_OWNER_GLOBAL 0x08ea04a0u
#define KZL_PROFILE_DATA_OFFSET 0x0000000cu
#define KZL_PROFILE_DIRTY_OFFSET 0x00000014u
#define KZL_FUNCTION_BUTTONS_OFFSET 0x000003d4u
#define KZL_DPAD_MOVEMENT_OFFSET 0x000004b0u
#define KZL_SOLDIER_AIM_BASIS_OFFSET 0x000000c0u
#define KZL_SOLDIER_FACING_OFFSET 0x00000114u

static const uint8_t s_function_indices[] = {
    3, 7, 8, 9, 13, 41, 42, 43, 44, 45, 46, 47, 48,
};

static const uint8_t s_twin_stick_mappings[] = {
    19, 18, 17, 16, 18, 2, 3, 1, 0, 18, 19, 17, 16,
};

/* The game's own table for the same functions (0x08837a44). No options page changes it. */
static const uint32_t s_standard_mappings[] = {
    3, 2, 1, 0, 3, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, 2, 3, 1, 0,
};

/* KZL.BIN before encryption: "KZPP", version, body size, the profile, MD5 of the profile. */
#define KZL_SAVE_MAGIC 0x50505a4bu
#define KZL_SAVE_BODY_SIZE 0x00000664u
#define KZL_SAVE_BODY_OFFSET 0x0000000cu
#define KZL_SAVE_SIZE (KZL_SAVE_BODY_OFFSET + KZL_SAVE_BODY_SIZE + 16u)

typedef struct KzlTwinStickSnapshot {
    uint32_t owner;
    uint32_t profile;
    uint32_t mappings[sizeof(s_function_indices)];
    uint8_t dpad_movement;
    int captured;
} KzlTwinStickSnapshot;

static KzlTwinStickSnapshot s_snapshot;
static uint32_t s_rejected_profile;
static uint32_t s_rejected_pointer;
static int s_aim_hook_logged;

static int valid_span(uint32_t address, uint32_t size) {
    if (!g_mem || !size || address > UINT32_MAX - (size - 1u)) return 0;
    return sr_inrange(address) && sr_inrange(address + size - 1u);
}

static int valid_object_pointer(uint32_t address, uint32_t size) {
    return address && !(address & 3u) && valid_span(address, size);
}

static float read_float(uint32_t address) {
    uint32_t bits = sr_r32(address);
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static void write_float(uint32_t address, float value) {
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    sr_w32(address, bits);
}

static int normalize_2d(float *x, float *y) {
    float magnitude_squared = *x * *x + *y * *y;
    if (!isfinite(magnitude_squared) || magnitude_squared <= 1e-12f)
        return 0;
    float inverse_magnitude = 1.0f / sqrtf(magnitude_squared);
    *x *= inverse_magnitude;
    *y *= inverse_magnitude;
    return isfinite(*x) && isfinite(*y);
}

static void report_bad_pointer(uint32_t owner, uint32_t profile) {
    uint32_t pointer = profile ? profile : owner;
    if (pointer == s_rejected_pointer) return;
    fprintf(
        stderr,
        "twin-stick: refusing invalid player profile pointer 0x%08x\n",
        pointer);
    s_rejected_pointer = pointer;
}

static int resolve_profile(uint32_t *owner, uint32_t *profile, int report) {
    uint32_t current_owner;
    uint32_t current_profile;
    if (!valid_span(KZL_PROFILE_OWNER_GLOBAL, sizeof(uint32_t))) return 0;
    current_owner = sr_r32(KZL_PROFILE_OWNER_GLOBAL);
    if (!current_owner) return 0;
    if (!valid_object_pointer(
            current_owner, KZL_PROFILE_DIRTY_OFFSET + sizeof(uint8_t))) {
        if (report) report_bad_pointer(current_owner, 0);
        return 0;
    }
    current_profile = sr_r32(current_owner + KZL_PROFILE_DATA_OFFSET);
    if (!valid_object_pointer(
            current_profile,
            KZL_DPAD_MOVEMENT_OFFSET + sizeof(uint8_t))) {
        if (report) report_bad_pointer(current_owner, current_profile);
        return 0;
    }
    if (report) s_rejected_pointer = 0;
    *owner = current_owner;
    *profile = current_profile;
    return 1;
}

static int valid_mapping(uint32_t value) {
    return value == UINT32_MAX || value <= 19u;
}

static uint32_t mapping_address(uint32_t profile, int slot) {
    return profile + KZL_FUNCTION_BUTTONS_OFFSET +
           (uint32_t)s_function_indices[slot] * sizeof(uint32_t);
}

static int read_profile_state(
    uint32_t profile,
    uint32_t mappings[sizeof(s_function_indices)],
    uint8_t *dpad_movement) {
    for (int i = 0; i < (int)sizeof(s_function_indices); i++) {
        mappings[i] = sr_r32(mapping_address(profile, i));
        if (!valid_mapping(mappings[i])) {
            if (s_rejected_profile != profile) {
                fprintf(
                    stderr,
                    "twin-stick: refusing unexpected mapping %u at profile "
                    "0x%08x\n",
                    mappings[i],
                    profile);
                s_rejected_profile = profile;
            }
            return 0;
        }
    }
    *dpad_movement = sr_r8(profile + KZL_DPAD_MOVEMENT_OFFSET);
    if (*dpad_movement > 1u) {
        if (s_rejected_profile != profile) {
            fprintf(
                stderr,
                "twin-stick: refusing unexpected D-pad mode %u at profile "
                "0x%08x\n",
                *dpad_movement,
                profile);
            s_rejected_profile = profile;
        }
        return 0;
    }
    s_rejected_profile = 0;
    return 1;
}

static void write_twin_stick_profile(
    uint32_t profile,
    const uint32_t mappings[sizeof(s_function_indices)],
    uint8_t dpad_movement) {
    for (int i = 0; i < (int)sizeof(s_function_indices); i++) {
        if (mappings[i] != s_twin_stick_mappings[i]) {
            sr_w32(
                mapping_address(profile, i),
                s_twin_stick_mappings[i]);
        }
    }
    if (dpad_movement != 1u)
        sr_w8(profile + KZL_DPAD_MOVEMENT_OFFSET, 1);
}

static void restore_snapshot(void) {
    if (!s_snapshot.captured) return;
    if (valid_object_pointer(
            s_snapshot.owner,
            KZL_PROFILE_DIRTY_OFFSET + sizeof(uint8_t)) &&
        sr_r32(s_snapshot.owner + KZL_PROFILE_DATA_OFFSET) ==
            s_snapshot.profile) {
        for (int i = 0; i < (int)sizeof(s_function_indices); i++) {
            uint32_t address = mapping_address(s_snapshot.profile, i);
            if (sr_r32(address) == s_twin_stick_mappings[i])
                sr_w32(address, s_snapshot.mappings[i]);
        }
        if (sr_r8(s_snapshot.profile + KZL_DPAD_MOVEMENT_OFFSET) == 1u) {
            sr_w8(
                s_snapshot.profile + KZL_DPAD_MOVEMENT_OFFSET,
                s_snapshot.dpad_movement);
        }
    }
    memset(&s_snapshot, 0, sizeof(s_snapshot));
}

/* The game packs its whole profile into the save, so one written while the temporary profile
 * was in place has it as the player's own, and the standard controls no longer move the player.
 * Only the full set counts: the game never writes it itself. */
static void repair_saved_overlay(void) {
    uint32_t owner;
    uint32_t profile;
    if (!resolve_profile(&owner, &profile, 0) ||
        sr_r8(profile + KZL_DPAD_MOVEMENT_OFFSET) != 1u) {
        return;
    }
    for (int i = 0; i < (int)sizeof(s_function_indices); i++)
        if (sr_r32(mapping_address(profile, i)) != s_twin_stick_mappings[i])
            return;
    for (int i = 0; i < (int)sizeof(s_function_indices); i++)
        sr_w32(mapping_address(profile, i), s_standard_mappings[i]);
    sr_w8(profile + KZL_DPAD_MOVEMENT_OFFSET, 0);
    fprintf(
        stderr,
        "twin-stick: restored the standard controls in profile 0x%08x\n",
        profile);
}

void sr_kzl_twinstick_update(int active) {
    uint32_t owner;
    uint32_t profile;
    uint32_t mappings[sizeof(s_function_indices)];
    uint8_t dpad_movement;

    if (!active) {
        restore_snapshot();
        repair_saved_overlay();
        return;
    }
    if (!resolve_profile(&owner, &profile, 1)) {
        restore_snapshot();
        return;
    }
    if (s_snapshot.captured && s_snapshot.profile != profile)
        restore_snapshot();
    if (!s_snapshot.captured) repair_saved_overlay();
    if (!read_profile_state(profile, mappings, &dpad_movement)) return;

    if (!s_snapshot.captured) {
        s_snapshot.owner = owner;
        s_snapshot.profile = profile;
        memcpy(s_snapshot.mappings, mappings, sizeof(mappings));
        s_snapshot.dpad_movement = dpad_movement;
        s_snapshot.captured = 1;
        fprintf(
            stderr,
            "twin-stick: applied temporary controller profile at 0x%08x\n",
            profile);
    } else {
        for (int i = 0; i < (int)sizeof(s_function_indices); i++) {
            if (mappings[i] != s_twin_stick_mappings[i])
                s_snapshot.mappings[i] = mappings[i];
        }
        if (dpad_movement != 1u)
            s_snapshot.dpad_movement = dpad_movement;
    }
    write_twin_stick_profile(
        profile, mappings, dpad_movement);
}

void sr_kzl_twinstick_apply_aim(CpuState *s) {
    float aim_x;
    float aim_y;
    float right_x;
    float right_y;
    float forward_x;
    float forward_y;
    float facing_x;
    float facing_y;
    uint32_t controller;

    if (!s_snapshot.captured || !sr_input_twin_stick_aim(&aim_x, &aim_y))
        return;
    controller = s->r[17];
    if (!valid_object_pointer(
            controller, KZL_SOLDIER_FACING_OFFSET + 3u * sizeof(float))) {
        return;
    }

    right_x = read_float(controller + KZL_SOLDIER_AIM_BASIS_OFFSET);
    right_y = read_float(controller + KZL_SOLDIER_AIM_BASIS_OFFSET + 4u);
    forward_x =
        read_float(controller + KZL_SOLDIER_AIM_BASIS_OFFSET + 0x10u) +
        read_float(controller + KZL_SOLDIER_AIM_BASIS_OFFSET + 0x20u);
    forward_y =
        read_float(controller + KZL_SOLDIER_AIM_BASIS_OFFSET + 0x14u) +
        read_float(controller + KZL_SOLDIER_AIM_BASIS_OFFSET + 0x24u);
    if (!normalize_2d(&right_x, &right_y) ||
        !normalize_2d(&forward_x, &forward_y)) {
        return;
    }

    facing_x = aim_x * right_x + aim_y * forward_x;
    facing_y = aim_x * right_y + aim_y * forward_y;
    if (!normalize_2d(&facing_x, &facing_y)) return;
    write_float(controller + KZL_SOLDIER_FACING_OFFSET, facing_x);
    write_float(controller + KZL_SOLDIER_FACING_OFFSET + 4u, facing_y);
    write_float(controller + KZL_SOLDIER_FACING_OFFSET + 8u, 0.0f);
    if (!s_aim_hook_logged) {
        fprintf(stderr, "twin-stick: native on-foot aim vector active\n");
        s_aim_hook_logged = 1;
    }
}

void sr_kzl_twinstick_reset(void) {
    restore_snapshot();
    s_rejected_profile = 0;
    s_rejected_pointer = 0;
    s_aim_hook_logged = 0;
}

static uint32_t read_u32(const uint8_t *data) {
    return (uint32_t)data[0] | (uint32_t)data[1] << 8 |
           (uint32_t)data[2] << 16 | (uint32_t)data[3] << 24;
}

static void write_u32(uint8_t *data, uint32_t value) {
    for (int i = 0; i < 4; i++) data[i] = (uint8_t)(value >> (8 * i));
}

static void md5_block(uint32_t state[4], const uint8_t *block) {
    static const uint8_t shifts[4][4] = {
        {7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21},
    };
    static const uint32_t constants[64] = {
        0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu, 0xf57c0fafu, 0x4787c62au,
        0xa8304613u, 0xfd469501u, 0x698098d8u, 0x8b44f7afu, 0xffff5bb1u, 0x895cd7beu,
        0x6b901122u, 0xfd987193u, 0xa679438eu, 0x49b40821u, 0xf61e2562u, 0xc040b340u,
        0x265e5a51u, 0xe9b6c7aau, 0xd62f105du, 0x02441453u, 0xd8a1e681u, 0xe7d3fbc8u,
        0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu, 0xa9e3e905u, 0xfcefa3f8u,
        0x676f02d9u, 0x8d2a4c8au, 0xfffa3942u, 0x8771f681u, 0x6d9d6122u, 0xfde5380cu,
        0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u, 0x289b7ec6u, 0xeaa127fau,
        0xd4ef3085u, 0x04881d05u, 0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u,
        0xf4292244u, 0x432aff97u, 0xab9423a7u, 0xfc93a039u, 0x655b59c3u, 0x8f0ccc92u,
        0xffeff47du, 0x85845dd1u, 0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u,
        0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu, 0xeb86d391u,
    };
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    for (int i = 0; i < 64; i++) {
        uint32_t f, next;
        int word, shift = shifts[i / 16][i % 4];
        if (i < 16) {
            f = (b & c) | (~b & d);
            word = i;
        } else if (i < 32) {
            f = (d & b) | (~d & c);
            word = (5 * i + 1) % 16;
        } else if (i < 48) {
            f = b ^ c ^ d;
            word = (3 * i + 5) % 16;
        } else {
            f = c ^ (b | ~d);
            word = (7 * i) % 16;
        }
        f += a + constants[i] + read_u32(block + 4 * word);
        next = b + (f << shift | f >> (32 - shift));
        a = d;
        d = c;
        c = b;
        b = next;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
}

static void md5(const uint8_t *data, uint32_t size, uint8_t digest[16]) {
    uint32_t state[4] = {
        0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u,
    };
    uint8_t tail[128] = {0};
    uint32_t rest = size % 64u;
    uint32_t tail_size = rest < 56u ? 64u : 128u;
    for (uint32_t i = 0; i + 64u <= size; i += 64u) md5_block(state, data + i);
    memcpy(tail, data + size - rest, rest);
    tail[rest] = 0x80;
    write_u32(tail + tail_size - 8, size << 3);
    write_u32(tail + tail_size - 4, size >> 29);
    for (uint32_t i = 0; i < tail_size; i += 64u) md5_block(state, tail + i);
    for (int i = 0; i < 4; i++) write_u32(digest + 4 * i, state[i]);
}

int sr_kzl_twinstick_clean_save(uint8_t *data, uint32_t size) {
    uint8_t *body = data + KZL_SAVE_BODY_OFFSET;
    uint8_t digest[16];
    if (size != KZL_SAVE_SIZE || read_u32(data) != KZL_SAVE_MAGIC ||
        read_u32(data + 8) != KZL_SAVE_BODY_SIZE ||
        body[KZL_DPAD_MOVEMENT_OFFSET] != 1u) {
        return 0;
    }
    for (int i = 0; i < (int)sizeof(s_function_indices); i++)
        if (read_u32(body + mapping_address(0, i)) != s_twin_stick_mappings[i])
            return 0;
    /* Leave a save alone unless its checksum shows the layout is the expected one. */
    md5(body, KZL_SAVE_BODY_SIZE, digest);
    if (memcmp(digest, body + KZL_SAVE_BODY_SIZE, sizeof(digest)) != 0)
        return 0;
    for (int i = 0; i < (int)sizeof(s_function_indices); i++) {
        write_u32(
            body + mapping_address(0, i),
            s_snapshot.captured ? s_snapshot.mappings[i]
                                : s_standard_mappings[i]);
    }
    body[KZL_DPAD_MOVEMENT_OFFSET] =
        s_snapshot.captured ? s_snapshot.dpad_movement : 0;
    md5(body, KZL_SAVE_BODY_SIZE, body + KZL_SAVE_BODY_SIZE);
    return 1;
}
