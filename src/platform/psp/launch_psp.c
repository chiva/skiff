#include "launch_psp.h"

#include <pspumd.h>
#include <string.h>

#include "ark_sysctrl.h"

extern int sctrlSEGetVersion(void);
extern unsigned int sctrlHENFindFunction(const char *module, const char *library, unsigned int nid);
extern unsigned int sctrlSEGetBootConfFileIndex(void);
extern int sctrlSEGetDiscType(void);
extern void sctrlSESetDiscType(int type);
extern void sctrlSESetBootConfFileIndex(int driver);
extern void sctrlSESetUmdFile(const char *path);
extern int sctrlKernelLoadExecVSHWithApitype(int api, const char *path,
                                             SceKernelLoadExecVSHParam *param);

enum {
    API_ISO_MS = 0x123,
    API_ISO_EF = 0x125,
    API_POPS_MS = 0x144,
    API_POPS_EF = 0x155,
    /* SEUmdModes: ARK-4 removed MODE_OE_LEGACY. ARK-5 uses psp-cfw-sdk. */
    ARK4_INFERNO = 3,
    ARK5_INFERNO = 4,
    REBOOT_PATH_BYTES = 256,
};

static int exported(const char *library, unsigned int nid) {
    const unsigned int found = sctrlHENFindFunction("SystemControl", library, nid);
    return found != 0 && found != (unsigned int)SKIFF_PSP_IMPORT_NOT_LINKED;
}

skiff_psp_firmware skiff_psp_launch_probe(void) {
    skiff_psp_firmware fw = {.major = sctrlSEGetVersion(), .minor = sctrlHENGetVersion()};
    const char *user = "SystemCtrlForUser";
    /* The ARK-specific config export moved to ArkCtrl in ARK-5. Do not call it or
     * depend on a particular config layout. PPSSPP emulates some version calls. */
    if ((fw.major == 4 || fw.major == 5) && fw.minor >= 0) {
        /* PPSSPP 2.0 resolves LoadExec and ARK config, but lacks KernelRand.
         * Record the presence of each export for troubleshooting partial support. */
        static const unsigned int nids[] = {
            0xB00B1E55U, 0xB364FBB4U, 0x2D10FB28U, 0x31C6160DU,
            0xBC939DC1U, 0x5A35C948U, 0x70B92B45U, 0xABEF849BU,
        };
        for (size_t i = 0; i < sizeof nids / sizeof *nids; ++i) {
            if (exported(i == 0 && fw.major == 5 ? "ArkCtrl" : user, nids[i])) {
                fw.exports |= 1U << i;
            }
        }
        fw.pops = (fw.exports & 7U) == 7U;
        if (fw.exports == 0xffU) {
            fw.inferno = fw.major == 4 ? ARK4_INFERNO : ARK5_INFERNO;
        }
    }
    return fw;
}

int skiff_psp_launch_prepare(skiff_psp_launch *out, skiff_psp_firmware fw, const char *path,
                             int pops) {
    static char disc_entry[] = "disc0:/PSP_GAME/SYSDIR/EBOOT.BIN";
    const int internal = strncmp(path, "ef0:/", 5) == 0;
    if ((!internal && strncmp(path, "ms0:/", 5) != 0) || strlen(path) >= REBOOT_PATH_BYTES ||
        !(pops ? fw.pops : fw.inferno)) {
        return 0;
    }
    *out = (skiff_psp_launch){.path = path};
    out->driver = pops ? 0 : fw.inferno;
    out->api = pops ? (internal ? API_POPS_EF : API_POPS_MS) : (internal ? API_ISO_EF : API_ISO_MS);
    out->param.size = sizeof out->param;
    out->param.key = pops ? "pops" : "umdemu";
    out->param.argp = pops ? (void *)path : disc_entry;
    out->param.args = strlen(out->param.argp) + 1;
    return 1;
}

int skiff_psp_launch_execute(skiff_psp_launch *launch) {
    if (!launch->driver) {
        return sctrlKernelLoadExecVSHWithApitype(launch->api, launch->path, &launch->param);
    }
    const int type = sctrlSEGetDiscType();
    const int mode = (int)sctrlSEGetBootConfFileIndex();
    if (type < 0 || mode < 0) {
        return type < 0 ? type : mode;
    }
    sctrlSESetDiscType(PSP_UMD_TYPE_GAME);
    sctrlSESetBootConfFileIndex(launch->driver);
    int result = SKIFF_PSP_IMPORT_NOT_LINKED;
    if (sctrlSEGetDiscType() == PSP_UMD_TYPE_GAME &&
        sctrlSEGetBootConfFileIndex() == (unsigned int)launch->driver) {
        sctrlSESetUmdFile(launch->path);
        result = sctrlKernelLoadExecVSHWithApitype(launch->api, launch->path, &launch->param);
        /* The previous path getter is kernel-only. The lab starts as plain XMB homebrew. */
        sctrlSESetUmdFile("");
    }
    sctrlSESetBootConfFileIndex(mode);
    sctrlSESetDiscType(type);
    return result;
}
