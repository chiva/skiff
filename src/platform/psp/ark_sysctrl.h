#ifndef SKIFF_PSP_ARK_SYSCTRL_H
#define SKIFF_PSP_ARK_SYSCTRL_H

/* Functions from ARK's SystemCtrlForUser library; stubs in ark_sysctrl.S. */

/* What an import from a library that is not loaded returns:
 * SCE_KERNEL_ERROR_LIBRARY_NOT_YET_LINKED. */
#define SKIFF_PSP_IMPORT_NOT_LINKED ((int)0x8002013A)

/*
 * The custom firmware's version (on ARK, its minor version, which can be 0);
 * SKIFF_PSP_IMPORT_NOT_LINKED when no SystemCtrlForUser is loaded. Shows only that some custom
 * firmware's SystemCtrl is there, not which: PPSSPP 2.0 emulates ARK-4's.
 */
int sctrlHENGetVersion(void);

/*
 * 32 bits from the KIRK crypto engine's random generator, read by ARK in kernel mode (KIRK command
 * 0xE). Only ARK-4 and ARK-5 export it: elsewhere, even with a SystemCtrlForUser loaded, the import
 * stays unlinked and every call returns SKIFF_PSP_IMPORT_NOT_LINKED.
 */
unsigned int sctrlKernelRand(void);

#endif
