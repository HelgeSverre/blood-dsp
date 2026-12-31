#ifndef BLOOD_UI_EXPORT_WIN32_H
#define BLOOD_UI_EXPORT_WIN32_H

/*
 * Blood DSP — Windows side of editor export for the editor HWND (standalone, CLAP, VST3, LV2 UI).
 *
 * Clipboard: `CF_UNICODETEXT` through OpenClipboard / SetClipboardData.
 * Save dialog: `IFileSaveDialog`, owned by the host's top-level window, shown from a posted message
 * so no plugin call is on the stack; `GetSaveFileNameW` when COM is unusable on the thread. The
 * posted message carries the export itself, so the dialog needs nothing from the editor and may
 * outlive it.
 *
 * Compiled only for plugins that set "editor_export" (see blood_ui_export.h).
 */

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996) /* getenv in the shared C helpers */
#endif
#include "blood_ui_export.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#ifdef BLOOD_PLUGIN_EXPORT

#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <string>

#if defined(_MSC_VER)
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "uuid.lib")
#endif

/* Posted by the editor to itself with a heap BloodUiExport* in lParam: show the save dialog. */
#define BLOOD_WM_EXPORT_SAVE (WM_APP + 0x4B2)

/* Outlives the editor while a modal save dialog is open, so the code after the dialog can tell. */
struct BloodWinExportAlive {
    LONG refs;
    bool alive;
};

struct BloodWinExportState {
    bool                 dialog_up;
    BloodWinExportAlive *alive;
};

static inline void blood_win_export_attach(BloodWinExportState *st) {
    if (!st) return;
    if (st->alive) {
        st->alive->alive = false;
        if (--st->alive->refs == 0) delete st->alive;
    }
    st->dialog_up = false;
    st->alive = new BloodWinExportAlive{ 1, true };
}

/* Drains any queued BLOOD_WM_EXPORT_SAVE messages before DestroyWindow so their heap payloads
 * are never leaked, and marks the editor dead for any modal save dialog already on the stack. */
static inline void blood_win_export_detach(BloodWinExportState *st, HWND hwnd) {
    if (hwnd) {
        MSG m;
        while (PeekMessageW(&m, hwnd, BLOOD_WM_EXPORT_SAVE, BLOOD_WM_EXPORT_SAVE, PM_REMOVE)) {
            BloodUiExport *held = reinterpret_cast<BloodUiExport *>(m.lParam);
            if (held) {
                blood_ui_export_log(held, BLOOD_EXPORT_CANCELLED, nullptr);
                blood_ui_export_free(held);
                free(held);
            }
        }
    }
    if (st && st->alive) {
        st->alive->alive = false;
        if (--st->alive->refs == 0) delete st->alive;
        st->alive = nullptr;
    }
    if (st) st->dialog_up = false;
}

static inline std::string blood_win_export_to_utf8(const wchar_t *w) {
    if (!w || !w[0]) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return std::string();
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &out[0], n, nullptr, nullptr);
    out.resize((size_t)n - 1u);
    return out;
}

static inline std::wstring blood_win_export_to_wide(const char *utf8, int bytes) {
    if (!utf8 || bytes == 0) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, bytes, nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, bytes, &out[0], n);
    return out;
}

/* Puts UTF-8 text on the clipboard. Returns BLOOD_EXPORT_COPIED or BLOOD_EXPORT_FAILED. */
static inline int blood_win_export_copy_text(HWND owner, const uint8_t *data, uint32_t len) {
    std::wstring wide = blood_win_export_to_wide(reinterpret_cast<const char *>(data), (int)len);
    if (wide.empty()) return BLOOD_EXPORT_FAILED;
    size_t bytes = (wide.size() + 1u) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) return BLOOD_EXPORT_FAILED;
    void *dst = GlobalLock(mem);
    if (!dst) {
        GlobalFree(mem);
        return BLOOD_EXPORT_FAILED;
    }
    memcpy(dst, wide.c_str(), bytes);
    GlobalUnlock(mem);
    if (!OpenClipboard(owner)) {
        GlobalFree(mem);
        return BLOOD_EXPORT_FAILED;
    }
    EmptyClipboard();
    /* On success the clipboard owns the memory. */
    bool ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
    CloseClipboard();
    if (!ok) GlobalFree(mem);
    return ok ? BLOOD_EXPORT_COPIED : BLOOD_EXPORT_FAILED;
}

/*
 * Shows the modal save dialog starting at `name` (UTF-8 base name). Returns true with the chosen
 * path. Runs a message loop: the caller must not assume its own state survived.
 */
