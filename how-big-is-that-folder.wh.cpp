// ==WindhawkMod==
// @id              how-big-is-that-folder
// @name            How Big Is That Folder
// @description     Shows folder sizes in File Explorer and sorts folders by size together with files
// @version         2.2
// @author          ize69
// @github          https://github.com/ize69
// @license         GPL-3.0
// @include         *
// @exclude         conhost.exe
// @exclude         Everything.exe
// @exclude         Everything64.exe
// @exclude         Plex*.exe
// @exclude         backgroundTaskHost.exe
// @exclude         LockApp.exe
// @exclude         SearchHost.exe
// @exclude         ShellExperienceHost.exe
// @exclude         StartMenuExperienceHost.exe
// @exclude         msedgewebview2.exe
// @exclude         windhawk.exe
// @exclude         windhawk-ui.exe
// @exclude         *\UI\VSCodium.exe
// @architecture    x86-64
// @compilerOptions -lole32 -loleaut32 -lgdi32 -luxtheme
// ==/WindhawkMod==

// License: GNU General Public License v3.0
// Modified from "Better file sizes in Explorer details" by m417z, December 2026.

// ==WindhawkModReadme==
/*
# How Big Is That Folder

See how much space each folder uses, right in the Size column of File Explorer.
Sorting by size mixes folders and files, so the biggest items are easy to find.

By default, the mod uses Everything when it can and calculates sizes itself when
it can't.

## Setup with Everything (recommended)

1. Install [Everything](https://www.voidtools.com/downloads/). The Lite version
   won't work.
2. In Everything, open **Tools > Options > Indexes** and check **Index file
   size** and **Index folder size**.
3. Under **Tools > Options > General**, turn on **Start Everything on system
   startup** and **Everything Service**.
4. Restart File Explorer, switch to **Details** view and click the **Size**
   column.

Keep Everything running for fast results. To hide its tray icon, open **Tools > Options >
UI**, keep **Run in background** checked and uncheck **Show tray icon**.

## Status bar

The bottom of the window shows the method next to the item count, for example
**Folder sizes: Everything (auto)**. "(auto)" means Auto picked it. Press F5 to
recalculate sizes. View the status bar with **Folder Options > View > Show status
bar**.

## Settings

| Option | What it does |
|---|---|
| Auto (default) | Uses Everything, and calculates manually if it has no answer. |
| Everything integration | Only uses Everything. Fast. |
| Calculate manually | Needs no extra software, but adds up every file. Large folders can freeze Explorer. |

## Troubleshooting

* **Explorer is slow or freezes:** in Auto mode, this usually means sizes are
  being calculated manually. Check that Everything is running and folder size
  indexing is on, or select Everything integration.
* **A network or removable drive is slow or blank:** add it to Everything's
  indexes.
* **Sorting looks wrong:** folders with an unknown size count as 0.

## Requirements and limits

* 64-bit Windows and Windhawk 1.6 or newer.
* 32-bit programs and Everything's own windows don't show folder sizes.
* Manual mode doesn't follow links or junctions inside a folder.

## Credits

Based on "Better file sizes in Explorer details" by
[m417z](https://github.com/m417z). This is a modified version.
*/
// ==/WindhawkModReadme==

// ==WindhawkModSettings==
/*
- calculateFolderSizes: auto
  $name: How to get folder sizes
  $options:
  - auto: Auto (Everything if available, otherwise manual)
  - everything: '"Everything" integration (fast)'
  - always: Calculate manually (can be slow)
*/
// ==/WindhawkModSettings==

#include <windhawk_utils.h>

#include <commctrl.h>

#include <atomic>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <initguid.h>

#include <comutil.h>
#include <propsys.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <uxtheme.h>
#include <winrt/base.h>

// Settings and shared state.
// The method chosen in the mod's settings.
enum class SizeMethod { automatic, everything, manual };
SizeMethod g_sizeMethod;
// Number of hooked functions currently running.
std::atomic<int> g_activeHookCalls;

// Counts hooks in progress so the mod can unload safely.
struct ActiveHookGuard {
    ActiveHookGuard() { g_activeHookCalls++; }
    ~ActiveHookGuard() { g_activeHookCalls--; }
};

// Sets a flag, then restores it when the block ends.
struct ScopedFlag {
    bool& flag;
    bool previous;
    ScopedFlag(bool& f, bool value) : flag(f), previous(f) { flag = value; }
    ~ScopedFlag() { flag = previous; }
};

// Per-thread flags, so one window does not affect another.
thread_local bool g_isFileOperationRunning;
thread_local bool g_isReadingSizeColumn;

// Identifies the Size column.
constexpr PROPERTYKEY kPKEY_Size = {
    {0xB725F130, 0x47EF, 0x101A, {0xA5, 0xF1, 0x02, 0x60, 0x8C, 0x9E, 0xEB, 0xAC}},
    12};

// ---- Talking to Everything ----
// Names of the hidden window that Everything listens on.
#define EVERYTHING_IPC_WNDCLASSW L"EVERYTHING_TASKBAR_NOTIFICATION"
#define EVERYTHING_IPC_WNDCLASSW_15A L"EVERYTHING_TASKBAR_NOTIFICATION_(1.5a)"

