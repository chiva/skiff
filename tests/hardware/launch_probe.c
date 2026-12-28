/* Launch Lab. Only exact copies of the four homebrew fixtures from this build can run. */
#include <pspctrl.h>
#include <pspdisplay.h>
#include <pspkernel.h>
#include <psputility.h>
#include <stdio.h>
#include <string.h>
#include <zlib.h>

#include "skiff/disc_image.h"

#include "launch_psp.h"
#include "lifecycle.h"
#include "report.h"
#include "storage_psp.h"

typedef struct fixture {
    const char *path;
    skiff_romm_format format;
    unsigned int bytes;
    unsigned int crc;
} fixture;

static const fixture targets[] = {
#include "targets.h"
};
static skiff_psp_report report;
static char line[160];
static int spanish;
#define WORDS(en, es) (spanish ? (es) : (en))

static int verify(skiff_storage *storage, const char *path, const fixture *target) {
    skiff_storage_info info;
    if (skiff_storage_stat(storage, path, &info) != SKIFF_OK || info.is_dir ||
        info.size != target->bytes ||
        skiff_disc_image_check(storage, path, info.size, target->format) != SKIFF_OK) {
        return 0;
    }
    skiff_file *file = NULL;
    if (skiff_storage_open(storage, path, SKIFF_FILE_READ, 0, &file) != SKIFF_OK) {
        return 0;
    }
    static unsigned char buffer[16384];
    uLong crc = crc32(0, NULL, 0);
    size_t left = target->bytes;
    while (left && !skiff_psp_exit_requested() && !skiff_psp_resume_pending(NULL)) {
        const size_t n = left < sizeof buffer ? left : sizeof buffer;
        size_t got = 0;
        if (skiff_file_read(file, buffer, n, &got) != SKIFF_OK || !got) {
            break;
        }
        crc = crc32(crc, buffer, (uInt)got);
        left -= got;
    }
    return skiff_file_close(file) == SKIFF_OK && !left && crc == target->crc;
}

static int choose(void) {
    int swap = PSP_UTILITY_ACCEPT_CROSS;
    sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_BUTTON_SWAP, &swap);
    const int cross = swap == PSP_UTILITY_ACCEPT_CROSS;
    const unsigned int confirm = cross ? PSP_CTRL_CROSS : PSP_CTRL_CIRCLE;
    const unsigned int back = cross ? PSP_CTRL_CIRCLE : PSP_CTRL_CROSS;
    snprintf(line, sizeof line,
             WORDS("Up/Down   %s Play   %s Exit", "Arriba/Abajo   %s Jugar   %s Salir"),
             cross ? "X" : "O", cross ? "O" : "X");
    skiff_psp_report_line(&report, line);
    int choice = 0;
    unsigned int held = ~0U;
    while (!skiff_psp_exit_requested()) {
        skiff_psp_report_status(&report, targets[choice].path);
        sceDisplayWaitVblankStart();
        SceCtrlData pad;
        if (sceCtrlPeekBufferPositive(&pad, 1) <= 0) {
            continue;
        }
        const unsigned int pressed = pad.Buttons & ~held;
        held = pad.Buttons;
        if (pressed & back) {
            break;
        }
        if (pressed & confirm) {
            return choice;
        }
        if ((pressed & PSP_CTRL_UP) && choice > 0) {
            choice--;
        } else if ((pressed & PSP_CTRL_DOWN) &&
                   choice + 1 < (int)(sizeof targets / sizeof *targets)) {
            choice++;
        }
    }
    return -1;
}

static int parameter_checks(void) {
    const skiff_psp_firmware mock = {.pops = 1, .inferno = 4};
    const char *paths[] = {"ms0:/ISO/game.iso", "ef0:/ISO/game.iso", "ms0:/PSP/GAME/test/EBOOT.PBP",
                           "ef0:/PSP/GAME/test/EBOOT.PBP"};
    const int api[] = {0x123, 0x125, 0x144, 0x155};
    skiff_psp_launch plan;
    for (int i = 0; i < 4; ++i) {
        const char *arg = i < 2 ? "disc0:/PSP_GAME/SYSDIR/EBOOT.BIN" : paths[i];
        if (!skiff_psp_launch_prepare(&plan, mock, paths[i], i >= 2) || plan.api != api[i] ||
            plan.driver != (i < 2 ? 4 : 0) || plan.param.size != sizeof plan.param ||
            strcmp(plan.param.argp, arg) || strcmp(plan.param.key, i < 2 ? "umdemu" : "pops") ||
            plan.param.args != strlen(arg) + 1 || plan.param.vshmain_args != NULL) {
            return 0;
        }
    }
    return !skiff_psp_launch_prepare(&plan, mock, "flash0:/test", 0) &&
           !skiff_psp_launch_prepare(&plan, (skiff_psp_firmware){0}, paths[0], 0);
}

