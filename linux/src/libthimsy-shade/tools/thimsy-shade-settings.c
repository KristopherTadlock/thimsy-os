/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * thimsy-shade-settings: prints the global shader settings exactly as the runner reads them from a
 * store (ts_store_load, ts_settings_read), one key=value per line. The host scenarios run it on a
 * jail's store after driving Nano's Global Shaders menu, so what Nano writes is held to what the
 * shader hook reads (nano/test/host/scenarios/global_shaders.jsonl, tests/e2e/nano_scenario.py's
 * expect_shader step).
 *
 *   thimsy-shade-settings [--persist FILE] [--run-dir DIR]
 *
 * Without them, the store's roots are THIMSY_PERSIST_FILE and THIMSY_RUN_DIR, else the device's.
 * Output: enabled=0|1, type=off|unknown|<name>, param.<suffix>=<value> for every built-in parameter,
 * switch.<suffix>=0|1, orientation=auto|vertical|horizontal, crop_skipped=0|1, reconstruct=0|1,
 * custom_target=preset|surface|composition, custom_crop=none|4x3|8x7, crop_debug=0|1, crop_border=0|1.
 * Exit 1 when the persist file exists but cannot be read.
 */
#include <stdio.h>
#include <string.h>

#include "thimsy/shade_core.h"
#include "thimsy/shade_store.h"

int main(int argc, char** argv) {
    static const char* const kOrient[] = {"auto", "vertical", "horizontal"};
    static const char* const kTarget[] = {"preset", "surface", "composition"};
    static const char* const kShape[] = {"none", "4x3", "8x7"};
    const char* persist = NULL;
    const char* run = NULL;
    static ts_store st;
    ts_settings s;
    int i;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--persist") == 0 && i + 1 < argc) persist = argv[++i];
        else if (strcmp(argv[i], "--run-dir") == 0 && i + 1 < argc) run = argv[++i];
        else {
            fprintf(stderr, "usage: thimsy-shade-settings [--persist FILE] [--run-dir DIR]\n");
            return 2;
        }
    }
    if (persist == NULL || run == NULL) {
        const char* p = NULL;
        const char* r = NULL;
        ts_store_roots(NULL, &p, &r);
        if (persist == NULL) persist = p;
        if (run == NULL) run = r;
    }
    if (!ts_store_load(&st, persist, run)) {
        fprintf(stderr, "thimsy-shade-settings: cannot read %s, or a key in %s\n", persist, run);
        return 1;
    }
    ts_settings_read(&st, &s);
    printf("enabled=%d\n", s.enabled ? 1 : 0);
    printf("type=%s\n", s.type == GS_TYPE_OFF ? "off" : s.type == GS_TYPE_UNKNOWN ? "unknown" : gs_type_name(s.type));
    for (i = 0; i < GS_PARAM_COUNT; i++) printf("param.%s=%.6g\n", gs_param_row_get(i)->suffix, (double)s.params[i]);
    for (i = 0; i < GS_SWITCH_COUNT; i++) printf("switch.%s=%d\n", gs_switch_rows()[i].suffix, s.switches[i] ? 1 : 0);
    printf("orientation=%s\n", kOrient[s.blur_orientation]);
    printf("crop_skipped=%d\n", s.crop_skipped ? 1 : 0);
    printf("reconstruct=%d\n", s.crop_reconstruct ? 1 : 0);
    printf("custom_target=%s\n", kTarget[s.custom_target]);
    printf("custom_crop=%s\n", kShape[s.custom_crop]);
    printf("crop_debug=%d\n", s.crop_debug ? 1 : 0);
    printf("crop_border=%d\n", s.crop_border ? 1 : 0);
    return 0;
}