// Values defined by Everything's messaging protocol.
// The timeout is in milliseconds.
constexpr DWORD kQueryMatchCase = 0x00000001;
constexpr DWORD kQueryMatchDiacritics = 0x00000010;
constexpr DWORD kCopyDataQuery2W = 18;
constexpr DWORD kRequestSize = 0x00000010;
constexpr DWORD kSortNameAscending = 1;
constexpr DWORD kIpcTimeout = 1000;

// Message layouts from that protocol. The field order must not change.
// The search text follows directly after EverythingQuery.
struct EverythingQuery {
    DWORD reply_hwnd;
    DWORD reply_copydata_message;
    DWORD search_flags;
    DWORD offset;
    DWORD max_results;
    DWORD request_flags;
    DWORD sort_type;
};

struct EverythingList {
    DWORD totitems;
    DWORD numitems;
    DWORD offset;
    DWORD request_flags;
    DWORD sort_type;
};

struct EverythingItem {
    DWORD flags;
    DWORD data_offset;
};

enum class EverythingStatus { ok, noIndex, failed, zeroSizeReparsePoint };

// The latest answer. "id" matches it to its question, and "event" signals
// that it has arrived.
struct {
    HANDLE event;
    DWORD id;
    bool found;
    int64_t size;
} g_everythingReply;

// Locks that stop threads from interfering with each other.
std::mutex g_oneQueryAtATimeMutex;
std::mutex g_replyDataMutex;
std::mutex g_threadStartMutex;
HANDLE g_receiverThread;
std::atomic<HWND> g_receiverWnd;

// Receives the answer that Everything sends back.
LRESULT CALLBACK ReceiverWndProc(HWND window,
                                 UINT message,
                                 WPARAM wParam,
                                 LPARAM lParam) {
    // WM_APP is our own request to shut the window down.
    if (message == WM_APP) {
        DestroyWindow(window);
        return 0;
    }

    if (message == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }

    // Everything replies with WM_COPYDATA. Pass other messages on.
    if (message != WM_COPYDATA) {
        return DefWindowProc(window, message, wParam, lParam);
    }

    std::lock_guard<std::mutex> guard(g_replyDataMutex);

    // Ignore late or unrelated replies, and ones too small to read.
    auto* data = (const COPYDATASTRUCT*)lParam;
    if (g_everythingReply.id && data->dwData == g_everythingReply.id &&
        data->cbData >= sizeof(EverythingList)) {
        auto* list = (const EverythingList*)data->lpData;
        // The folder size comes after the list and item headers.
        constexpr size_t kSizeOffset =
            sizeof(EverythingList) + sizeof(EverythingItem);

        g_everythingReply.found = list->numitems &&
                        data->cbData >= kSizeOffset + sizeof(int64_t);
        if (g_everythingReply.found) {
            memcpy(&g_everythingReply.size, (const BYTE*)list + kSizeOffset,
                   sizeof(int64_t));
        }

        SetEvent(g_everythingReply.event);
    }

    return TRUE;
}

