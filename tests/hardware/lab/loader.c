/* Minimal test-only DATA.PSP as documented in docs/development/pops.md. */
#include <pspkernel.h>

PSP_MODULE_INFO("SkiffLabPS1", PSP_MODULE_USER, 1, 0);

extern int scePopsManLoadModule(const char *path, int mode);
extern void scePopsManExitVSHKernel(unsigned int error);

static int load(SceSize size, void *args) {
    if (!size || scePopsManLoadModule(args, 1) < 0) {
        scePopsManExitVSHKernel(0x80000004U);
    }
    return sceKernelExitDeleteThread(0);
}

int module_start(SceSize size, void *args) {
    SceUID thread =
        sceKernelCreateThread("SkiffLab", load, 0x20, 16384, PSP_THREAD_ATTR_USER, NULL);
    return thread < 0 ? thread : sceKernelStartThread(thread, size, args);
}
