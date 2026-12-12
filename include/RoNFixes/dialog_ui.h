#ifndef RONMODBASE_DIALOG_UI_H
#define RONMODBASE_DIALOG_UI_H

#include <stdint.h>
#include <windows.h>

#define RONMODBASE_GET_DIALOG_STYLE_V1_EXPORT "RoNModBaseGetDialogStyleV1"

/* Use on the UI thread with windows owned by the caller. Initialize the
   dialog during WM_INITDIALOG and style child controls after creating them.
   Forward messages to handle_message before your dialog's own dispatch.
   A nonzero return means to return *result from the dialog procedure. */
typedef struct RONModBaseDialogStyleV1 {
    uint32_t size;
    void (__stdcall *initialize)(HWND dialog);
    void (__stdcall *style_control)(HWND control);
    int (__stdcall *handle_message)(HWND dialog, UINT message, WPARAM wparam,
                                    LPARAM lparam, INT_PTR* result);
    /* Show a modal message using caller-supplied localized text. */
    void (__stdcall *notice)(HWND owner, const wchar_t* title, const wchar_t* body, const wchar_t* dismiss);
} RONModBaseDialogStyleV1;

/* The returned table belongs to RONModBase and lives for the process. */
typedef const RONModBaseDialogStyleV1* (__stdcall *RONModBaseGetDialogStyleV1Fn)(void);

#endif
