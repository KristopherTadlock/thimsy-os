/* thimsy-unlock-t820: the native T820 unlock tool.
 * CLI contract matches the catalog component invocation (see
 * installer/docs/native-unlock-tool.md section 4).
 */
#include "unlock.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_log(void *ctx, const char *line) {
    (void)ctx;
    puts(line);
    fflush(stdout);
}

static int parse_u32(const char *s, uint32_t *out) {
    char *end;
    unsigned long v = strtoul(s, &end, 0);
    if (!*s || *end)
        return -1;
    *out = (uint32_t)v;
    return 0;
}

int main(int argc, char **argv) {
    struct unlock_plan plan;
    int i, dry_run = 0, probe = 0;
    char err[256];
    struct transport *t;
    enum unlock_stage stage;
#ifdef _WIN32
    setvbuf(stdout, NULL, _IONBF, 0);
#endif
    memset(&plan, 0, sizeof(plan));
    plan.wait_seconds = 300;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--dry-run")) {
            dry_run = 1;
        } else if (!strcmp(argv[i], "--probe")) {
            probe = 1;
        } else if (!strcmp(argv[i], "--wait") && i + 1 < argc) {
            plan.wait_seconds = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--device") && i + 1 < argc) {
            snprintf(plan.device, sizeof(plan.device), "%s", argv[++i]);
        } else if (!strcmp(argv[i], "--confirm-device") && i + 1 < argc) {
            snprintf(plan.confirm_device, sizeof(plan.confirm_device),
                     "%s", argv[++i]);
        } else if (!strcmp(argv[i], "exec_addr") && i + 1 < argc) {
            if (parse_u32(argv[++i], &plan.exec_addr))
                goto usage;
        } else if (!strcmp(argv[i], "fdl") && i + 2 < argc) {
            if (plan.nfdl >= T820_FDL_COUNT)
                goto usage;
            snprintf(plan.fdl[plan.nfdl].file,
                     sizeof(plan.fdl[plan.nfdl].file), "%s", argv[i + 1]);
            if (parse_u32(argv[i + 2], &plan.fdl[plan.nfdl].addr))
                goto usage;
            plan.nfdl++;
            i += 2;
        } else if (!strcmp(argv[i], "exec")) {
            plan.exec = 1;
        } else {
            goto usage;
        }
    }
    if (probe && dry_run) {
        fprintf(stderr, "error: usage: --probe and --dry-run are "
                        "different modes; pick one\n");
        return UNLOCK_ERR_USAGE;
    }
    if ((probe ? unlock_probe_validate(&plan, err, sizeof(err))
               : unlock_plan_validate(&plan, err, sizeof(err)))) {
        fprintf(stderr, "error: usage: %s\n", err);
        return UNLOCK_ERR_USAGE;
    }
    printf(probe ? "warning: this probe only handshakes with a Unisoc "
                   "T820 device in download mode, and "
                 : "warning: this unlocks a Unisoc T820 device only, and "
           "download mode cannot tell Unisoc models apart. Proceed "
           "only if the device you plug in is the selected %s; "
           "unlocking a different Unisoc device by mistake could "
           "damage it.\n",
           plan.device);
    if (probe) {
        printf("stage: plan probe device=%s wait=%d (handshake only; "
               "nothing beyond the sync byte will be sent)\n",
               plan.device, plan.wait_seconds);
    } else {
        printf("stage: plan device=%s wait=%d exec_addr=0x%08x\n",
               plan.device, plan.wait_seconds, plan.exec_addr);
        for (i = 0; i < plan.nfdl; i++)
            printf("stage: plan fdl %s 0x%08x\n", plan.fdl[i].file,
                   plan.fdl[i].addr);
    }
    fflush(stdout);
    if (dry_run) {
        /* Payload presence is part of the plan check; no device I/O. */
        const char *files[T820_FDL_COUNT + 1];
        files[0] = T820_STUB_FILE;
        for (i = 0; i < plan.nfdl; i++)
            files[i + 1] = plan.fdl[i].file;
        for (i = 0; i < T820_FDL_COUNT + 1; i++) {
            FILE *f = fopen(files[i], "rb");
            if (!f) {
                fprintf(stderr, "error: file: cannot read %s\n", files[i]);
                return UNLOCK_ERR_FILE;
            }
            fclose(f);
        }
        puts("stage: dry-run ok");
        return UNLOCK_OK;
    }
    t = transport_platform();
    if (!t)
        return UNLOCK_ERR_CAPTURE;
    stage = probe ? unlock_probe(t, &plan, print_log, NULL)
                  : unlock_run(t, &plan, print_log, NULL);
    transport_platform_free(t);
    return stage;
usage:
    fprintf(stderr,
            "usage: thimsy-unlock-t820 [--dry-run] --device <catalog-id> "
            "--confirm-device <same catalog-id> --wait N "
            "exec_addr 0x65012f48 fdl <file> <addr> ... exec\n"
            "   or: thimsy-unlock-t820 --probe --device <catalog-id> "
            "--confirm-device <same catalog-id> --wait N\n");
    return UNLOCK_ERR_USAGE;
}
