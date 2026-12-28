#include "graphics_config.h"
#include "test_platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void check_true(const char *name, int value) {
    if (!value) {
        fprintf(stderr, "FAIL: %s\n", name);
        failures++;
    }
}

static void check_u32(const char *name, uint32_t got, uint32_t expected) {
    if (got != expected) {
        fprintf(
            stderr, "FAIL: %s: got %u, expected %u\n",
            name, got, expected);
        failures++;
    }
}

static void check_auto(
    const char *name, const char *device_name,
    uint32_t width, uint32_t height, uint32_t max_image,
    int hardware, int smaa, uint32_t expected_scale,
    int expected_aa, int expected_profile) {
    SrGraphicsAutoCaps caps = {
        device_name, width, height, max_image, hardware, smaa
    };
    SrGraphicsAutoSelection selection;
    if (!sr_graphics_auto_select(&caps, &selection)) {
        check_true(name, 0);
        return;
    }
    char field[128];
    snprintf(field, sizeof(field), "%s scale", name);
    check_u32(field, selection.internal_resolution, expected_scale);
    snprintf(field, sizeof(field), "%s texture scale", name);
    check_u32(field, selection.texture_scale, 1);
    snprintf(field, sizeof(field), "%s anti-aliasing", name);
    check_u32(field, (uint32_t)selection.anti_aliasing, (uint32_t)expected_aa);
    snprintf(field, sizeof(field), "%s profile", name);
    check_u32(field, (uint32_t)selection.profile, (uint32_t)expected_profile);
}

static void test_auto_quality(void) {
    check_auto(
        "M1 safe", "Apple M1", 1920, 1088, 16384, 1, 1,
        2, SR_GRAPHICS_ANTI_ALIASING_OFF,
        SR_GRAPHICS_AUTO_PROFILE_SAFE);
    check_auto(
        "M1 Max balanced", "Apple M1 Max", 1920, 1088, 16384, 1, 1,
        3, SR_GRAPHICS_ANTI_ALIASING_OFF,
        SR_GRAPHICS_AUTO_PROFILE_BALANCED);
    check_auto(
        "M3 balanced", "Apple M3", 1920, 1088, 16384, 1, 1,
        3, SR_GRAPHICS_ANTI_ALIASING_OFF,
        SR_GRAPHICS_AUTO_PROFILE_BALANCED);
    check_auto(
        "M4 Max high", "Apple M4 Max", 1920, 1088, 16384, 1, 1,
        4, SR_GRAPHICS_ANTI_ALIASING_OFF,
        SR_GRAPHICS_AUTO_PROFILE_HIGH);
    check_auto(
        "M5 measured SMAA", "Apple M5", 1920, 1088, 16384, 1, 1,
        4, SR_GRAPHICS_ANTI_ALIASING_SMAA,
        SR_GRAPHICS_AUTO_PROFILE_HIGH);
    check_auto(
        "M5 no SMAA capability", "Apple M5", 1920, 1088, 16384, 1, 0,
        4, SR_GRAPHICS_ANTI_ALIASING_OFF,
        SR_GRAPHICS_AUTO_PROFILE_HIGH);
    check_auto(
        "unknown future safe", "Apple M6", 1920, 1088, 16384, 1, 1,
        2, SR_GRAPHICS_ANTI_ALIASING_OFF,
        SR_GRAPHICS_AUTO_PROFILE_SAFE);
    check_auto(
        "display limited", "Apple M5", 960, 544, 16384, 1, 1,
        2, SR_GRAPHICS_ANTI_ALIASING_SMAA,
        SR_GRAPHICS_AUTO_PROFILE_SAFE);
    check_auto(
        "image limited", "Apple M5", 1920, 1088, 1024, 1, 1,
        2, SR_GRAPHICS_ANTI_ALIASING_SMAA,
        SR_GRAPHICS_AUTO_PROFILE_SAFE);
    check_auto(
        "software reference", "Apple M5", 1920, 1088, 16384, 0, 1,
        1, SR_GRAPHICS_ANTI_ALIASING_OFF,
        SR_GRAPHICS_AUTO_PROFILE_REFERENCE);
}

static int write_text(const char *path, const char *text) {
    FILE *file = fopen(path, "wb");
    size_t length = strlen(text);
    int ok;
    if (!file) return 0;
    ok = fwrite(text, 1, length, file) == length;
    return fclose(file) == 0 && ok;
}

