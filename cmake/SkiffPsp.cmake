# PSP targets. Configured through pspdev's toolchain file (see CMakePresets.json), which defines
# PSP and the create_pbp_file() helper that packs the ELF into an EBOOT.PBP.

# The toolchain adds the SDK with plain -I, so its headers would fail our -Wpedantic -Werror. GCC
# lets -isystem override -I for the same directory, which silences warnings from SDK code only.
# Passed as raw flags because CMake drops include_directories(SYSTEM) entries it already treats as
# implicit toolchain directories.
set(SKIFF_PSP_SYSTEM_INCLUDES "SHELL:-isystem ${PSPDEV}/psp/include"
                            "SHELL:-isystem ${PSPDEV}/psp/sdk/include")

# psppower: the power callback and keep-awake (src/platform/psp/lifecycle.c), and the CPU clock
# (net_psp.c). Listed only here, once: a stub library linked twice splits its import stubs.
set(SKIFF_PSP_LIBRARIES pspdebug pspdisplay pspge pspctrl psppower)
set(SKIFF_PBP_TITLE "Skiff")
# PARAM.SFO wants "XX.YY"; the patch level does not fit and is visible in-app instead.
set(SKIFF_PBP_VERSION "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}")
# PARAM.SFO MEMSIZE=1 unlocks the extra 32 MB on PSP-2000/3000/Go/Street. create_pbp_file() defaults
# to 2 (limited memory, for Vita compatibility), which would waste half the RAM of those models.
# The PSP-1000 has no extra memory and ignores the flag.
set(SKIFF_PBP_MEMSIZE_FULL 1)
# XMB artwork, rendered from the SVG masters in assets/brand/ by `scripts/dev.sh icons`.
set(SKIFF_PBP_ICON "${PROJECT_SOURCE_DIR}/assets/psp/ICON0.PNG")
set(SKIFF_PBP_BACKGROUND "${PROJECT_SOURCE_DIR}/assets/psp/PIC1.PNG")

# MD5 is optimised in every PSP build: at -O0 (the debug EBOOTs the hardware tier runs) it hashed
# 8 MB of saves in 7.8 s on a PSP-1000 (S1.6), so the hardware tier would time what never ships.
# The release build's own -O3 is left alone. (skiff_core is created in this directory scope.)
set_source_files_properties(${PROJECT_SOURCE_DIR}/src/saves/md5.c PROPERTIES COMPILE_OPTIONS
                            "$<$<CONFIG:Debug>:-O2>")

# Shared by every PSP executable: module metadata and the HOME-menu lifecycle. OBJECT, not STATIC:
# nothing references module_info.c by symbol, so an archive member would be dropped at link time.
add_library(skiff_psp OBJECT src/platform/psp/module_info.c src/platform/psp/lifecycle.c)
target_compile_options(skiff_psp PUBLIC ${SKIFF_PSP_SYSTEM_INCLUDES})
target_link_libraries(skiff_psp PUBLIC ${SKIFF_PSP_LIBRARIES})
skiff_set_warnings(skiff_psp)

