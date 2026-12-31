#ifndef SKIFF_LAUNCH_PSP_H
#define SKIFF_LAUNCH_PSP_H

#include <psploadexec_kernel.h>

/* Boot parameters refer to the caller's validated path, which must survive shutdown. */
typedef struct skiff_psp_launch {
    SceKernelLoadExecVSHParam param;
    const char *path;
    int api;
    int driver;
} skiff_psp_launch;

typedef struct skiff_psp_firmware {
    unsigned int exports;
    int major;
    int minor;
    int pops;
    int inferno;
} skiff_psp_firmware;

skiff_psp_firmware skiff_psp_launch_probe(void);
int skiff_psp_launch_prepare(skiff_psp_launch *out, skiff_psp_firmware fw, const char *path,
                             int pops);
/* Any return is a failure, even a non-negative firmware result. */
int skiff_psp_launch_execute(skiff_psp_launch *launch);

#endif
