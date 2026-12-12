#ifndef RONMODBASE_SETTING_WIDGETS_H
#define RONMODBASE_SETTING_WIDGETS_H

#include <windows.h>
#include <RoNFixes/settings.h>

#define RONMODBASE_GET_SETTING_WIDGETS_V1_EXPORT "RoNModBaseGetSettingWidgetsV1"

enum RONModBaseSettingWidgetKindV1 {
    RMB_WIDGET_CHECKBOX = 0,
    RMB_WIDGET_TEXT = 1,
    RMB_WIDGET_NUMBER = 2,
    RMB_WIDGET_SLIDER = 3,
    RMB_WIDGET_SLIDER_NUMBER = 4
};

enum RONModBaseSettingWidgetNotificationV1 {
    RMB_WIDGET_CHANGED = 0x100,
    RMB_WIDGET_FOCUSED = 0x101
};

typedef struct RONModBaseSettingWidgetConfigV1 {
    uint32_t size;
    uint32_t widget;
    RONModBaseSettingConstraintV1 constraint;
    int64_t value;
    const wchar_t* checkbox_label;
    wchar_t decimal_separator; /* '.' or ',' */
} RONModBaseSettingWidgetConfigV1;

typedef struct RONModBaseSettingWidgetsV1 {
    uint32_t size;
    /* Bounds are client pixels. 100x20 pixels is the minimum for a slider.
       Configuration is borrowed during the call. The control is destroyed
       with its parent and sends WM_COMMAND with the ID and widget HWND. */
    HWND (__stdcall *create)(HWND parent, uint32_t id, const RECT* bounds,
                              const RONModBaseSettingWidgetConfigV1* config);
    /* Commit pending input and return 1, or return 0 for an invalid widget. */
    uint32_t (__stdcall *get_value)(HWND widget, int64_t* value);
    /* Set a valid typed value without sending a change notification.
       Returns 0 and preserves the current value for invalid input. */
    uint32_t (__stdcall *set_value)(HWND widget, int64_t value);
} RONModBaseSettingWidgetsV1;

/* Use on the window's UI thread. The table lives until process exit.
   The parent should allow nested dialog navigation (WS_EX_CONTROLPARENT). */
typedef const RONModBaseSettingWidgetsV1* (__stdcall *RONModBaseGetSettingWidgetsV1Fn)(void);

#endif