# Optional ICON and BACKGROUND name the XMB artwork; without them the XMB shows its default icon.
# PRX also writes the program as a relocatable module, <ELF>.prx, as a disc's EBOOT.BIN must be.
function(skiff_add_psp_app target title main_source)
  cmake_parse_arguments(PARSE_ARGV 3 SKIFF_APP "PRX" "ICON;BACKGROUND" "")
  add_executable(${target} ${main_source})
  target_link_libraries(${target} PRIVATE skiff_core skiff_psp)
  skiff_set_warnings(${target})
  # create_pbp_file() packs the artwork in a POST_BUILD step, which tracks no file dependencies.
  # LINK_DEPENDS relinks the target when the artwork changes, so the EBOOT is repacked.
  set(artwork)
  if(SKIFF_APP_ICON)
    list(APPEND artwork ICON_PATH "${SKIFF_APP_ICON}")
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${SKIFF_APP_ICON}")
  endif()
  if(SKIFF_APP_BACKGROUND)
    list(APPEND artwork BACKGROUND_PATH "${SKIFF_APP_BACKGROUND}")
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${SKIFF_APP_BACKGROUND}")
  endif()
  set(prx)
  if(SKIFF_APP_PRX)
    set(prx BUILD_PRX)
  endif()
  create_pbp_file(
    TARGET ${target}
    TITLE "${title}"
    VERSION "${SKIFF_PBP_VERSION}"
    MEMSIZE ${SKIFF_PBP_MEMSIZE_FULL}
    ${artwork}
    ${prx}
    OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/pbp/${target}")
endfunction()

# Only the regular app carries PIC1. On a PSP, the XMB hides a selected entry's
# title behind its background. Side-by-side diagnostic builds need visible titles.
skiff_add_psp_app(skiff "${SKIFF_PBP_TITLE}" src/platform/psp/app_main.c
  ICON "${SKIFF_PBP_ICON}" BACKGROUND "${SKIFF_PBP_BACKGROUND}")

# Output shared by the check EBOOTs below: stdout, debug screen and result.txt next to the EBOOT.
# Not linked into the app.
add_library(skiff_psp_check OBJECT src/platform/psp/report.c)
target_compile_options(skiff_psp_check PRIVATE ${SKIFF_PSP_SYSTEM_INCLUDES})
target_link_libraries(skiff_psp_check PUBLIC skiff_core)
target_include_directories(skiff_psp_check PUBLIC src/platform/psp)
skiff_set_warnings(skiff_psp_check)

# Headless self-test: prints check results and exits. Run by PPSSPPHeadless in CI, and on real
# hardware from the XMB (result.txt) or over PSPLINK.
skiff_add_psp_app(skiff_selftest "${SKIFF_PBP_TITLE} self-test" src/platform/psp/selftest_main.c)
target_link_libraries(skiff_selftest PRIVATE skiff_psp_check)

# Imports from ARK custom firmware's SystemCtrlForUser library, hand-written as import stubs
# (src/platform/psp/ark_sysctrl.S) because pspsdk ships none.
enable_language(ASM)
add_library(skiff_psp_ark OBJECT src/platform/psp/ark_sysctrl.S)
target_compile_definitions(skiff_psp_ark PRIVATE SKIFF_LAUNCH_IMPORTS)
target_compile_options(skiff_psp_ark PRIVATE ${SKIFF_PSP_SYSTEM_INCLUDES})
target_include_directories(skiff_psp_ark PUBLIC src/platform/psp)

# What an EBOOT needs besides the libraries once it links Mbed TLS: the link-time contracts listed in
# docs/development/toolchain.md, except the entropy hook, which each EBOOT supplies.
add_library(skiff_psp_tls OBJECT src/platform/psp/mbedtls_time.c)
target_compile_options(skiff_psp_tls PRIVATE ${SKIFF_PSP_SYSTEM_INCLUDES})
target_link_libraries(skiff_psp_tls PUBLIC CURL::libcurl MbedTLS::mbedtls)
skiff_set_warnings(skiff_psp_tls)

# TLS toolchain probe: proves the image's libcurl uses Mbed TLS 4.1 and that TLS randomness comes
# only from mbedtls_platform_get_entropy() (see tests/security/tls_probe.c).
skiff_add_psp_app(skiff_tls_probe "${SKIFF_PBP_TITLE} TLS probe" tests/security/tls_probe.c)
target_link_libraries(skiff_tls_probe PRIVATE skiff_psp_tls skiff_psp_check)

# Skiff's TLS entropy hook: KIRK through ARK, behind skiff_entropy_fill()'s health test. Every EBOOT
# that uses TLS for real links it; the TLS probe instead supplies a hook that refuses. Object
# libraries pass their objects only to targets that link them directly, so such an EBOOT also links
# skiff_psp_ark and skiff_psp_tls itself.
add_library(skiff_psp_entropy OBJECT src/platform/psp/kirk_entropy.c)
target_compile_options(skiff_psp_entropy PRIVATE ${SKIFF_PSP_SYSTEM_INCLUDES})
target_link_libraries(skiff_psp_entropy PUBLIC skiff_core skiff_psp_ark skiff_psp_tls)
skiff_set_warnings(skiff_psp_entropy)

# KIRK probe (Phase 1 hardware spike): measures ARK's sctrlKernelRand() on a real PSP, against the
# toolchain's default getentropy(), then runs Skiff's TLS stack seeded by skiff_psp_entropy.
# Hardware only, since PPSSPP has no ARK; not run in CI.
skiff_add_psp_app(skiff_kirk_probe "${SKIFF_PBP_TITLE} KIRK probe" tests/security/kirk_probe.c)
target_link_libraries(skiff_kirk_probe PRIVATE skiff_psp_check skiff_psp_ark skiff_psp_tls
                                               skiff_psp_entropy)

# Backlight probe (Phase 3): what the firmware's backlight-off time does during a download, from
# user mode, with the person holding the PSP answering. Hardware only (it waits for answers); not
# run in CI.
skiff_add_psp_app(skiff_backlight_probe "${SKIFF_PBP_TITLE} backlight probe"
  tests/hardware/backlight_probe.c)
target_link_libraries(skiff_backlight_probe PRIVATE skiff_psp_check)

# The PSP's network stack (src/platform/psp/net_psp.c): CPU clock, modules, access-point connection,
# teardown. psputility, pspnet_inet and pspnet_resolver are left out: psp-gcc already links them
# after everything else, and listing a stub library twice splits its import stubs, which
# psp-fixup-imports rejects ("stubs out of order"). psppower comes with skiff_psp.
add_library(skiff_psp_net OBJECT src/platform/psp/net_psp.c)
target_compile_options(skiff_psp_net PRIVATE ${SKIFF_PSP_SYSTEM_INCLUDES})
target_link_libraries(skiff_psp_net PUBLIC skiff_core pspnet_apctl pspnet pspwlan)
target_include_directories(skiff_psp_net PUBLIC src/platform/psp)
skiff_set_warnings(skiff_psp_net)

# skiff_storage on sceIo (src/platform/psp/storage_psp.h): 64-bit file positions, which newlib's
# stdio lacks on the PSP. What downloads write through.
add_library(skiff_psp_storage OBJECT src/platform/psp/storage_psp.c)
target_compile_options(skiff_psp_storage PRIVATE ${SKIFF_PSP_SYSTEM_INCLUDES})
target_link_libraries(skiff_psp_storage PUBLIC skiff_core)
target_include_directories(skiff_psp_storage PUBLIC src/platform/psp)
skiff_set_warnings(skiff_psp_storage)
# The self-test reports the free space of its device (hardware row S1).
target_link_libraries(skiff_selftest PRIVATE skiff_psp_storage)

# Helpers shared by the hardware probes (tests/hardware/): the plain-C part, also unit-tested on the
# host, and the PSP part (check lines, memory, configuration file, network stack, TLS session). Like
# every object library, its users also link the object libraries it builds on.
add_library(skiff_probe_support OBJECT tests/hardware/probe_support.c tests/hardware/probe_psp.c)
target_compile_options(skiff_probe_support PRIVATE ${SKIFF_PSP_SYSTEM_INCLUDES})
target_link_libraries(skiff_probe_support PUBLIC skiff_core skiff_psp_check skiff_psp_net
                                                 skiff_psp_tls)
target_include_directories(skiff_probe_support PUBLIC tests/hardware)
skiff_set_warnings(skiff_probe_support)

# Network probe (Phase 1 hardware spike): joins Wi-Fi through a saved profile and runs HTTPS and mTLS
# requests against the test RomM (tests/integration), raw and through Skiff's transport (skiff_net).
# Without ARK (PPSSPP, CI) it checks that TLS refuses while the network modules still load and
# unload.
skiff_add_psp_app(skiff_net_probe "${SKIFF_PBP_TITLE} network probe" tests/hardware/net_probe.c)
target_link_libraries(skiff_net_probe PRIVATE skiff_net skiff_probe_support skiff_psp_check
                                              skiff_psp_net skiff_psp_ark skiff_psp_tls
                                              skiff_psp_entropy)

# Benchmark (Phase 1 hardware spike, W6): download speed by curl and socket buffer, TLS version and
# cipher, plain HTTP and CPU clock, with the CPU's busy share; hash and cipher speed; Memory Stick
# speed; first-request latency after joining (see tests/hardware/bench.c). zlib's CRC-32 is one of
# the candidates for the integrity check.
skiff_add_psp_app(skiff_bench "${SKIFF_PBP_TITLE} benchmark" tests/hardware/bench.c)
target_link_libraries(skiff_bench PRIVATE skiff_net skiff_probe_support skiff_psp_check skiff_psp_net
                                          skiff_psp_ark skiff_psp_tls skiff_psp_entropy ZLIB::ZLIB)

# Resume probe (Phase 1 hardware spike, W7): resumable downloads (skiff/download.h) through the PSP
# storage, interrupted by the Wi-Fi switch, a suspend, the HOME menu and auto-sleep, against the test
# RomM (see tests/hardware/resume_probe.c). Without ARK it checks the PSP storage and that TLS
# refuses.
skiff_add_psp_app(skiff_resume_probe "${SKIFF_PBP_TITLE} resume probe" tests/hardware/resume_probe.c)
target_link_libraries(skiff_resume_probe PRIVATE skiff_net skiff_probe_support skiff_psp_check
                                                 skiff_psp_net skiff_psp_storage skiff_psp_ark
                                                 skiff_psp_tls skiff_psp_entropy)

# The UI renderer (src/platform/psp/ui_psp.h): GU and intraFont with the firmware's fonts, drawing
# skiff/ui.h's models. intraFont comes from pspdev's packages; it draws through GU, so it goes before
# pspgu. Its licence ships through scripts/psp-packages.txt (libintrafont).
add_library(skiff_psp_ui OBJECT src/platform/psp/ui_psp.c)
target_compile_options(skiff_psp_ui PRIVATE ${SKIFF_PSP_SYSTEM_INCLUDES})
target_link_libraries(skiff_psp_ui PUBLIC skiff_core intrafont pspgu)
target_include_directories(skiff_psp_ui PUBLIC src/platform/psp)
skiff_set_warnings(skiff_psp_ui)

# The system dialogs (src/platform/psp/dialog_psp.h): the on-screen keyboard and the network picker,
# one step per frame of the UI's GU loop, with text converted by skiff_core (skiff/ui.h). psputility
# is left out for the reason given for skiff_psp_net.
add_library(skiff_psp_dialog OBJECT src/platform/psp/dialog_psp.c)
target_compile_options(skiff_psp_dialog PRIVATE ${SKIFF_PSP_SYSTEM_INCLUDES})
target_link_libraries(skiff_psp_dialog PUBLIC skiff_core)
target_include_directories(skiff_psp_dialog PUBLIC src/platform/psp)
skiff_set_warnings(skiff_psp_dialog)

# UI stack prototype (Phase 1 hardware spike, now drawn by skiff_psp_ui and run by skiff_psp_dialog):
# the renderer with the firmware fonts, the on-screen keyboard and the network picker (see
# tests/prototype/ui_proto.c).
skiff_add_psp_app(skiff_ui_proto "${SKIFF_PBP_TITLE} UI prototype" tests/prototype/ui_proto.c)
target_link_libraries(skiff_ui_proto PRIVATE skiff_psp_check skiff_psp_net skiff_psp_ui
                                             skiff_psp_dialog)

# The download queue's worker on the PSP (src/platform/psp/jobs_psp.h): the thread running
# skiff_jobs_run_one(), and the hooks the runner asks for (curl transport, Wi-Fi switch, rejoining
# and reloading the network, suspends, keep-awake, clock), plus the mutex and real-time clock the
# queue and the log use. Linked by the app and the jobs probe.
add_library(skiff_psp_jobs OBJECT src/platform/psp/jobs_psp.c)
target_compile_options(skiff_psp_jobs PRIVATE ${SKIFF_PSP_SYSTEM_INCLUDES})
target_link_libraries(skiff_psp_jobs PUBLIC skiff_core skiff_net skiff_psp_net)
target_include_directories(skiff_psp_jobs PUBLIC src/platform/psp)
skiff_set_warnings(skiff_psp_jobs)

# Jobs probe (Phase 2, hardware row J1): the download queue on its worker thread while the main
# thread draws with the UI renderer, interrupted by the Wi-Fi switch and a suspend, against the test
# RomM (see tests/hardware/jobs_probe.c). Without ARK a job fails on the worker thread before any
# network I/O, and the queue file and the log are checked.
skiff_add_psp_app(skiff_jobs_probe "${SKIFF_PBP_TITLE} jobs probe" tests/hardware/jobs_probe.c)
target_link_libraries(skiff_jobs_probe PRIVATE skiff_net skiff_probe_support skiff_psp_check
                                               skiff_psp_net skiff_psp_storage skiff_psp_jobs
                                               skiff_psp_ui skiff_psp_ark skiff_psp_tls
                                               skiff_psp_entropy)

# The app on the PSP (src/platform/psp/app_psp.h): skiff/app.h's hooks over the network stack, the
# download worker, the system dialogs and the renderer, and the backlight-off time while downloading
# (backlight_psp.h). Linked by the app and its smoke test. Objects of OBJECT libraries reach only
# the executables that list them, so both list them all.
add_library(skiff_psp_app OBJECT src/platform/psp/app_psp.c src/platform/psp/shelf_psp.c
                                 src/platform/psp/system_icons.c src/platform/psp/backlight_psp.c
                                 src/platform/psp/call_psp.c)
target_compile_options(skiff_psp_app PRIVATE ${SKIFF_PSP_SYSTEM_INCLUDES})
target_link_libraries(skiff_psp_app PUBLIC skiff_core skiff_net)
target_include_directories(skiff_psp_app PUBLIC src/platform/psp)
skiff_set_warnings(skiff_psp_app)
set(SKIFF_PSP_APP_LIBRARIES
    skiff_psp_app skiff_net skiff_psp_net skiff_psp_storage skiff_psp_jobs skiff_psp_ui
    skiff_psp_dialog skiff_psp_ark skiff_psp_tls skiff_psp_entropy)
target_sources(skiff PRIVATE src/platform/psp/launch_psp.c)
target_link_libraries(skiff PRIVATE ${SKIFF_PSP_APP_LIBRARIES})

# Opt-in hardware build with the same compiler flags and debug logging on.
skiff_add_psp_app(skiff_diagnostics "Skiff diagnostics" src/platform/psp/app_main.c
  ICON "${SKIFF_PBP_ICON}")
set_target_properties(skiff_diagnostics PROPERTIES EXCLUDE_FROM_ALL TRUE)
target_sources(skiff_diagnostics PRIVATE src/platform/psp/launch_psp.c)
target_compile_definitions(skiff_diagnostics PRIVATE SKIFF_DIAGNOSTICS)
target_link_libraries(skiff_diagnostics PRIVATE ${SKIFF_PSP_APP_LIBRARIES})

# Separate XMB folder and manifest for the four verified homebrew fixtures.
skiff_add_psp_app(skiff_launcher_test "Skiff Launcher Test" src/platform/psp/app_main.c
  ICON "${SKIFF_PBP_ICON}")
target_sources(skiff_launcher_test PRIVATE src/platform/psp/launch_psp.c)
target_compile_definitions(skiff_launcher_test PRIVATE SKIFF_DIAGNOSTICS)
target_link_libraries(skiff_launcher_test PRIVATE ${SKIFF_PSP_APP_LIBRARIES})
skiff_add_psp_app(skiff_launcher_smoke "Skiff launcher smoke" src/platform/psp/launcher_smoke.c)
target_link_libraries(skiff_launcher_smoke PRIVATE ${SKIFF_PSP_APP_LIBRARIES} skiff_psp_check)
set_target_properties(skiff_launcher_test skiff_launcher_smoke PROPERTIES EXCLUDE_FROM_ALL TRUE)

skiff_add_psp_app(skiff_view_test "Skiff View Timing" src/platform/psp/view_test.c
  ICON "${SKIFF_PBP_ICON}")
target_include_directories(skiff_view_test PRIVATE src/app)
target_link_libraries(skiff_view_test PRIVATE ${SKIFF_PSP_APP_LIBRARIES} skiff_psp_check)
set_target_properties(skiff_view_test PROPERTIES EXCLUDE_FROM_ALL TRUE)

skiff_add_psp_app(skiff_view_222 "Skiff View 222" src/platform/psp/view_test.c
  ICON "${SKIFF_PBP_ICON}")
target_include_directories(skiff_view_222 PRIVATE src/app)
target_compile_definitions(skiff_view_222 PRIVATE SKIFF_VIEW_222)
target_link_libraries(skiff_view_222 PRIVATE ${SKIFF_PSP_APP_LIBRARIES} skiff_psp_check)
set_target_properties(skiff_view_222 PROPERTIES EXCLUDE_FROM_ALL TRUE)

# Private roots and an explicit fixture list for the disposable LAN session.
skiff_add_psp_app(skiff_field_test "Skiff Field Test" src/platform/psp/app_main.c
  ICON "${SKIFF_PBP_ICON}")
target_sources(skiff_field_test PRIVATE src/platform/psp/launch_psp.c src/platform/psp/field_test.c)
target_compile_definitions(skiff_field_test PRIVATE SKIFF_DIAGNOSTICS SKIFF_FIELD_TEST)
skiff_add_psp_app(skiff_field_smoke "Skiff field smoke" src/platform/psp/field_test.c)
target_compile_definitions(skiff_field_smoke PRIVATE SKIFF_FIELD_SMOKE)
foreach(target skiff_field_test skiff_field_smoke)
  target_include_directories(${target} PRIVATE src/app "${CMAKE_CURRENT_BINARY_DIR}/../field")
  target_link_libraries(${target} PRIVATE ${SKIFF_PSP_APP_LIBRARIES})
  set_target_properties(${target} PROPERTIES EXCLUDE_FROM_ALL TRUE)
endforeach()

# App smoke test (emulator, never packaged): the app's own main with SKIFF_APP_SMOKE, which boots
# without ARK or config.ini to the screen asking for the server, draws it and quits by itself.
skiff_add_psp_app(skiff_app_smoke "${SKIFF_PBP_TITLE} app smoke test" src/platform/psp/app_main.c)
target_compile_definitions(skiff_app_smoke PRIVATE SKIFF_APP_SMOKE)
target_link_libraries(skiff_app_smoke PRIVATE ${SKIFF_PSP_APP_LIBRARIES} skiff_psp_check)

# Launch check (hardware row A1, never packaged): a tiny game for a UMD disc image, which Skiff
# downloads from the test RomM and the XMB launches (see tests/hardware/launch_check.c). Its PRX, a
# game PARAM.SFO (category UG) and UMD_DATA.BIN, both with a made-up disc ID, are laid out here as
# the disc's files; `scripts/dev.sh launch-disc` adds the pattern file and writes the .iso and .cso.
set(SKIFF_LAUNCH_DISC_DIR "${CMAKE_CURRENT_BINARY_DIR}/pbp/skiff_launch_check/disc")
set(SKIFF_LAUNCH_DISC_ID "SKIF00001")
# "<disc ID with a dash>|<16 hex digits>|0001|G", as on pressed discs.
file(WRITE "${SKIFF_LAUNCH_DISC_DIR}/UMD_DATA.BIN" "SKIF-00001|0000000000000001|0001|G")
skiff_add_psp_app(skiff_launch_check "${SKIFF_PBP_TITLE} launch check" tests/hardware/launch_check.c
  PRX)
target_link_libraries(skiff_launch_check PRIVATE skiff_psp_check)
add_custom_command(
  TARGET skiff_launch_check
  POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory "${SKIFF_LAUNCH_DISC_DIR}/PSP_GAME/SYSDIR"
  COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:skiff_launch_check>.prx"
          "${SKIFF_LAUNCH_DISC_DIR}/PSP_GAME/SYSDIR/EBOOT.BIN"
  COMMAND "${PSPDEV}/bin/mksfoex" -s CATEGORY=UG -s DISC_ID=${SKIFF_LAUNCH_DISC_ID}
          -s DISC_VERSION=${SKIFF_PBP_VERSION} -d BOOTABLE=1 -d DISC_NUMBER=1 -d DISC_TOTAL=1
          "${SKIFF_PBP_TITLE} launch check" "${SKIFF_LAUNCH_DISC_DIR}/PSP_GAME/PARAM.SFO"
  COMMENT "Laying out the launch check's disc files")

# Synthetic display cases, never packaged.
skiff_add_psp_app(skiff_gallery "Skiff Gallery" tests/prototype/gallery.c)
target_include_directories(skiff_gallery PRIVATE src/app)
target_link_libraries(skiff_gallery PRIVATE ${SKIFF_PSP_APP_LIBRARIES})

# Standalone hardware exercise. Its fixture transport is never linked into the client.
skiff_add_psp_app(skiff_offline "Skiff Offline" src/platform/psp/offline_main.c
  ICON "${SKIFF_PBP_ICON}")
set_target_properties(skiff_offline PROPERTIES EXCLUDE_FROM_ALL TRUE)
target_include_directories(skiff_offline PRIVATE src/app)
target_link_libraries(skiff_offline PRIVATE ${SKIFF_PSP_APP_LIBRARIES} skiff_psp_check)

# Isolated launch lab. The probe includes the exact sizes and CRCs produced by the lab
# packer, so it is built separately after the discs. Never part of the production package.
set(lab_dir "${CMAKE_CURRENT_BINARY_DIR}/../lab")
set(lab_id 10)
foreach(kind ISO CSO ZSO)
  math(EXPR lab_id "${lab_id} + 1")
  set(disc "${lab_dir}/${kind}/disc")
  set(target "skiff_lab_${kind}")
  file(WRITE "${disc}/UMD_DATA.BIN" "SKIF-000${lab_id}|00000000000000${lab_id}|0001|G")
  skiff_add_psp_app(${target} "Skiff Lab ${kind}" tests/hardware/launch_check.c PRX)
  set_target_properties(${target} PROPERTIES EXCLUDE_FROM_ALL TRUE)
  target_compile_definitions(${target} PRIVATE SKIFF_LAB_DISC="${kind}")
  target_link_libraries(${target} PRIVATE skiff_psp_check)
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${disc}/PSP_GAME/SYSDIR"
    COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:${target}>.prx" "${disc}/PSP_GAME/SYSDIR/EBOOT.BIN"
    COMMAND "${PSPDEV}/bin/mksfoex" -s CATEGORY=UG -s DISC_ID=SKIF000${lab_id}
            -s DISC_VERSION=1.00 -d BOOTABLE=1 -d DISC_NUMBER=1 -d DISC_TOTAL=1
            "Skiff Lab ${kind}" "${disc}/PSP_GAME/PARAM.SFO")
endforeach()
add_custom_target(skiff_lab_discs DEPENDS skiff_lab_ISO skiff_lab_CSO skiff_lab_ZSO)

skiff_add_psp_app(skiff_launch_lab "Skiff Launch Lab" tests/hardware/launch_probe.c)
set_target_properties(skiff_launch_lab PROPERTIES EXCLUDE_FROM_ALL TRUE)
target_include_directories(skiff_launch_lab PRIVATE "${lab_dir}")
target_sources(skiff_launch_lab PRIVATE src/platform/psp/launch_psp.c src/platform/psp/ark_sysctrl.S)
target_compile_definitions(skiff_launch_lab PRIVATE SKIFF_LAUNCH_IMPORTS)
target_link_libraries(skiff_launch_lab PRIVATE skiff_psp_storage skiff_psp_check)