// Runs a hidden window that waits for those answers.
DWORD WINAPI ReceiverThread(void* readyEvent) {
    constexpr WCHAR kClassName[] = L"WindhawkEverythingReceiver_" WH_MOD_ID;

    // Find this mod's DLL, which owns the window class.
    HMODULE module = nullptr;
    GetModuleHandleEx(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                          GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                      (PCWSTR)ReceiverWndProc, &module);

    WNDCLASSEXW wc = {
        .cbSize = sizeof(wc),
        .lpfnWndProc = ReceiverWndProc,
        .hInstance = module,
        .lpszClassName = kClassName,
    };

    if (!RegisterClassEx(&wc)) {
        Wh_Log(L"RegisterClassEx failed");
        return 1;
    }

    // A message-only window is never visible.
    HWND window = CreateWindowEx(0, kClassName, nullptr, 0, 0, 0, 0, 0,
                               HWND_MESSAGE, nullptr, module, nullptr);
    if (window) {
        // Let replies through even if this program runs as administrator and
        // Everything does not.
        ChangeWindowMessageFilterEx(window, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
        g_receiverWnd = window;
        SetEvent((HANDLE)readyEvent);

        // Handle messages until the window is destroyed.
        MSG msg;
        while (GetMessage(&msg, nullptr, 0, 0) > 0) {
            DispatchMessage(&msg);
        }

        g_receiverWnd = nullptr;
    }

    UnregisterClass(kClassName, module);
    return 0;
}

// Starts that window the first time it is needed.
HWND GetReceiverWindow() {
    std::lock_guard<std::mutex> guard(g_threadStartMutex);

    if (!g_receiverThread) {
        HANDLE ready = CreateEvent(nullptr, TRUE, FALSE, nullptr);
        if (!ready) {
            return nullptr;
        }

        g_receiverThread =
            CreateThread(nullptr, 0, ReceiverThread, ready, 0, nullptr);
        if (g_receiverThread) {
            HANDLE handles[] = {ready, g_receiverThread};
            // Also wakes if the thread fails, so Explorer cannot hang.
            WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        }

        CloseHandle(ready);
    }

    return g_receiverWnd;
}

// True for links and junctions.
bool IsReparse(PCWSTR path) {
    DWORD attributes = GetFileAttributes(path);
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

// Returns Everything's hidden window, or null if it is not running.
HWND FindEverythingWindow() {
    HWND window = FindWindow(EVERYTHING_IPC_WNDCLASSW, nullptr);
    return window ? window
                  : FindWindow(EVERYTHING_IPC_WNDCLASSW_15A, nullptr);
}

// Asks Everything for one folder's size.
EverythingStatus QueryEverything(const std::wstring& path, int64_t* size) {
    HWND everything = FindEverythingWindow();

    HWND receiver = everything ? GetReceiverWindow() : nullptr;
    if (!receiver) {
        return EverythingStatus::failed;
    }

    // Search for folders whose whole path matches exactly.
    std::wstring search = L"folder:wfn:\"" + path + L"\"";
    size_t searchBytes = (search.size() + 1) * sizeof(WCHAR);

    std::vector<BYTE> buffer(sizeof(EverythingQuery) + searchBytes);
    auto* query = (EverythingQuery*)buffer.data();
    memcpy(query + 1, search.c_str(), searchBytes);

    std::lock_guard<std::mutex> queryGuard(g_oneQueryAtATimeMutex);

    // Give each question a new number and ask for one result with its size.
    static DWORD counter;
    query->reply_hwnd = (DWORD)(DWORD_PTR)receiver;
    query->reply_copydata_message = ++counter;
    query->search_flags = kQueryMatchCase | kQueryMatchDiacritics;
    query->max_results = 1;
    query->request_flags = kRequestSize;
    query->sort_type = kSortNameAscending;

    {
        std::lock_guard<std::mutex> guard(g_replyDataMutex);
        g_everythingReply.id = counter;
        ResetEvent(g_everythingReply.event);
    }

    // Send the question, then wait for the reply.
    COPYDATASTRUCT data = {
        .dwData = kCopyDataQuery2W,
        .cbData = (DWORD)buffer.size(),
        .lpData = query,
    };

    bool replied =
        SendMessageTimeout(everything, WM_COPYDATA, (WPARAM)receiver,
                           (LPARAM)&data, SMTO_BLOCK | SMTO_ABORTIFHUNG,
                           kIpcTimeout, nullptr) &&
        WaitForSingleObject(g_everythingReply.event, kIpcTimeout) == WAIT_OBJECT_0;

    std::lock_guard<std::mutex> guard(g_replyDataMutex);
    g_everythingReply.id = 0;

    if (!replied) {
        return EverythingStatus::failed;
    }

    if (!g_everythingReply.found) {
        return EverythingStatus::noIndex;
    }

    // Links are indexed as empty, so report that case separately.
    if (!g_everythingReply.size && IsReparse(path.c_str())) {
        return EverythingStatus::zeroSizeReparsePoint;
    }

    // Everything sends -1 when it has no size, for example if size indexing
    // is turned off.
    if (g_everythingReply.size < 0) {
        return EverythingStatus::noIndex;
    }

    *size = g_everythingReply.size;
    return EverythingStatus::ok;
}

// ---- Working out folder sizes ----
// True for network shares and mapped drives.
bool IsNetworkPath(const std::wstring& path) {
    if (path.starts_with(L"\\\\")) {
        return true;
    }

    return path.size() >= 3 && path[1] == L':' &&
           GetDriveType(path.substr(0, 3).c_str()) == DRIVE_REMOTE;
}

// Returns the real location behind a link or junction.
std::wstring ResolvePath(const std::wstring& path) {
    // Opening the folder follows the link to its target.
    HANDLE file = CreateFile(
        path.c_str(), FILE_READ_EA,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return {};
    }

    std::wstring result(32768, L'\0');
    DWORD length =
        GetFinalPathNameByHandle(file, result.data(), result.size(), 0);
    CloseHandle(file);

    if (!length || length >= result.size()) {
        return {};
    }

    result.resize(length);
    // Remove the long-path prefix that Windows adds.
    if (result.starts_with(L"\\\\?\\UNC\\")) {
        return L"\\\\" + result.substr(8);
    }

    if (result.starts_with(L"\\\\?\\")) {
        return result.substr(4);
    }

    return result;
}

// Retries with the real location when a link has no indexed size.
std::optional<ULONGLONG> GetSizeFromEverything(const std::wstring& path) {
    int64_t size = 0;
    EverythingStatus result = QueryEverything(path, &size);

    // Network paths that are not indexed are skipped, as resolving is slow.
    if (result == EverythingStatus::zeroSizeReparsePoint ||
        (result == EverythingStatus::noIndex && !IsNetworkPath(path))) {
        std::wstring resolved = ResolvePath(path);
        if (!resolved.empty() && resolved != path) {
            result = QueryEverything(resolved, &size);
        } else if (result == EverythingStatus::zeroSizeReparsePoint) {
            return 0;
        }
    }

    if (result != EverythingStatus::ok) {
        return std::nullopt;
    }

    return size;
}

// Manual mode: adds up every file the folder walker finds.
class SizeCalculator : public INamespaceWalkCB2 {
   public:
    virtual ~SizeCalculator() = default;

    // Standard COM functions, needed so Windows can use this object.
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid,
                                             void** object) override {
        winrt::guid id{riid};
        if (id == winrt::guid_of<IUnknown>() ||
            id == winrt::guid_of<INamespaceWalkCB>() ||
            id == winrt::guid_of<INamespaceWalkCB2>()) {
            *object = static_cast<INamespaceWalkCB2*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refCount; }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG count = --m_refCount;
        if (!count) {
            delete this;
        }
        return count;
    }

    // Called once for each file: add its size to the total.
    HRESULT STDMETHODCALLTYPE FoundItem(IShellFolder* folder,
                                        LPCITEMIDLIST itemIdList) override {
        winrt::com_ptr<IShellFolder2> folderInterface;
        if (SUCCEEDED(folder->QueryInterface(IID_PPV_ARGS(folderInterface.put())))) {
            _variant_t size;
            if (SUCCEEDED(folderInterface->GetDetailsEx(itemIdList, &kPKEY_Size,
                                                size.GetAddress())) &&
                size.vt == VT_UI8) {
                total += size.ullVal;
            }
        }
        return S_OK;
    }

    // The walker requires these, but there is nothing to do in them.
    HRESULT STDMETHODCALLTYPE EnterFolder(IShellFolder*,
                                          LPCITEMIDLIST) override {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE LeaveFolder(IShellFolder*,
                                          LPCITEMIDLIST) override {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE WalkComplete(HRESULT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE InitializeProgressDialog(LPWSTR*,
                                                       LPWSTR*) override {
        return E_NOTIMPL;
    }

    ULONGLONG total = 0;

   private:
    std::atomic<ULONG> m_refCount = 1;
};

// Walks up to 255 levels deep. Returns nothing if the walk fails.
std::optional<ULONGLONG> CalculateFolderSize(IShellFolder2* folder) {
    winrt::com_ptr<INamespaceWalk> folderWalker;
    if (FAILED(CoCreateInstance(CLSID_NamespaceWalker, nullptr, CLSCTX_INPROC,
                                IID_PPV_ARGS(folderWalker.put())))) {
        return std::nullopt;
    }

    winrt::com_ptr<SizeCalculator> calculator;
    calculator.attach(new SizeCalculator());

    if (FAILED(folderWalker->Walk(
            static_cast<IUnknown*>(folder),
            NSWF_DONT_ACCUMULATE_RESULT | NSWF_DONT_TRAVERSE_LINKS, 255,
            calculator.get()))) {
        return std::nullopt;
    }

    return calculator->total;
}

// Converts Explorer's folder object to a normal path.
std::wstring GetFolderPath(IShellFolder2* folder) {
    LPITEMIDLIST itemIdList;
    if (FAILED(SHGetIDListFromObject(folder, &itemIdList))) {
        return {};
    }

    std::wstring path(32768, L'\0');
    bool ok =
        SHGetPathFromIDListEx(itemIdList, path.data(), path.size(), GPFIDL_DEFAULT);
    CoTaskMemFree(itemIdList);

    if (!ok) {
        return {};
    }

    path.resize(wcslen(path.c_str()));
    if (path.starts_with(L"\\\\?\\")) {
        path.erase(0, 4);
    }

    return path;
}

// Copies an Explorer item ID so it can be used as a cache key.
std::vector<BYTE> ItemIdToBytes(const void* itemIdList) {
    const BYTE* bytes = (const BYTE*)itemIdList;
    return {bytes, bytes + ILGetSize((LPCITEMIDLIST)itemIdList)};
}

// Explorer asks repeatedly, so sizes are remembered for one second.
thread_local std::vector<BYTE> g_cachedParentFolder;
thread_local std::map<std::vector<BYTE>, std::optional<ULONGLONG>> g_cachedFolderSizes;
thread_local ULONGLONG g_cacheLastUsedTime;

// Which methods actually produced sizes for the folder being shown.
std::atomic<bool> g_usedEverything;
std::atomic<bool> g_usedManual;

// Returns a subfolder's size from the cache, Everything or a manual count.
std::optional<ULONGLONG> GetChildFolderSize(IShellFolder2* parent,
                                            const ITEMID_CHILD* child) {
    std::vector<BYTE> parentKey;
    LPITEMIDLIST parentItemIdList;
    if (SUCCEEDED(SHGetIDListFromObject(parent, &parentItemIdList))) {
        parentKey = ItemIdToBytes(parentItemIdList);
        CoTaskMemFree(parentItemIdList);
    }

    // Start a new cache for a different folder or after one idle second.
    if (parentKey.empty() || parentKey != g_cachedParentFolder ||
        GetTickCount64() - g_cacheLastUsedTime > 1000) {
        // A different folder starts a new record of the methods used.
        if (parentKey != g_cachedParentFolder) {
            g_usedEverything = false;
            g_usedManual = false;
        }
        g_cachedFolderSizes.clear();
        g_cachedParentFolder = parentKey;
    }

    // Use the saved answer if there is one, including "unknown".
    std::vector<BYTE> key = ItemIdToBytes(child);
    if (auto it = g_cachedFolderSizes.find(key); it != g_cachedFolderSizes.end()) {
        g_cacheLastUsedTime = GetTickCount64();
        return it->second;
    }

    std::optional<ULONGLONG> size;
    winrt::com_ptr<IShellFolder2> folder;
    if (SUCCEEDED(parent->BindToObject(child, nullptr,
                                       IID_PPV_ARGS(folder.put())))) {
        // Ask Everything first, unless manual mode is selected.
        if (g_sizeMethod != SizeMethod::manual) {
            std::wstring path = GetFolderPath(folder.get());
            if (!path.empty()) {
                size = GetSizeFromEverything(path);
                if (size) {
                    g_usedEverything = true;
                }
            }
        }

        // Count manually in manual mode, or in auto mode if Everything gave
        // no size.
        if (!size && g_sizeMethod != SizeMethod::everything) {
            size = CalculateFolderSize(folder.get());
            if (size) {
                g_usedManual = true;
            }
        }
    }

    // Store last: a nested lookup may have cleared the cache.
    g_cachedFolderSizes[std::move(key)] = size;
    g_cacheLastUsedTime = GetTickCount64();
    return size;
}

// ---- Explorer hooks ----
// Fills in the size that Explorer leaves empty for folders.
using GetSize_t = HRESULT(WINAPI*)(void* folder,
                                   const ITEMID_CHILD* child,
                                   const void* idFolder,
                                   PROPVARIANT* value);
GetSize_t GetSize_Original;
HRESULT WINAPI GetSize_Hook(void* folder,
                            const ITEMID_CHILD* child,
                            const void* idFolder,
                            PROPVARIANT* value) {
    // Let Windows try first, and only fill in a size it left empty.
    ActiveHookGuard scope;

    HRESULT hr = GetSize_Original(folder, child, idFolder, value);
    if (g_isFileOperationRunning || hr != S_OK || value->vt != VT_EMPTY) {
        return hr;
    }

    winrt::com_ptr<IShellFolder2> folderInterface;
    if (FAILED(((IUnknown*)folder)
                   ->QueryInterface(IID_IShellFolder2, folderInterface.put_void()))) {
        return hr;
    }

    if (auto size = GetChildFolderSize(folderInterface.get(), child)) {
        value->vt = VT_UI8;
        value->uhVal.QuadPart = *size;
    }

    return S_OK;
}

// Skips size lookups during copy, move and delete.
using FolderOperation_t = HRESULT(WINAPI*)(void* pThis);
FolderOperation_t Prepare_Original;
HRESULT WINAPI Prepare_Hook(void* pThis) {
    ActiveHookGuard scope;
    ScopedFlag flag(g_isFileOperationRunning, true);
    return Prepare_Original(pThis);
}

FolderOperation_t Do_Original;
HRESULT WINAPI Do_Hook(void* pThis) {
    ActiveHookGuard scope;
    ScopedFlag flag(g_isFileOperationRunning, true);
    return Do_Original(pThis);
}

// Notes when Explorer is reading the Size column.
using GetValue_t = HRESULT(WINAPI*)(void* pThis,
                                    const void* itemKey,
                                    int accessMode,
                                    const PROPERTYKEY* key,
                                    PROPVARIANT* value,
                                    int* state);
GetValue_t GetValue_Original;
HRESULT WINAPI GetValue_Hook(void* pThis,
                             const void* itemKey,
                             int accessMode,
                             const PROPERTYKEY* key,
                             PROPVARIANT* value,
                             int* state) {
    ActiveHookGuard scope;
    ScopedFlag flag(g_isReadingSizeColumn, IsEqualPropertyKey(*key, kPKEY_Size));
    return GetValue_Original(pThis, itemKey, accessMode, key, value, state);
}

// Forces a real lookup when the saved value has no folder size.
using GetItemProperty_t = HRESULT(WINAPI*)(void* pThis,
                                               void* itemStore,
                                               const void* itemKey,
                                               int lookupMode,
                                               const PROPERTYKEY* key,
                                               int* dirty,
                                               PROPVARIANT* value);
GetItemProperty_t GetItemProperty_Original;
HRESULT WINAPI GetItemProperty_Hook(void* pThis,
                                        void* itemStore,
                                        const void* itemKey,
                                        int lookupMode,
                                        const PROPERTYKEY* key,
                                        int* dirty,
                                        PROPVARIANT* value) {
    ActiveHookGuard scope;
    constexpr int kExtract = 0;

    HRESULT hr = GetItemProperty_Original(pThis, itemStore, itemKey, lookupMode,
                                           key, dirty, value);

    // Keep the normal result unless a Size value is missing or out of date.
    if (!g_isReadingSizeColumn || lookupMode == kExtract ||
        (SUCCEEDED(hr) && !(dirty && *dirty)) ||
        !IsEqualPropertyKey(*key, kPKEY_Size)) {
        return hr;
    }

    PropVariantClear(value);
    hr = GetItemProperty_Original(pThis, itemStore, itemKey, kExtract, key,
                                   nullptr, value);
    if (SUCCEEDED(hr) && dirty) {
        *dirty = 0;
    }

    return hr;
}

// Used only to identify columns and read sizes while sorting.
using MapColumnToSCID_t = HRESULT(WINAPI*)(void* folder,
                                           UINT column,
                                           PROPERTYKEY* key);
MapColumnToSCID_t MapColumnToSCID_Original;

using GetDetailsEx_t = HRESULT(WINAPI*)(void* folder,
                                        const ITEMID_CHILD* child,
                                        const PROPERTYKEY* key,
                                        VARIANT* value);
GetDetailsEx_t GetDetailsEx_Original;

// Sorts files and folders together by size.
using CompareIDs_t = HRESULT(WINAPI*)(void* folder,
                                      LPARAM column,
                                      const ITEMIDLIST_RELATIVE* leftItem,
                                      const ITEMIDLIST_RELATIVE* rightItem);
CompareIDs_t CompareIDs_Original;
HRESULT WINAPI CompareIDs_Hook(void* folder,
                               LPARAM column,
                               const ITEMIDLIST_RELATIVE* leftItem,
                               const ITEMIDLIST_RELATIVE* rightItem) {
    ActiveHookGuard scope;

    PROPERTYKEY key;
    // Leave other columns and special comparisons to Windows.
    if (!leftItem || !rightItem ||
        (column & (SHCIDS_ALLFIELDS | SHCIDS_CANONICALONLY)) ||
        FAILED(MapColumnToSCID_Original(
            folder, (UINT)(column & SHCIDS_COLUMNMASK), &key)) ||
        !IsEqualPropertyKey(key, kPKEY_Size)) {
        return CompareIDs_Original(folder, column, leftItem, rightItem);
    }

    // Unknown sizes count as 0 to keep the sort order consistent.
    auto getSize = [&](const ITEMIDLIST_RELATIVE* item) -> ULONGLONG {
        _variant_t value;
        HRESULT hr = GetDetailsEx_Original(folder, (const ITEMID_CHILD*)item,
                                           &key, value.GetAddress());
        return SUCCEEDED(hr) && value.vt == VT_UI8 ? value.ullVal : 0;
    };

    ULONGLONG leftSize = getSize(leftItem);
    ULONGLONG rightSize = getSize(rightItem);

    // Equal sizes use the Windows order. Otherwise return the comparison
    // result: 1 means greater, and 0xFFFF means smaller (-1).
    if (leftSize == rightSize) {
        return CompareIDs_Original(folder, column, leftItem, rightItem);
    }

    return leftSize > rightSize ? 1 : 0xFFFF;
}

// ---- Footer text ----
// Describes the method in use right now.
PCWSTR GetMethodLabel() {
    if (g_sizeMethod == SizeMethod::manual) {
        return L"Folder sizes: Manual";
    }

    bool running = FindEverythingWindow() != nullptr;
    if (g_sizeMethod == SizeMethod::automatic) {
        if (!running || (g_usedManual && !g_usedEverything)) {
            return L"Folder sizes: Manual (auto)";
        }
        return g_usedManual ? L"Folder sizes: Everything + Manual (auto)"
                            : L"Folder sizes: Everything (auto)";
    }

    return running ? L"Folder sizes: Everything"
                   : L"Folder sizes: Everything (not running)";
}

// Adds the label if the text is exactly an item count, such as "1 item" or
// "1,234 items". This matches English Windows only.
bool AddLabelToItemCount(PCWSTR text, int length, std::wstring* result) {
    if (!text || length < -1) {
        return false;
    }

    std::wstring_view view =
        length == -1 ? std::wstring_view(text) : std::wstring_view(text, length);
    if (view.size() > 40) {
        return false;
    }

    // Drop the invisible text-direction marks Windows sometimes adds.
    std::wstring plain;
    for (wchar_t c : view) {
        if (c != L'\u200E' && c != L'\u200F' && c != L'\0') {
            plain += c;
        }
    }

    size_t space = plain.find_last_of(L' ');
    if (space == std::wstring::npos || space == 0 ||
        plain.find_first_not_of(L"0123456789,. ") != space + 1) {
        return false;
    }

    std::wstring_view word = std::wstring_view(plain).substr(space + 1);
    if (word != L"item" && word != L"items") {
        return false;
    }

    *result = plain + L"    |    " + GetMethodLabel();
    return true;
}

// Windows measures the text and then draws it. Both steps must see the label,
// or it gets cut off.
using DrawTextW_t = decltype(&DrawTextW);
DrawTextW_t DrawTextW_Original;
int WINAPI DrawTextW_Hook(HDC dc, LPCWSTR text, int length, LPRECT rect,
                          UINT format) {
    ActiveHookGuard scope;
    std::wstring labeled;
    if (!(format & DT_MODIFYSTRING) &&
        AddLabelToItemCount(text, length, &labeled)) {
        return DrawTextW_Original(dc, labeled.c_str(), labeled.size(), rect,
                                  format);
    }
    return DrawTextW_Original(dc, text, length, rect, format);
}

using GetTextExtent_t = decltype(&GetTextExtentPoint32W);
GetTextExtent_t GetTextExtent_Original;
BOOL WINAPI GetTextExtent_Hook(HDC dc, LPCWSTR text, int length, LPSIZE size) {
    ActiveHookGuard scope;
    std::wstring labeled;
    if (length >= 0 && AddLabelToItemCount(text, length, &labeled)) {
        return GetTextExtent_Original(dc, labeled.c_str(), labeled.size(), size);
    }
    return GetTextExtent_Original(dc, text, length, size);
}

using GetThemeTextExtent_t = decltype(&GetThemeTextExtent);
GetThemeTextExtent_t GetThemeTextExtent_Original;
HRESULT WINAPI GetThemeTextExtent_Hook(HTHEME theme, HDC dc, int part,
                                       int state, LPCWSTR text, int length,
                                       DWORD format, LPCRECT bounds,
                                       LPRECT extent) {
    ActiveHookGuard scope;
    std::wstring labeled;
    if (AddLabelToItemCount(text, length, &labeled)) {
        return GetThemeTextExtent_Original(theme, dc, part, state,
                                           labeled.c_str(), labeled.size(),
                                           format, bounds, extent);
    }
    return GetThemeTextExtent_Original(theme, dc, part, state, text, length,
                                       format, bounds, extent);
}

using DrawThemeTextEx_t = decltype(&DrawThemeTextEx);
DrawThemeTextEx_t DrawThemeTextEx_Original;
HRESULT WINAPI DrawThemeTextEx_Hook(HTHEME theme, HDC dc, int part, int state,
                                    LPCWSTR text, int length, DWORD format,
                                    LPRECT rect, const DTTOPTS* options) {
    ActiveHookGuard scope;
    std::wstring labeled;
    if (!(format & DT_MODIFYSTRING) &&
        AddLabelToItemCount(text, length, &labeled)) {
        Wh_Log(L"Footer text: %s", labeled.c_str());
        return DrawThemeTextEx_Original(theme, dc, part, state, labeled.c_str(),
                                        labeled.size(), format, rect, options);
    }
    return DrawThemeTextEx_Original(theme, dc, part, state, text, length,
                                    format, rect, options);
}

HANDLE g_stopWatcherEvent;
HANDLE g_watcherThread;

// Asks this process's File Explorer windows to repaint.
BOOL CALLBACK RedrawExplorerWindow(HWND window, LPARAM) {
    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);

    WCHAR className[32];
    if (processId == GetCurrentProcessId() &&
        GetClassName(window, className, ARRAYSIZE(className)) &&
        wcscmp(className, L"CabinetWClass") == 0) {
        RedrawWindow(window, nullptr, nullptr,
                     RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }

    return TRUE;
}

// Explorer doesn't repaint the footer by itself, so check twice a second
// whether the label has changed.
DWORD WINAPI LabelWatcherThread(void*) {
    PCWSTR shown = GetMethodLabel();
    while (WaitForSingleObject(g_stopWatcherEvent, 500) == WAIT_TIMEOUT) {
        PCWSTR current = GetMethodLabel();
        if (current != shown) {
            shown = current;
            EnumWindows(RedrawExplorerWindow, 0);
        }
    }
    return 0;
}

// Blanks the footer's popup by clearing its text before the tooltip gets it.
// An empty tooltip is not shown.
using SendMessageW_t = decltype(&SendMessageW);
SendMessageW_t SendMessageW_Original;
LRESULT WINAPI SendMessageW_Hook(HWND window, UINT message, WPARAM wParam,
                                 LPARAM lParam) {
    // Almost every message is unrelated, so pass those straight through.
    if ((message != TTM_ADDTOOLW && message != TTM_UPDATETIPTEXTW &&
         message != TTM_SETTOOLINFOW) ||
        !lParam) {
        return SendMessageW_Original(window, message, wParam, lParam);
    }

    ActiveHookGuard scope;

    auto* tool = (TOOLINFOW*)lParam;
    LPWSTR text = tool->lpszText;
    std::wstring unused;
    if (!text || text == LPSTR_TEXTCALLBACKW || IS_INTRESOURCE(text) ||
        !(wcsstr(text, L"Folder sizes:") ||
          AddLabelToItemCount(text, -1, &unused))) {
        return SendMessageW_Original(window, message, wParam, lParam);
    }

    WCHAR empty[] = L"";
    tool->lpszText = empty;
    LRESULT result =
        SendMessageW_Original(window, message, wParam, lParam);
    tool->lpszText = text;
    return result;
}

// Only File Explorer itself gets the footer label.
void HookFooterText() {
    if (!GetModuleHandle(L"explorer.exe")) {
        return;
    }

    WindhawkUtils::SetFunctionHook(DrawTextW, DrawTextW_Hook,
                                   &DrawTextW_Original);
    WindhawkUtils::SetFunctionHook(GetTextExtentPoint32W, GetTextExtent_Hook,
                                   &GetTextExtent_Original);
    WindhawkUtils::SetFunctionHook(GetThemeTextExtent, GetThemeTextExtent_Hook,
                                   &GetThemeTextExtent_Original);
    WindhawkUtils::SetFunctionHook(DrawThemeTextEx, DrawThemeTextEx_Hook,
                                   &DrawThemeTextEx_Original);
    WindhawkUtils::SetFunctionHook(SendMessageW, SendMessageW_Hook,
                                   &SendMessageW_Original);

    g_stopWatcherEvent = CreateEvent(nullptr, TRUE, FALSE, nullptr);
    if (g_stopWatcherEvent) {
        g_watcherThread = CreateThread(nullptr, 0, LabelWatcherThread, nullptr,
                                       0, nullptr);
    }
}

// ---- Mod setup and cleanup ----
bool HookSymbolsInWindowsStorage() {
    // These functions are internal to Windows, so Windhawk finds them by their
    // symbol names. "true" marks hooks that are optional.
    HMODULE module = LoadLibraryEx(L"windows.storage.dll", nullptr,
                                   LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) {
        return false;
    }

    WindhawkUtils::SYMBOL_HOOK hooks[] = {
        {
            {
                LR"(protected: static long __cdecl CFSFolder::_GetSize(class CFSFolder *,struct _ITEMID_CHILD const __unaligned *,struct IDFOLDER const __unaligned *,struct tagPROPVARIANT *))",
            },
            &GetSize_Original,
            GetSize_Hook,
        },
        {
            {
                LR"(public: long __cdecl CRecursiveFolderOperation::Prepare(void))",
            },
            &Prepare_Original,
            Prepare_Hook,
        },
        {
            {
                LR"(public: virtual long __cdecl CRecursiveFolderOperation::Do(void))",
            },
            &Do_Original,
            Do_Hook,
        },
        {
            {
                LR"(public: virtual long __cdecl CDefCollection::Item_GetValue(struct tagITEMKEY const *,enum VALUE_ACCESS_MODE,struct _tagpropertykey const &,struct tagPROPVARIANT *,enum VALUE_STATE *))",
            },
            &GetValue_Original,
            GetValue_Hook,
            true,
        },
        {
            {
                LR"(private: long __cdecl CDefCollection::_GetItemProperty(struct IItemStore *,struct tagITEMKEY const *,enum GIPTYPE,struct _tagpropertykey const &,int *,struct tagPROPVARIANT *))",
            },
            &GetItemProperty_Original,
            GetItemProperty_Hook,
            true,
        },
        {
            {
                LR"(public: virtual long __cdecl CFSFolder::MapColumnToSCID(unsigned int,struct _tagpropertykey *))",
            },
            &MapColumnToSCID_Original,
        },
        {
            {
                LR"(public: virtual long __cdecl CFSFolder::GetDetailsEx(struct _ITEMID_CHILD const __unaligned *,struct _tagpropertykey const *,struct tagVARIANT *))",
            },
            &GetDetailsEx_Original,
        },
        {
            {
                LR"(public: virtual long __cdecl CFSFolder::CompareIDs(__int64,struct _ITEMIDLIST_RELATIVE const __unaligned *,struct _ITEMIDLIST_RELATIVE const __unaligned *))",
            },
            &CompareIDs_Original,
            CompareIDs_Hook,
        },
    };

    return WindhawkUtils::HookSymbols(module, hooks, ARRAYSIZE(hooks));
}

// Called by Windhawk when the mod loads.
BOOL Wh_ModInit() {
    PCWSTR method = Wh_GetStringSetting(L"calculateFolderSizes");
    g_sizeMethod = SizeMethod::automatic;
    if (wcscmp(method, L"everything") == 0) {
        g_sizeMethod = SizeMethod::everything;
    } else if (wcscmp(method, L"always") == 0) {
        g_sizeMethod = SizeMethod::manual;
    }
    Wh_FreeStringSetting(method);

    g_everythingReply.event = CreateEvent(nullptr, TRUE, FALSE, nullptr);
    if (!g_everythingReply.event) {
        return FALSE;
    }

    HookFooterText();

    return HookSymbolsInWindowsStorage();
}

// Called when the mod unloads: wait for hooks, then stop the thread.
void Wh_ModUninit() {
    if (g_watcherThread) {
        SetEvent(g_stopWatcherEvent);
        WaitForSingleObject(g_watcherThread, INFINITE);
        CloseHandle(g_watcherThread);
    }
    if (g_stopWatcherEvent) {
        CloseHandle(g_stopWatcherEvent);
    }

    while (g_activeHookCalls > 0) {
        Sleep(200);
    }

    if (g_receiverThread) {
        if (HWND window = g_receiverWnd) {
            PostMessage(window, WM_APP, 0, 0);
        }
        WaitForSingleObject(g_receiverThread, INFINITE);
        CloseHandle(g_receiverThread);
    }

    CloseHandle(g_everythingReply.event);
}

// Reload the mod so new settings take effect.
BOOL Wh_ModSettingsChanged(BOOL* reload) {
    *reload = TRUE;
    return TRUE;
}
