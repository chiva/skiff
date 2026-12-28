#ifndef SKIFF_FIELD_TEST_H
#define SKIFF_FIELD_TEST_H

#include "app_psp.h"

/* Hardware tier only. A second root keeps the normal app-folder rejection intact. */
#define FIELD_APP "ms0:/PSP/GAME/SkiffField"
#define FIELD_DATA "ms0:/SkiffField"
#define FIELD_RECOVERY_CODE 0x534B0001

/* After presentation, only for the fixed Spanish Field Invalid message. */
int skiff_field_warning(skiff_psp_app *platform, const skiff_app_view *view);
int skiff_field_check(skiff_storage *storage, const skiff_launch_target *target);

#endif