static int file_equals(const char *path, const char *expected) {
    char text[1024];
    FILE *file = fopen(path, "rb");
    size_t length;
    if (!file) return 0;
    length = fread(text, 1, sizeof(text) - 1, file);
    fclose(file);
    text[length] = 0;
    return strcmp(text, expected) == 0;
}

/* sr_graphics_config_init() succeeds once per process, so main() runs this in a second one. */
static int test_invalid_startup_config(void) {
    static const char invalid[] =
        "internal_resolution = 6\nanti_aliasing = msaa\n";
    char directory[SR_TEST_PATH_MAX];
    char path[SR_TEST_PATH_MAX + 16];
    char error[256];
    SrGraphicsConfig defaults;
    const SrGraphicsConfig *active;

    check_true(
        "invalid config directory path",
        sr_test_temp_path(
            directory, sizeof(directory), "kzl-graphics-invalid", ""));
    check_true("create invalid config directory", sr_test_mkdir(directory));
    snprintf(path, sizeof(path), "%s/graphics.ini", directory);
    check_true("write invalid config", write_text(path, invalid));

    check_true(
        "set explicit invalid config",
        sr_test_set_env("SR_GRAPHICS_CONFIG", path));
    check_true(
        "explicit invalid config stops startup", !sr_graphics_config_init());
    check_true(
        "clear explicit invalid config",
        sr_test_set_env("SR_GRAPHICS_CONFIG", NULL));

    check_true(
        "set invalid settings directory",
        sr_test_set_env("SR_SETTINGS_DIR", directory));
    check_true(
        "invalid config does not stop startup", sr_graphics_config_init());
    check_true(
        "invalid config is not a first run", !sr_graphics_config_first_run());
    sr_graphics_config_defaults(&defaults);
    active = sr_graphics_config_get();
    check_true("invalid config leaves settings active", active != NULL);
    if (active) {
        check_u32(
            "invalid config is not partly applied",
            active->internal_resolution, defaults.internal_resolution);
        check_u32(
            "invalid config uses default renderer",
            (uint32_t)active->renderer, (uint32_t)defaults.renderer);
    }
    check_true("invalid config is not overwritten", file_equals(path, invalid));
    check_true(
        "settings can replace an invalid config",
        sr_graphics_config_save(&defaults, error, sizeof(error)) &&
            !file_equals(path, invalid));
    check_true("remove invalid config", remove(path) == 0);
    check_true("remove invalid config directory", sr_test_rmdir(directory));
    return failures ? 1 : 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--invalid-startup") == 0)
        return test_invalid_startup_config();

    SrGraphicsConfig config;
    char error[256];
    char config_path[SR_TEST_PATH_MAX];

    sr_graphics_config_defaults(&config);
    check_u32(
        "default renderer", (uint32_t)config.renderer,
#ifdef _WIN32
        SR_GRAPHICS_RENDERER_D3D12);
#else
        SR_GRAPHICS_RENDERER_VULKAN);
#endif
    check_u32(
        "default quality", (uint32_t)config.quality_mode,
#ifdef __APPLE__
        SR_GRAPHICS_QUALITY_AUTO);
#else
        SR_GRAPHICS_QUALITY_MANUAL);
#endif
#ifdef __APPLE__
    check_u32("default internal resolution", config.internal_resolution, 1);
#else
    check_u32("default internal resolution", config.internal_resolution, 2);
