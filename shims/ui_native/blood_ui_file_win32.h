#ifndef BLOOD_UI_FILE_WIN32_H
#define BLOOD_UI_FILE_WIN32_H

/*
 * Blood DSP — Windows file input for the Direct2D editor (standalone, CLAP, VST3, LV2 UI).
 *
 * Drop: an OLE `IDropTarget` registered on the editor's own child HWND. OLE asks the deepest window
 * under the pointer first, so the editor gets the drop even when the host registered a target on
 * its top-level window; a `WM_DROPFILES` window in the same place would lose to that host target.
 * `RegisterDragDrop` needs OLE on the calling thread: the editor calls `OleInitialize` and balances
 * it. On a thread where that is impossible (the host made it a multithreaded apartment) the editor
 * falls back to `DragAcceptFiles` / `WM_DROPFILES`. Both routes hand over an HDROP.
 *
 * Open dialog: `IFileOpenDialog`, owned by the host's top-level window, shown from a posted message
 * so no plugin call is on the stack; `GetOpenFileNameW` when COM is unusable on the thread.
 *
 * Windows blocks drops from a normal-integrity Explorer into an elevated host (UIPI); nothing a
 * plugin can do about that.
 *
 * Compiled only for plugins that declare "file_types" (see blood_ui_file.h).
 */

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996) /* getenv in the shared C helpers */
#endif
#include "blood_ui_file.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#ifdef BLOOD_PLUGIN_FILE_INPUT

#include <windows.h>
#include <commdlg.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <string>

#if defined(_MSC_VER)
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "uuid.lib")
#endif

/* Posted by the editor to itself when the plugin asks for the open dialog. */
#define BLOOD_WM_FILE_DIALOG (WM_APP + 0x4B1)

static inline std::string blood_win_file_to_utf8(const wchar_t *w) {
    if (!w || !w[0]) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return std::string();
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &out[0], n, nullptr, nullptr);
    out.resize((size_t)n - 1u);
    return out;
}

static inline std::wstring blood_win_file_to_wide(const char *utf8) {
    if (!utf8 || !utf8[0]) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    if (n <= 1) return std::wstring();
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, &out[0], n);
    out.resize((size_t)n - 1u);
    return out;
}

/*
 * The file of an HDROP to hand to the plugin: the first one with an accepted extension, else the
 * first one (so the refusal is reported). Empty when the HDROP holds no file.
 */
static inline std::string blood_win_file_pick_from_hdrop(HDROP drop, bool *out_type_ok) {
    std::string first;
    if (out_type_ok) *out_type_ok = false;
    if (!drop) return first;
    UINT count = DragQueryFileW(drop, 0xFFFFFFFFu, nullptr, 0u);
    for (UINT i = 0u; i < count; ++i) {
        UINT len = DragQueryFileW(drop, i, nullptr, 0u);
        if (len == 0u) continue;
        std::wstring w((size_t)len + 1u, L'\0');
        if (DragQueryFileW(drop, i, &w[0], len + 1u) == 0u) continue;
        std::string path = blood_win_file_to_utf8(w.c_str());
        if (path.empty()) continue;
        if (blood_ui_file_type_ok(path.c_str())) {
            if (out_type_ok) *out_type_ok = true;
            return path;
        }
        if (first.empty()) first = path;
    }
    return first;
}

/* Builds an HDROP for one file, as Explorer would. The receiver frees it with DragFinish. */
static inline HDROP blood_win_file_make_hdrop(const char *utf8_path) {
    std::wstring w = blood_win_file_to_wide(utf8_path);
    if (w.empty()) return nullptr;
    size_t bytes = sizeof(DROPFILES) + (w.size() + 2u) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GHND, bytes);
    if (!mem) return nullptr;
    DROPFILES *df = static_cast<DROPFILES *>(GlobalLock(mem));
    if (!df) {
        GlobalFree(mem);
        return nullptr;
    }
    df->pFiles = (DWORD)sizeof(DROPFILES);
    df->fWide = TRUE;
    memcpy(reinterpret_cast<BYTE *>(df) + sizeof(DROPFILES), w.c_str(), (w.size() + 1u) * sizeof(wchar_t));
    GlobalUnlock(mem);
    return static_cast<HDROP>(mem);
}

