#include "dialogs.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <commdlg.h>
#include <iostream>
#include <thread>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "user32.lib")

namespace {

std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(len, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], len);
    return w;
}

std::string wideToUtf8(const wchar_t* w) {
    if (!w) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 1) return {};
    std::string s(len - 1, 0);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], len, nullptr, nullptr);
    return s;
}

// Picks a parent window we can attach to. Prefer the console window so the
// dialog has a real owner, falling back to the foreground window. Without a
// real parent the dialog can open behind the browser and look like nothing
// happened (this was the user-reported bug).
HWND pickParentWindow() {
    HWND h = GetConsoleWindow();
    if (h) return h;
    h = GetForegroundWindow();
    return h;
}

void bringToForeground(HWND parent) {
    // UAC blocks SetForegroundWindow when called from a non-foreground process.
    // AllowSetForegroundWindow(ASFW_ANY) gives ourselves the right; then we
    // un-minimise + raise the parent so the dialog opens on top.
    AllowSetForegroundWindow(ASFW_ANY);
    if (!parent) return;
    if (IsIconic(parent)) ShowWindow(parent, SW_RESTORE);
    SetForegroundWindow(parent);
    BringWindowToTop(parent);
}

// httplib worker threads are MTA. SHBrowseForFolder + IFileDialog need STA, so
// we run the picker in a fresh dedicated thread and wait for it.
template <class Fn>
auto runOnSta(Fn&& fn) -> decltype(fn()) {
    decltype(fn()) result{};
    std::thread t([&]() {
        HRESULT hr = CoInitializeEx(nullptr,
                                    COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
            std::cerr << "[dialog] CoInitializeEx failed hr=0x"
                      << std::hex << hr << std::dec << "\n";
            return;
        }
        result = fn();
        if (SUCCEEDED(hr)) CoUninitialize();
    });
    t.join();
    return result;
}

} // namespace

namespace dialogs {

std::string pickFolder(const std::string& title, const std::string& initial) {
    return runOnSta([&]() -> std::string {
        IFileDialog* pfd = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr,
                                      CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfd));
        if (FAILED(hr)) {
            std::cerr << "[dialog] CoCreateInstance(FileOpenDialog) failed hr=0x"
                      << std::hex << hr << std::dec << "\n";
            return {};
        }

        DWORD opts = 0;
        pfd->GetOptions(&opts);
        pfd->SetOptions(opts | FOS_PICKFOLDERS | FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM);

        auto wTitle = utf8ToWide(title);
        if (!wTitle.empty()) pfd->SetTitle(wTitle.c_str());

        if (!initial.empty()) {
            auto wInit = utf8ToWide(initial);
            IShellItem* psi = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(wInit.c_str(), nullptr,
                                                      IID_PPV_ARGS(&psi)))) {
                pfd->SetFolder(psi);
                psi->Release();
            }
        }

        HWND parent = pickParentWindow();
        bringToForeground(parent);

        std::string out;
        hr = pfd->Show(parent);
        if (SUCCEEDED(hr)) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(pfd->GetResult(&item))) {
                PWSTR p = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) {
                    out = wideToUtf8(p);
                    CoTaskMemFree(p);
                }
                item->Release();
            }
        } else if (hr != HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
            std::cerr << "[dialog] pickFolder Show() hr=0x"
                      << std::hex << hr << std::dec << "\n";
        }
        pfd->Release();
        return out;
    });
}

std::string pickFile(const std::string& title, const std::string& initial,
                     const std::string& filterDesc, const std::string& filterGlob) {
    return runOnSta([&]() -> std::string {
        IFileDialog* pfd = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr,
                                      CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfd));
        if (FAILED(hr)) {
            std::cerr << "[dialog] CoCreateInstance(FileOpenDialog) failed hr=0x"
                      << std::hex << hr << std::dec << "\n";
            return {};
        }

        DWORD opts = 0;
        pfd->GetOptions(&opts);
        pfd->SetOptions(opts | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);

        auto wTitle = utf8ToWide(title);
        if (!wTitle.empty()) pfd->SetTitle(wTitle.c_str());

        auto wDesc = utf8ToWide(filterDesc);
        auto wGlob = utf8ToWide(filterGlob);
        COMDLG_FILTERSPEC spec[] = { { wDesc.c_str(), wGlob.c_str() } };
        pfd->SetFileTypes(1, spec);

        if (!initial.empty()) {
            auto wInit = utf8ToWide(initial);
            IShellItem* psi = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(wInit.c_str(), nullptr,
                                                      IID_PPV_ARGS(&psi)))) {
                pfd->SetFolder(psi);
                psi->Release();
            }
        }

        HWND parent = pickParentWindow();
        bringToForeground(parent);

        std::string out;
        hr = pfd->Show(parent);
        if (SUCCEEDED(hr)) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(pfd->GetResult(&item))) {
                PWSTR p = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) {
                    out = wideToUtf8(p);
                    CoTaskMemFree(p);
                }
                item->Release();
            }
        } else if (hr != HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
            std::cerr << "[dialog] pickFile Show() hr=0x"
                      << std::hex << hr << std::dec << "\n";
        }
        pfd->Release();
        return out;
    });
}

} // namespace dialogs

#else  // non-Windows: stubs

namespace dialogs {
std::string pickFolder(const std::string&, const std::string&) { return {}; }
std::string pickFile  (const std::string&, const std::string&,
                       const std::string&, const std::string&) { return {}; }
}
#endif
