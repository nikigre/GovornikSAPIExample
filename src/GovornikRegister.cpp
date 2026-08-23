// GovornikRegister.exe - installs/removes the sample SAPI voices.
//
// A SAPI "voice" is just registry data: a COM class (the engine DLL) plus one
// "token" per voice pointing at that class. This tool writes those keys.
// No installer needed - run it once and Windows apps see the voices.
//
//   GovornikRegister            fetch the voice list and register everything
//   GovornikRegister --remove   delete the voices and unregister the engine
//
// Writes under HKLM, so it needs Administrator (the manifest requests it).

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>
#include <vector>
#include <cwctype>
#include <cstdio>
#include "Http.h"

// Must match CLSID_GovornikSample in GovornikEngine.cpp.
static const wchar_t* kClsid = L"{D1923D82-02FE-4CDE-9C45-9EF2C0240CC9}";

// Where SAPI looks for installed voices. "Speech" is classic SAPI (Balabolka,
// System.Speech, ...); "Speech_OneCore" is what Windows Narrator reads. We
// register under both so the voices show up everywhere on 64-bit. (For 32-bit
// apps you'd also mirror these under SOFTWARE\WOW6432Node\... .)
static const wchar_t* kRoots[] = {
    L"SOFTWARE\\Microsoft\\Speech\\Voices\\Tokens",
    L"SOFTWARE\\Microsoft\\Speech_OneCore\\Voices\\Tokens",
};

// ------------------------------------------------------------- helpers
static std::wstring Utf8ToW(const std::string& s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    if (n) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

static LONG SetSz(HKEY k, const wchar_t* name, const std::wstring& v)
{
    return RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)v.c_str(),
                          (DWORD)((v.size() + 1) * sizeof(wchar_t)));
}

// Full path to GovornikTTS.dll sitting next to this exe.
static std::wstring EngineDllPath()
{
    wchar_t p[MAX_PATH]; GetModuleFileNameW(nullptr, p, MAX_PATH);
    std::wstring s = p;
    size_t slash = s.find_last_of(L'\\');
    return s.substr(0, slash + 1) + L"GovornikTTS.dll";
}

// "Govornik Nik HMM HSMM" from "nik-hmm-hsmm".
static std::wstring Prettify(const std::wstring& id)
{
    std::wstring out = L"Govornik ", word;
    auto flush = [&] {
        if (word == L"hmm" || word == L"hsmm") for (auto& c : word) c = towupper(c);
        else if (!word.empty()) word[0] = towupper(word[0]);
        out += word; word.clear();
    };
    for (size_t i = 0; i <= id.size(); ++i)
    {
        wchar_t c = (i < id.size()) ? id[i] : L'-';
        if (c == L'-' || c == L'_') { flush(); if (i < id.size()) out += L' '; }
        else word += towlower(c);
    }
    while (!out.empty() && out.back() == L' ') out.pop_back();
    return out;
}