/* Receives the HDROP of a drop. Returns true when the plugin took a file. */
typedef bool (*BloodWinFileDropFn)(void *user, HDROP drop);

class BloodWinDropTarget final : public IDropTarget {
public:
    BloodWinDropTarget(BloodWinFileDropFn fn, void *user) : refs_(1), fn_(fn), user_(user), ok_(false) {}

    /* The editor is going away; later calls from OLE do nothing. */
    void Detach() { fn_ = nullptr; user_ = nullptr; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override {
        if (!out) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IDropTarget)) {
            *out = static_cast<IDropTarget *>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&refs_); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG left = InterlockedDecrement(&refs_);
        if (left == 0) delete this;
        return (ULONG)left;
    }

    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject *data, DWORD, POINTL, DWORD *effect) override {
        ok_ = false;
        STGMEDIUM med;
        if (fn_ && GetDrop(data, &med)) {
            bool type_ok = false;
            blood_win_file_pick_from_hdrop(static_cast<HDROP>(med.hGlobal), &type_ok);
            ok_ = type_ok;
            ReleaseStgMedium(&med);
        }
        if (effect) *effect = ok_ ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL, DWORD *effect) override {
        if (effect) *effect = ok_ ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragLeave() override {
        ok_ = false;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject *data, DWORD, POINTL, DWORD *effect) override {
        bool taken = false;
        STGMEDIUM med;
        if (fn_ && GetDrop(data, &med)) {
            taken = fn_(user_, static_cast<HDROP>(med.hGlobal));
            ReleaseStgMedium(&med);
        }
        ok_ = false;
        if (effect) *effect = taken ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        return S_OK;
    }

private:
    ~BloodWinDropTarget() {}

    static bool GetDrop(IDataObject *data, STGMEDIUM *med) {
        if (!data) return false;
        FORMATETC fmt = { CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
        memset(med, 0, sizeof(*med));
        if (FAILED(data->GetData(&fmt, med))) return false;
        if (med->tymed != TYMED_HGLOBAL || !med->hGlobal) {
            ReleaseStgMedium(med);
            return false;
        }
        return true;
    }

    LONG               refs_;
    BloodWinFileDropFn fn_;
    void              *user_;
    bool               ok_;
};

/* Outlives the editor while a modal dialog is open, so the code after the dialog can tell. */
struct BloodWinFileAlive {
    LONG refs;
    bool alive;
};

struct BloodWinFileInput {
    BloodWinDropTarget *target;      /* registered OLE target, or null */
    bool                ole_inited;  /* this editor called OleInitialize */
    bool                registered;  /* RegisterDragDrop succeeded */
    bool                accept_files;/* fallback: DragAcceptFiles is on */
    bool                dialog_up;
    BloodWinFileAlive  *alive;
};

/* Call on the editor's UI thread after its HWND exists. */
static inline void blood_win_file_attach(BloodWinFileInput *in, HWND hwnd, BloodWinFileDropFn fn, void *user) {
    in->alive = new BloodWinFileAlive{ 1, true };
    HRESULT ole = OleInitialize(nullptr);
    in->ole_inited = SUCCEEDED(ole);
    if (in->ole_inited) {
        in->target = new BloodWinDropTarget(fn, user);
        HRESULT hr = RegisterDragDrop(hwnd, in->target);
        in->registered = SUCCEEDED(hr);
        if (!in->registered) {
            in->target->Detach();
            in->target->Release();
            in->target = nullptr;
        }
    }
    if (!in->registered) {
        DragAcceptFiles(hwnd, TRUE);
        in->accept_files = true;
    }
    if (blood_ui_file_log_enabled()) {
        fprintf(stderr, "[blood-file] drop-target: ole=%d registered=%d wm_dropfiles=%d\n",
                in->ole_inited ? 1 : 0, in->registered ? 1 : 0, in->accept_files ? 1 : 0);
        fflush(stderr);
    }
}

/* Call on the same thread before the HWND is destroyed. */
static inline void blood_win_file_detach(BloodWinFileInput *in, HWND hwnd) {
    if (in->registered && hwnd) RevokeDragDrop(hwnd);
    in->registered = false;
    if (in->accept_files && hwnd) DragAcceptFiles(hwnd, FALSE);
    in->accept_files = false;
    if (in->target) {
        in->target->Detach();
        in->target->Release();
        in->target = nullptr;
    }
    if (in->ole_inited) {
        OleUninitialize();
        in->ole_inited = false;
    }
    if (in->alive) {
        in->alive->alive = false;
        if (--in->alive->refs == 0) delete in->alive;
        in->alive = nullptr;
    }
}

/* "wav,wave" -> L"*.wav;*.wave"; empty when every file is accepted. */
static inline std::wstring blood_win_file_pattern(void) {
    std::wstring out;
    const char *t = BLOOD_PLUGIN_FILE_TYPES;
    while (*t) {
        const char *end = t;
        while (*end && *end != ',') ++end;
        size_t len = (size_t)(end - t);
        if (len == 1u && t[0] == '*') return std::wstring();
        if (len > 0u) {
            if (!out.empty()) out += L";";
            out += L"*.";
            for (size_t i = 0u; i < len; ++i) out += (wchar_t)(unsigned char)t[i];
        }
        t = (*end == ',') ? end + 1 : end;
    }
    return out;
}

/*
 * Shows the modal open dialog. Returns true with the chosen path. Runs a message loop: the caller
 * must not assume its own state survived (see BloodWinFileAlive).
 */
static inline bool blood_win_file_open_dialog(HWND owner, const wchar_t *title, std::wstring *out_path) {
    bool picked = false;
    bool shown = false;
    std::wstring pattern = blood_win_file_pattern();
    HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (init != RPC_E_CHANGED_MODE) {
        IFileOpenDialog *dlg = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg));
        if (SUCCEEDED(hr) && dlg) {
            shown = true;
            if (blood_ui_file_log_enabled()) {
                fprintf(stderr, "[blood-file] dialog: IFileOpenDialog\n");
                fflush(stderr);
            }
            COMDLG_FILTERSPEC spec[2] = {
                { L"Supported files", pattern.c_str() },
                { L"All files", L"*.*" }
            };
            if (!pattern.empty()) dlg->SetFileTypes(2u, spec);
            DWORD opts = 0u;
            if (SUCCEEDED(dlg->GetOptions(&opts))) {
                dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
            }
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
        if (blood_ui_file_log_enabled()) {
            fprintf(stderr, "[blood-file] dialog: GetOpenFileNameW (COM unavailable on this thread)\n");
            fflush(stderr);
        }
        std::wstring filter;
        if (!pattern.empty()) {
            filter.append(L"Supported files");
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
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
        if (GetOpenFileNameW(&ofn)) {
            *out_path = file;
            picked = true;
        }
    }
    return picked;
}

/*
 * Test helper: a shell IDataObject for one file, the same kind Explorer passes to a drop target.
 * The caller releases it. Null when the file does not exist.
 */
static inline IDataObject *blood_win_file_shell_data_object(const char *utf8_path) {
    std::wstring w = blood_win_file_to_wide(utf8_path);
    if (w.empty()) return nullptr;
    wchar_t full[2048];
    DWORD n = GetFullPathNameW(w.c_str(), (DWORD)(sizeof(full) / sizeof(full[0])), full, nullptr);
    if (n == 0u || n >= (DWORD)(sizeof(full) / sizeof(full[0]))) return nullptr;
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (FAILED(SHParseDisplayName(full, nullptr, &pidl, 0u, nullptr)) || !pidl) return nullptr;
    IDataObject *data = nullptr;
    IShellFolder *folder = nullptr;
    PCUITEMID_CHILD child = nullptr;
    if (SUCCEEDED(SHBindToParent(pidl, IID_PPV_ARGS(&folder), &child)) && folder) {
        void *raw = nullptr;
        if (SUCCEEDED(folder->GetUIObjectOf(nullptr, 1u, &child, IID_IDataObject, nullptr, &raw))) {
            data = static_cast<IDataObject *>(raw);
        }
        folder->Release();
    }
    CoTaskMemFree(pidl);
    return data;
}

#endif /* BLOOD_PLUGIN_FILE_INPUT */
#endif /* BLOOD_UI_FILE_WIN32_H */
