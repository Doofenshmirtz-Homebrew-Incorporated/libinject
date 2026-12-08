/* SPDX-License-Identifier: ISC
 * Compatibility wrapper for <kaihen/plugin_settings.h>.
 *
 * Uses okaihen/libokaihen's native <kaihen/plugin_settings.h> when present,
 * and falls back to an ABI-identical inline implementation when building
 * against vanilla upstream kaiHEN (which does not ship plugin_settings.h).
 */
#pragma once

#if defined(__has_include)
#  if __has_include(<kaihen/plugin_settings.h>)
#    include <kaihen/plugin_settings.h>
#    define LIBINJECT_HAS_NATIVE_KAIHEN_PLUGIN_SETTINGS 1
#  endif
#endif

#ifndef LIBINJECT_HAS_NATIVE_KAIHEN_PLUGIN_SETTINGS

#include <string.h>
#include <switch.h>

#ifndef KAIHEN_PLUGIN_MESSAGE_SIZE
#  define KAIHEN_PLUGIN_MESSAGE_SIZE 64
#endif

#define KAIHEN_PLUGIN_SETTINGS_VERSION 1
#define KAIHEN_PLUGIN_SETTINGS_MAGIC 0x4B505354u /* "KPST" on little endian */

#define KAIHEN_PLUGIN_SETTINGS_NAME_SIZE 56
#define KAIHEN_PLUGIN_SETTINGS_KEY_SIZE 24
#define KAIHEN_PLUGIN_SETTINGS_LABEL_SIZE 32

typedef enum {
    KaihenPluginSettingsCommand_GetInfo    = 0x4B530001,
    KaihenPluginSettingsCommand_GetSetting = 0x4B530002,
    KaihenPluginSettingsCommand_SetSetting = 0x4B530003,
} KaihenPluginSettingsCommand;

typedef struct {
    u32 magic;
    u16 version;
    u16 count;
    char name[KAIHEN_PLUGIN_SETTINGS_NAME_SIZE];
} KaihenPluginSettingsInfo;

typedef enum {
    KaihenPluginSetting_Bool = 0,
    KaihenPluginSetting_Int  = 1,
} KaihenPluginSettingType;

typedef struct {
    char key[KAIHEN_PLUGIN_SETTINGS_KEY_SIZE];
    char label[KAIHEN_PLUGIN_SETTINGS_LABEL_SIZE];
    u8 type;
    u8 value;
    u8 min;
    u8 max;
    u8 step;
    u8 reserved[3];
} KaihenPluginSetting;

typedef struct {
    char key[KAIHEN_PLUGIN_SETTINGS_KEY_SIZE];
    u8 value;
    u8 reserved[39];
} KaihenPluginSettingRequest;

#ifdef __cplusplus
static_assert(sizeof(KaihenPluginSettingsInfo) == 64, "plugin settings info size");
static_assert(sizeof(KaihenPluginSetting) == 64, "plugin setting size");
static_assert(sizeof(KaihenPluginSettingRequest) == 64, "plugin setting request size");
#else
_Static_assert(sizeof(KaihenPluginSettingsInfo) == 64, "plugin settings info size");
_Static_assert(sizeof(KaihenPluginSetting) == 64, "plugin setting size");
_Static_assert(sizeof(KaihenPluginSettingRequest) == 64, "plugin setting request size");
#endif

#ifdef __cplusplus
extern "C" {
#endif

NX_INLINE Result kaihenPluginSettingsGetInfo(Service* service,
                                             KaihenPluginSettingsInfo* out) {
    return serviceDispatchOut(service, KaihenPluginSettingsCommand_GetInfo, *out);
}

NX_INLINE Result kaihenPluginSettingsGetSetting(Service* service, u32 index,
                                                KaihenPluginSetting* out) {
    return serviceDispatchInOut(service, KaihenPluginSettingsCommand_GetSetting,
                                index, *out);
}

NX_INLINE Result kaihenPluginSettingsSetSetting(Service* service,
                                                const KaihenPluginSettingRequest* request) {
    return serviceDispatchIn(service, KaihenPluginSettingsCommand_SetSetting,
                             *request);
}

typedef Result (*KaihenPluginSettingsApply)(void* context,
                                            const KaihenPluginSetting* setting);

typedef struct {
    const char* name;
    KaihenPluginSetting* settings;
    u32 count;
    KaihenPluginSettingsApply apply;
    void* context;
} KaihenPluginSettingsTable;

static inline u8 kaihenPluginSettingsClampCompat_(const KaihenPluginSetting* setting, u8 value) {
    if (setting->type == KaihenPluginSetting_Bool)
        return value ? 1 : 0;
    if (setting->step > 1) {
        const u8 offset = value > setting->min ? (u8)(value - setting->min) : 0;
        value = (u8)(setting->min + (offset / setting->step) * setting->step);
    }
    if (value < setting->min)
        return setting->min;
    if (value > setting->max)
        return setting->max;
    return value;
}

static inline Result kaihenPluginSettingsHandle(const KaihenPluginSettingsTable* table,
                                                u32 command_id, const void* input,
                                                size_t input_size, void* output,
                                                size_t* output_size) {
    if (!table || !output || !output_size)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);

    *output_size = 0;
    memset(output, 0, KAIHEN_PLUGIN_MESSAGE_SIZE);

    if (command_id == KaihenPluginSettingsCommand_GetInfo) {
        if (table->count > 255)
            return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        KaihenPluginSettingsInfo* info = (KaihenPluginSettingsInfo*)output;
        info->magic   = KAIHEN_PLUGIN_SETTINGS_MAGIC;
        info->version = KAIHEN_PLUGIN_SETTINGS_VERSION;
        info->count   = (u16)table->count;
        if (table->name) {
            size_t len = strnlen(table->name, sizeof(info->name) - 1);
            memcpy(info->name, table->name, len);
            info->name[len] = '\0';
        }
        *output_size = sizeof(*info);
        return 0;
    }

    if (command_id == KaihenPluginSettingsCommand_GetSetting) {
        if (!table->settings || input_size < sizeof(u32))
            return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        u32 index;
        memcpy(&index, input, sizeof(index));
        if (index >= table->count)
            return MAKERESULT(Module_Libnx, LibnxError_NotFound);
        memcpy(output, &table->settings[index], sizeof(KaihenPluginSetting));
        *output_size = sizeof(KaihenPluginSetting);
        return 0;
    }

    if (command_id == KaihenPluginSettingsCommand_SetSetting) {
        if (!table->settings || input_size < sizeof(KaihenPluginSettingRequest))
            return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        KaihenPluginSettingRequest request;
        memcpy(&request, input, sizeof(request));
        request.key[sizeof(request.key) - 1] = '\0';

        for (u32 i = 0; i < table->count; i++) {
            KaihenPluginSetting* setting = &table->settings[i];
            if (strncmp(setting->key, request.key, sizeof(request.key)) != 0)
                continue;
            // The table holds the new value while apply runs, so an apply that
            // persists the table saves it; a failed apply restores the old one.
            const u8 previous = setting->value;
            setting->value = kaihenPluginSettingsClampCompat_(setting, request.value);
            if (table->apply) {
                const Result rc = table->apply(table->context, setting);
                if (R_FAILED(rc)) {
                    setting->value = previous;
                    return rc;
                }
            }
            return 0;
        }
        return MAKERESULT(Module_Libnx, LibnxError_NotFound);
    }

    return MAKERESULT(Module_Libnx, LibnxError_BadInput);
}

#ifdef __cplusplus
}
#endif

#endif /* !LIBINJECT_HAS_NATIVE_KAIHEN_PLUGIN_SETTINGS */