static inline bool blood_win_export_save_dialog(HWND owner, const wchar_t *title, const char *name, std::wstring *out_path) {
    bool picked = false;
    bool shown = false;
    std::wstring wname = blood_win_export_to_wide(name, (int)strlen(name));
    const char *ext8 = blood_ui_export_extension(name);
    std::wstring wext = blood_win_export_to_wide(ext8, (int)strlen(ext8));
    std::wstring pattern = wext.empty() ? std::wstring() : (std::wstring(L"*.") + wext);
    HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (init != RPC_E_CHANGED_MODE) {
        IFileSaveDialog *dlg = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg));
        if (SUCCEEDED(hr) && dlg) {
            shown = true;
            COMDLG_FILTERSPEC spec[2] = {
                { L"Exported file", pattern.c_str() },
                { L"All files", L"*.*" }
            };
            if (!pattern.empty()) {
                dlg->SetFileTypes(2u, spec);
                dlg->SetDefaultExtension(wext.c_str());
            }
            DWORD opts = 0u;
            if (SUCCEEDED(dlg->GetOptions(&opts))) {
                dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST);
            }
            if (!wname.empty()) dlg->SetFileName(wname.c_str());
            if (title && title[0]) dlg->SetTitle(title);
            if (SUCCEEDED(dlg->Show(owner))) {
                IShellItem *item = nullptr;
                if (SUCCEEDED(dlg->GetResult(&item)) && item) {
                    PWSTR path = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                        *out_path = path;
                        CoTaskMemFree(path);
                        picked = true;
                    }
                    item->Release();
                }
            }
            dlg->Release();
        }
    }
    if (SUCCEEDED(init)) CoUninitialize();

    if (!shown) {
        /* COM is unusable on this thread: the older common dialog needs none of it from us. */
        wchar_t file[2048];
        file[0] = L'\0';
        if (wname.size() + 1u <= sizeof(file) / sizeof(file[0])) {
            memcpy(file, wname.c_str(), (wname.size() + 1u) * sizeof(wchar_t));
        }
        std::wstring filter;
        if (!pattern.empty()) {
            filter.append(L"Exported file");
            filter.push_back(L'\0');
            filter.append(pattern);
            filter.push_back(L'\0');
        }
        filter.append(L"All files");
        filter.push_back(L'\0');
        filter.append(L"*.*");
        filter.push_back(L'\0');
        OPENFILENAMEW ofn;
        memset(&ofn, 0, sizeof(ofn));
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = owner;
        ofn.lpstrFilter = filter.c_str();
        ofn.lpstrFile = file;
        ofn.nMaxFile = (DWORD)(sizeof(file) / sizeof(file[0]));
        ofn.lpstrTitle = (title && title[0]) ? title : nullptr;
        ofn.lpstrDefExt = wext.empty() ? nullptr : wext.c_str();
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
        if (GetSaveFileNameW(&ofn)) {
            *out_path = file;
            picked = true;
        }
    }
    return picked;
}

/*
 * Does the platform part of one export taken with blood_ui_export_poll (return value 1).
 * Clipboard text is set at once and returns false. A file is moved to the heap and posted to
 * `hwnd` as BLOOD_WM_EXPORT_SAVE (returning true when posted); the window procedure answers it
 * with blood_win_export_run_save.
 */
static inline bool blood_win_export_perform(BloodUiExport *e, HWND hwnd) {
    if (e->kind != BLOOD_EXPORT_SAVE_FILE) {
        blood_ui_export_log(e, blood_win_export_copy_text(hwnd, e->data, e->len), nullptr);
        blood_ui_export_free(e);
        return false;
    }
    BloodUiExport *held = static_cast<BloodUiExport *>(malloc(sizeof(BloodUiExport)));
    if (held) {
        *held = *e;
        e->data = nullptr;
        if (PostMessageW(hwnd, BLOOD_WM_EXPORT_SAVE, 0, reinterpret_cast<LPARAM>(held))) return true;
        e->data = held->data;
        free(held);
    }
    blood_ui_export_log(e, BLOOD_EXPORT_FAILED, nullptr);
    blood_ui_export_free(e);
    return false;
}

/* Handles BLOOD_WM_EXPORT_SAVE: shows the dialog, writes the file, frees the export. Uses nothing
 * of the editor but `hwnd` for the owner, which is read before the dialog opens. */
static inline void blood_win_export_run_save(HWND hwnd, LPARAM lParam, const wchar_t *title) {
    BloodUiExport *held = reinterpret_cast<BloodUiExport *>(lParam);
    if (!held) return;
    HWND owner = GetAncestor(hwnd, GA_ROOT);
    std::wstring picked;
    bool ok = blood_win_export_save_dialog(owner ? owner : hwnd, title, held->name, &picked);
    std::string path = ok ? blood_win_export_to_utf8(picked.c_str()) : std::string();
    (void)blood_ui_export_finish_save(held, path.empty() ? nullptr : path.c_str());
    blood_ui_export_free(held);
    free(held);
}

#endif /* BLOOD_PLUGIN_EXPORT */
#endif /* BLOOD_UI_EXPORT_WIN32_H */
