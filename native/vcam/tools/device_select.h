// Pemilihan entri kamera IDCam dari hasil enumerasi DirectShow. Murni (tanpa Windows API) agar dapat dites portabel di native_tests.
//
// Aturan: identitas perangkat adalah CLSID, bukan FriendlyName. Nama sama dengan CLSID lain adalah entri LAMA (sisa instalasi sebelumnya) dan tidak pernah
// dipilih, tetapi dilaporkan. Entri dengan CLSID IDCam saat ini selalu dipilih lebih dulu, sehingga kehadiran entri lama tidak menimbulkan FAIL palsu.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace idcam::diag
{

struct DeviceEntry
{
    std::wstring name;    // FriendlyName dari moniker (kosong bila tidak ada)
    std::wstring clsid;   // properti CLSID dari moniker (kosong bila tidak ada)
};

enum class Role
{
    Unrelated,         // kamera lain: tidak disentuh, tidak dilaporkan sebagai masalah
    Current,           // CLSID IDCam saat ini
    LegacyDuplicate,   // FriendlyName persis sama, CLSID lain: entri lama
    LegacyOther,       // nama memuat "IDCam" tetapi bukan nama persis, CLSID lain
    NameOnlyNoClsid,   // FriendlyName persis sama, tetapi moniker tidak punya CLSID
};

struct Selection
{
    std::vector<Role> roles;               // sejajar dengan masukan
    int currentIndex = -1;                 // entri CLSID IDCam saat ini yang dipilih (yang pertama bila kembar), -1 bila tidak ada
    int currentCount = 0;                  // berapa entri ber-CLSID IDCam saat ini
    bool currentNameMatches = false;       // FriendlyName entri terpilih sama persis dengan nama IDCam
    std::vector<int> legacyDuplicates;
    std::vector<int> legacyOther;
    std::vector<int> nameOnlyNoClsid;
};

inline wchar_t AsciiLower(wchar_t c) { return (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c - L'A' + L'a') : c; }

inline std::wstring Trim(const std::wstring& s)
{
    std::size_t a = 0, b = s.size();
    while (a < b && (s[a] == L' ' || s[a] == L'\t' || s[a] == L'\r' || s[a] == L'\n')) a++;
    while (b > a && (s[b - 1] == L' ' || s[b - 1] == L'\t' || s[b - 1] == L'\r' || s[b - 1] == L'\n')) b--;
    return s.substr(a, b - a);
}

/// Perbandingan tanpa membedakan huruf besar/kecil (ASCII), setelah memangkas spasi.
inline bool EqualsNoCase(const std::wstring& a, const std::wstring& b)
{
    const std::wstring x = Trim(a), y = Trim(b);
    if (x.size() != y.size()) return false;
    for (std::size_t i = 0; i < x.size(); i++)
        if (AsciiLower(x[i]) != AsciiLower(y[i])) return false;
    return true;
}

inline bool ContainsNoCase(const std::wstring& text, const std::wstring& part)
{
    if (part.empty()) return true;
    if (text.size() < part.size()) return false;
    for (std::size_t i = 0; i + part.size() <= text.size(); i++)
    {
        bool same = true;
        for (std::size_t j = 0; j < part.size() && same; j++) same = AsciiLower(text[i + j]) == AsciiLower(part[j]);
        if (same) return true;
    }
    return false;
}

inline Selection Select(const std::vector<DeviceEntry>& entries, const std::wstring& ourClsid, const std::wstring& ourName)
{
    Selection result;
    result.roles.assign(entries.size(), Role::Unrelated);
    for (std::size_t i = 0; i < entries.size(); i++)
    {
        const DeviceEntry& e = entries[i];
        const int index = static_cast<int>(i);
        if (!e.clsid.empty() && EqualsNoCase(e.clsid, ourClsid))
        {
            result.roles[i] = Role::Current;
            result.currentCount++;
            if (result.currentIndex < 0)
            {
                result.currentIndex = index;
                result.currentNameMatches = (e.name == ourName);
            }
        }
        else if (e.name == ourName)
        {
            if (e.clsid.empty()) { result.roles[i] = Role::NameOnlyNoClsid; result.nameOnlyNoClsid.push_back(index); }
            else { result.roles[i] = Role::LegacyDuplicate; result.legacyDuplicates.push_back(index); }
        }
        else if (!e.clsid.empty() && ContainsNoCase(e.name, L"IDCam"))
        {
            result.roles[i] = Role::LegacyOther;
            result.legacyOther.push_back(index);
        }
    }
    return result;
}

}  // namespace idcam::diag
