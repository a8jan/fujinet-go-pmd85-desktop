/* Menu and command identifiers of the Windows frontend.
 *
 * The *_BASE ranges are radio groups built at runtime from the session's
 * pmd85session_*_name(idx) tables (build_menu() in main.c); each has
 * IDM_RADIO_SPAN ids of headroom.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef PMD85_WIN_RESOURCE_H
#define PMD85_WIN_RESOURCE_H

#define IDI_APPICON          101

#define IDM_EXIT             200
#define IDM_RESET            201
#define IDM_COLD             202
#define IDM_PASTE            203
#define IDM_CONTROLLERS      204
#define IDM_MODULE_FILE      205
#define IDM_TAPE_BROWSER     206
#define IDM_TAPE_LOAD        207
#define IDM_TAPE_SAVE        208
#define IDM_TAPE_PLAY        209
#define IDM_TAPE_STOP        210
#define IDM_TAPE_PREV        211
#define IDM_TAPE_NEXT        212
#define IDM_TAPE_REWIND      213
#define IDM_TAPE_EJECT       214
#define IDM_FULLSCREEN       215
#define IDM_DEBUGGER         216
#define IDM_FUJINET_WEBUI    217
#define IDM_FUJINET_LOG      218
#define IDM_FUJINET_RESTART  219
#define IDM_IMPORT_SD        220
#define IDM_SD_FOLDER        221
#define IDM_PREFERENCES      222
#define IDM_ABOUT            223
#define IDM_PMD32            224

#define IDM_MODEL_BASE       300
#define IDM_MODULE_BASE      320
#define IDM_SIGNAL_BASE      340
#define IDM_MONITOR_BASE     360
#define IDM_RADIO_SPAN       20
#define IDM_DISK_INSERT      400   /* + drive */
#define IDM_DISK_EJECT       410
#define IDM_DISK_WP          420

#endif