/* Test the actual storage reader and container checks without executing anything. */
static void check_stick(void) {
    skiff_storage *storage = NULL;
    if (skiff_psp_storage_create(&storage) != SKIFF_OK) {
        return;
    }
    int ok = 1;
    for (size_t i = 0; i < sizeof targets / sizeof *targets; ++i) {
        char path[128];
        snprintf(path, sizeof path, "ms0:%s", targets[i].path);
        fixture wrong = targets[i];
        wrong.crc ^= 1U;
        ok = ok && verify(storage, path, &targets[i]) && !verify(storage, path, &wrong);
    }
    if (ok && !verify(storage, "ms0:/ISO/SkiffLabMissing.iso", targets)) {
        skiff_psp_report_line(&report, "SKIFF LAB FIXTURES OK");
    }
    skiff_storage_destroy(storage);
}

static void run(const char *program) {
    const skiff_psp_firmware fw = skiff_psp_launch_probe();
    snprintf(line, sizeof line, "FW %08X  SE %d  HEN %d  Inferno %d  POPS %d",
             (unsigned int)sceKernelDevkitVersion(), fw.major, fw.minor, fw.inferno, fw.pops);
    skiff_psp_report_line(&report, line);
    snprintf(line, sizeof line, "Exports %02X  %s", fw.exports, program ? program : "?");
    skiff_psp_report_line(&report, line);
    if (!parameter_checks()) {
        skiff_psp_report_line(&report, "SKIFF LAUNCH LAB FAIL");
        return;
    }
    if (!fw.inferno && !fw.pops) {
        skiff_psp_report_line(&report,
                              WORDS("ARK launch unavailable", "Inicio con ARK no disponible"));
        check_stick();
        skiff_psp_report_line(&report, "SKIFF LAUNCH LAB NO ARK OK");
        return;
    }
    if (!program || (strcmp(program, "ms0:/PSP/GAME/SkiffLaunchLab/EBOOT.PBP") &&
                     strcmp(program, "ef0:/PSP/GAME/SkiffLaunchLab/EBOOT.PBP"))) {
        skiff_psp_report_line(&report,
                              WORDS("Unexpected lab folder", "Carpeta de prueba incorrecta"));
        return;
    }
    const int choice = choose();
    if (choice < 0) {
        return;
    }
    const fixture *target = &targets[choice];
    char path[128];
    snprintf(path, sizeof path, "%.4s%s", program, target->path);
    skiff_psp_report_line(&report, path);
    skiff_psp_launch plan;
    const int epoch = skiff_psp_power_events_now().suspends;
    skiff_storage *storage = NULL;
    const int valid =
        skiff_psp_launch_prepare(&plan, fw, path, target->format == SKIFF_ROMM_FORMAT_PBP) &&
        skiff_psp_storage_create(&storage) == SKIFF_OK && verify(storage, path, target);
    if (storage) {
        skiff_storage_destroy(storage);
    }
    if (!valid) {
        skiff_psp_report_line(&report, WORDS("Missing, changed or unsupported fixture",
                                             "Prueba ausente, modificada o incompatible"));
        return;
    }
    snprintf(line, sizeof line, "CRC %08X  API %03X  driver %d  %s  args %u", target->crc, plan.api,
             plan.driver, plan.param.key, (unsigned int)plan.param.args);
    skiff_psp_report_line(&report, line);
    skiff_psp_report_line(&report, plan.param.argp);
    if (!report.file || ferror(report.file)) {
        skiff_psp_report_line(&report, WORDS("Report write failed", "Error al guardar informe"));
        return;
    }
    skiff_psp_report_close(&report);
    if (sceIoSync(program[0] == 'e' ? "ef0:" : "ms0:", 0) < 0 || skiff_psp_exit_requested() ||
        skiff_psp_resume_pending(NULL) || epoch != skiff_psp_power_events_now().suspends) {
        skiff_psp_report_line(&report, WORDS("Handoff cancelled", "Inicio cancelado"));
        return;
    }
    const int error = skiff_psp_launch_execute(&plan);
    snprintf(line, sizeof line, WORDS("LoadExec returned %08X", "LoadExec devolvio %08X"),
             (unsigned int)error);
    skiff_psp_report_line(&report, line);
}

int main(int argc, char **argv) {
    skiff_psp_install_callbacks();
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_DIGITAL);
    int language = 0;
    sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_LANGUAGE, &language);
    spanish = language == PSP_SYSTEMPARAM_LANGUAGE_SPANISH;
    const char *program = argc ? argv[0] : NULL;
    skiff_psp_report_open(&report, program);
    skiff_psp_report_line(&report, "Skiff Launch Lab");
    run(program);
    skiff_psp_report_close(&report);
    for (int i = 0; i < 360 && !skiff_psp_exit_requested(); ++i) {
        sceDisplayWaitVblankStart();
    }
    sceKernelExitGame();
    return 0;
}