// ------------------------------------------------------------- register
static int Register()
{
    // 1) Register the COM engine class: CLSID -> the DLL.
    std::wstring clsidKey = std::wstring(L"CLSID\\") + kClsid;
    HKEY hClsid, hInproc;
    if (RegCreateKeyExW(HKEY_CLASSES_ROOT, clsidKey.c_str(), 0, nullptr, 0,
                        KEY_WRITE, nullptr, &hClsid, nullptr) != ERROR_SUCCESS)
    {
        wprintf(L"Error: No administrator privileges?\n");
        return 1;
    }
    SetSz(hClsid, nullptr, L"Govornik SAPI Example Engine");
    if (RegCreateKeyExW(hClsid, L"InprocServer32", 0, nullptr, 0, KEY_WRITE,
                        nullptr, &hInproc, nullptr) == ERROR_SUCCESS)
    {
        SetSz(hInproc, nullptr, EngineDllPath());
        SetSz(hInproc, L"ThreadingModel", L"Both");
        RegCloseKey(hInproc);
    }
    RegCloseKey(hClsid);

    // 2) Fetch the list of voices from the server.
    std::string body;
    if (!GovornikGet(L"/voices", body))
    {
        wprintf(L"Error: Could not fetch list of voices from the server.\n");
        return 2;
    }

    // 3) Write one voice token per line ("id lang gender method ...").
    std::wstring all = Utf8ToW(body);
    int count = 0;
    size_t i = 0;
    while (i < all.size())
    {
        size_t eol = all.find_first_of(L"\r\n", i);
        if (eol == std::wstring::npos) eol = all.size();
        std::wstring line = all.substr(i, eol - i);
        i = eol + 1;

        // split on whitespace
        std::vector<std::wstring> col;
        size_t p = 0;
        while (p < line.size())
        {
            while (p < line.size() && iswspace(line[p])) ++p;
            size_t st = p;
            while (p < line.size() && !iswspace(line[p])) ++p;
            if (p > st) col.push_back(line.substr(st, p - st));
        }
        if (col.empty()) continue;

        std::wstring id     = col[0];
        std::wstring lang   = col.size() > 1 ? col[1] : L"sl";
        std::wstring gender = col.size() > 2 ? col[2] : L"male";
        std::wstring display = Prettify(id) + L" (primer)"; // "(sample)"

        // Write the same token under every voices root.
        for (const wchar_t* root : kRoots)
        {
            std::wstring keyPath = std::wstring(root) + L"\\GovornikSample_" + id;
            HKEY hTok, hAttr;
            if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, keyPath.c_str(), 0, nullptr, 0,
                                KEY_WRITE, nullptr, &hTok, nullptr) != ERROR_SUCCESS)
                continue;

            SetSz(hTok, nullptr, display);           // name shown to the user
            SetSz(hTok, L"CLSID", kClsid);           // -> our engine
            SetSz(hTok, L"GovornikVoice", id);       // engine reads this back
            if (RegCreateKeyExW(hTok, L"Attributes", 0, nullptr, 0, KEY_WRITE,
                                nullptr, &hAttr, nullptr) == ERROR_SUCCESS)
            {
                SetSz(hAttr, L"Name", display);
                SetSz(hAttr, L"Gender", gender == L"female" ? L"Female" : L"Male");
                SetSz(hAttr, L"Age", L"Adult");
                SetSz(hAttr, L"Language", lang == L"sl" ? L"424" : L"409"); // 424 = sl-SI
                SetSz(hAttr, L"Vendor", L"Govornik");
                RegCloseKey(hAttr);
            }
            RegCloseKey(hTok);
        }
        wprintf(L"  + %ls\n", display.c_str());
        ++count;
    }
    wprintf(L"Registered voices: %d\n", count);
    return 0;
}

// ------------------------------------------------------------- remove
static int Remove()
{
    int n = 0;
    // Delete every GovornikSample_* token under each root.
    for (const wchar_t* root : kRoots)
    {
        HKEY hRoot;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, root, 0, KEY_READ, &hRoot)
            != ERROR_SUCCESS)
            continue;
        std::vector<std::wstring> victims;
        wchar_t name[256]; DWORD idx = 0, cch;
        while (cch = _countof(name), RegEnumKeyExW(hRoot, idx++, name, &cch,
               nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS)
            if (wcsncmp(name, L"GovornikSample_", 15) == 0)
                victims.push_back(name);
        RegCloseKey(hRoot);
        for (auto& v : victims)
        {
            RegDeleteTreeW(HKEY_LOCAL_MACHINE,
                           (std::wstring(root) + L"\\" + v).c_str());
            ++n;
        }
    }
    // Unregister the engine class.
    RegDeleteTreeW(HKEY_CLASSES_ROOT, (std::wstring(L"CLSID\\") + kClsid).c_str());
    wprintf(L"Removed voices: %d\n", n);
    return 0;
}

int wmain(int argc, wchar_t** argv)
{
    if (argc > 1 && !_wcsicmp(argv[1], L"--remove"))
        return Remove();
    return Register();
}