#endif
    check_u32("default texture scale", config.texture_scale, 1);
    check_u32("default D3D12 full-rate", config.d3d12_full_rate, 0);
    check_u32(
        "default anti-aliasing", (uint32_t)config.anti_aliasing,
        SR_GRAPHICS_ANTI_ALIASING_OFF);
    check_u32("default startup skip", config.skip_startup, 0);

    check_true(
        "parse graphics config",
        sr_graphics_config_parse(
            &config,
            "quality = auto\n"
            "renderer = software\n"
            "internal_resolution = 8\n"
            "texture_scale = 4\n"
            "d3d12_full_rate = 1\n"
            "anti_aliasing = smaa\n"
            "skip_startup = on\n",
            error, sizeof(error)));
    check_u32(
        "parsed quality", (uint32_t)config.quality_mode,
        SR_GRAPHICS_QUALITY_AUTO);
    check_u32(
        "parsed renderer", (uint32_t)config.renderer,
        SR_GRAPHICS_RENDERER_SOFTWARE);
    check_u32("parsed internal resolution", config.internal_resolution, 8);
    check_u32("parsed texture scale", config.texture_scale, 4);
    check_u32("parsed D3D12 full-rate", config.d3d12_full_rate, 1);
    check_u32(
        "parsed anti-aliasing", (uint32_t)config.anti_aliasing,
        SR_GRAPHICS_ANTI_ALIASING_SMAA);
    check_u32("parsed startup skip", config.skip_startup, 1);

    sr_graphics_config_defaults(&config);
    check_true(
        "parse v1 graphics config",
        sr_graphics_config_parse(
            &config,
            "renderer = vk\n"
            "internal_resolution = 3\n",
            error, sizeof(error)));
    check_u32("v1 texture scale default", config.texture_scale, 1);
    check_u32(
        "v1 quality migrates to manual",
        (uint32_t)config.quality_mode,
        SR_GRAPHICS_QUALITY_MANUAL);
    check_u32("v1 D3D12 full-rate default", config.d3d12_full_rate, 0);
    check_u32(
        "v1 anti-aliasing default", (uint32_t)config.anti_aliasing,
        SR_GRAPHICS_ANTI_ALIASING_OFF);
    check_u32("v1 startup skip default", config.skip_startup, 0);

    sr_graphics_config_defaults(&config);
    check_true(
        "reject invalid quality",
        !sr_graphics_config_parse(
            &config, "quality=adaptive\n",
            error, sizeof(error)));
    sr_graphics_config_defaults(&config);
    check_true(
        "reject duplicate renderer",
        !sr_graphics_config_parse(
            &config,
            "renderer=d3d12\nrenderer=sw\n",
            error, sizeof(error)));
    check_true(
        "duplicate diagnostic",
        strstr(error, "duplicate setting") != NULL);
    sr_graphics_config_defaults(&config);
    check_true(
        "reject invalid scale",
        !sr_graphics_config_parse(
            &config, "internal_resolution=9\n",
            error, sizeof(error)));
    sr_graphics_config_defaults(&config);
    check_true(
        "reject invalid texture scale",
        !sr_graphics_config_parse(
            &config, "texture_scale=6\n",
            error, sizeof(error)));
    sr_graphics_config_defaults(&config);
    check_true(
        "reject invalid D3D12 full-rate",
        !sr_graphics_config_parse(
            &config, "d3d12_full_rate=2\n",
            error, sizeof(error)));
    sr_graphics_config_defaults(&config);
    check_true(
        "reject invalid anti-aliasing",
        !sr_graphics_config_parse(
            &config, "anti_aliasing=msaa\n",
            error, sizeof(error)));
    sr_graphics_config_defaults(&config);
    check_true(
        "reject invalid startup skip",
        !sr_graphics_config_parse(
            &config, "skip_startup=sometimes\n",
            error, sizeof(error)));
    sr_graphics_config_defaults(&config);
    check_true(
        "reject unknown setting",
        !sr_graphics_config_parse(
            &config, "anisotropic_filtering=16\n",
            error, sizeof(error)));

    sr_graphics_config_defaults(&config);
    check_true(
        "accept empty values",
        sr_graphics_config_parse(
            &config,
            "renderer =\n"
            "quality =\r\n"
            "internal_resolution = \n"
            "texture_scale = 3\n"
            "d3d12_full_rate=\n"
            "anti_aliasing =\n"
            "skip_startup =\n",
            error, sizeof(error)));
    {
        SrGraphicsConfig defaults;
        sr_graphics_config_defaults(&defaults);
        check_u32(
            "empty renderer keeps default",
            (uint32_t)config.renderer, (uint32_t)defaults.renderer);
        check_u32(
            "empty resolution keeps default",
            config.internal_resolution, defaults.internal_resolution);
        check_u32(
            "empty startup skip keeps default",
            config.skip_startup, defaults.skip_startup);
    }
    check_u32(
        "empty quality is the same as none",
        (uint32_t)config.quality_mode, SR_GRAPHICS_QUALITY_MANUAL);
    check_u32("value beside empty ones applies", config.texture_scale, 3);
    sr_graphics_config_defaults(&config);
    check_true(
        "reject empty name",
        !sr_graphics_config_parse(&config, "= 2\n", error, sizeof(error)));
    check_true("empty name diagnostic", strstr(error, "empty name") != NULL);
    sr_graphics_config_defaults(&config);
    check_true(
        "accept UTF-8 byte order mark",
        sr_graphics_config_parse(
            &config,
            "\xef\xbb\xbfinternal_resolution = 4\n",
            error, sizeof(error)));
    check_u32(
        "setting after byte order mark", config.internal_resolution, 4);

    check_u32(
        "invalid startup config",
        (uint32_t)sr_test_run_self(argv[0], "--invalid-startup"), 0);

    check_true(
        "temporary config path",
        sr_test_temp_path(
            config_path, sizeof(config_path), "kzl-graphics", ".ini"));
    remove(config_path);
    check_true(
        "set graphics config path",
        sr_test_set_env("SR_GRAPHICS_CONFIG", config_path));
    check_true("initialize missing graphics config", sr_graphics_config_init());
    check_true("first run detected", sr_graphics_config_first_run());
    check_true(
        "graphics config path",
        strcmp(sr_graphics_config_path(), config_path) == 0);

    config = *sr_graphics_config_get();
    config.renderer = SR_GRAPHICS_RENDERER_SOFTWARE;
    config.quality_mode = SR_GRAPHICS_QUALITY_MANUAL;
    config.internal_resolution = 6;
    config.texture_scale = 3;
    config.d3d12_full_rate = 1;
    config.anti_aliasing = SR_GRAPHICS_ANTI_ALIASING_SMAA;
    config.skip_startup = 1;
    check_true(
        "save graphics config",
        sr_graphics_config_save(&config, error, sizeof(error)));
    check_true("first run cleared", !sr_graphics_config_first_run());
    check_u32(
        "saved quality",
        (uint32_t)sr_graphics_config_get()->quality_mode,
        SR_GRAPHICS_QUALITY_MANUAL);
    check_u32(
        "saved renderer",
        (uint32_t)sr_graphics_config_get()->renderer,
        SR_GRAPHICS_RENDERER_SOFTWARE);
    check_u32(
        "saved internal resolution",
        sr_graphics_config_get()->internal_resolution, 6);
    check_u32(
        "saved texture scale",
        sr_graphics_config_get()->texture_scale, 3);
    check_u32(
        "saved D3D12 full-rate",
        sr_graphics_config_get()->d3d12_full_rate, 1);
    check_u32(
        "saved anti-aliasing",
        (uint32_t)sr_graphics_config_get()->anti_aliasing,
        SR_GRAPHICS_ANTI_ALIASING_SMAA);
    check_u32(
        "saved startup skip",
        sr_graphics_config_get()->skip_startup, 1);
    {
        FILE *file = fopen(config_path, "rb");
        char text[256] = {0};
        check_true("open saved graphics config", file != NULL);
        if (file) {
            size_t length = fread(text, 1, sizeof(text) - 1u, file);
            text[length] = 0;
            check_true("close graphics config", fclose(file) == 0);
            check_true(
                "saved quality text",
                strstr(text, "quality = manual") != NULL);
            check_true(
                "saved renderer text",
                strstr(text, "renderer = sw") != NULL);
            check_true(
                "saved scale text",
                strstr(text, "internal_resolution = 6") != NULL);
            check_true(
                "saved texture scale text",
                strstr(text, "texture_scale = 3") != NULL);
            check_true(
                "saved D3D12 full-rate text",
                strstr(text, "d3d12_full_rate = 1") != NULL);
            check_true(
                "saved anti-aliasing text",
                strstr(text, "anti_aliasing = smaa") != NULL);
            check_true(
                "saved startup skip text",
                strstr(text, "skip_startup = on") != NULL);
        }
    }
    check_true(
        "set scale override",
        sr_test_set_env("SR_D3D12_SCALE", "7"));
    {
        uint32_t scale = 0;
        check_true(
            "effective scale override",
            sr_graphics_effective_scale(&scale, error, sizeof(error)));
        check_u32("overridden scale", scale, 7);
    }
    check_true(
        "set invalid scale override",
        sr_test_set_env("SR_D3D12_SCALE", "0"));
    {
        uint32_t scale = 0;
        check_true(
            "reject scale override",
            !sr_graphics_effective_scale(&scale, error, sizeof(error)));
    }
    check_true(
        "clear scale override",
        sr_test_set_env("SR_D3D12_SCALE", NULL));
    remove(config_path);
    test_auto_quality();

    if (failures) {
        fprintf(stderr, "graphics config tests: %d failure(s)\n", failures);
        return 1;
    }
    printf("graphics config tests passed\n");
    return 0;
}
