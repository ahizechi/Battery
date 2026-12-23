// Geist (Vercel, SIL Open Font License; installer\THIRD_PARTY_NOTICES.txt), the typeface of the strip and the panel.
// res\Geist-Variable.ttf is unpacked from Glide's Geist-Variable.woff2 and built into the exe; DirectWrite reads it
// in place, privately to this process. The variable font's named instances become one family, "Geist", so a weight
// is asked for by number.
#pragma once

#include <windows.h>
#include <dwrite_3.h>

namespace geist {

// The font data is never freed (the exe's own resource), so this owner keeps nothing alive.
struct StaticOwner : IUnknown {
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** p) override {
        *p = id == __uuidof(IUnknown) ? this : nullptr;
        return *p ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
};
inline StaticOwner g_owner;

inline bool Resource(const void*& data, DWORD& size) {
    HRSRC r = FindResourceW(nullptr, L"GEIST", MAKEINTRESOURCEW(10));  // RT_RCDATA, wide in every build
    HGLOBAL res = r ? LoadResource(nullptr, r) : nullptr;
    data = res ? LockResource(res) : nullptr;
    size = data ? SizeofResource(nullptr, r) : 0;
    return data != nullptr;
}

// The font as a collection, or null. `loader` is registered with the factory: a caller that is done with the font
// unregisters it, and releases it either way.
inline IDWriteFontCollection1* Collection(IDWriteFactory5* dw, const void* data, DWORD size, IDWriteInMemoryFontFileLoader*& loader) {
    IDWriteFontFile* file = nullptr;
    IDWriteFontSetBuilder1* builder = nullptr;
    IDWriteFontSet* set = nullptr;
    IDWriteFontCollection1* made = nullptr;
    if (SUCCEEDED(dw->CreateInMemoryFontFileLoader(&loader)) && SUCCEEDED(dw->RegisterFontFileLoader(loader)) &&
        SUCCEEDED(loader->CreateInMemoryFontFileReference(dw, data, size, &g_owner, &file)) &&
        SUCCEEDED(dw->CreateFontSetBuilder(&builder)) && SUCCEEDED(builder->AddFontFile(file)) &&
        SUCCEEDED(builder->CreateFontSet(&set)))
        dw->CreateFontCollectionFromFontSet(set, &made);
    if (set) set->Release();
    if (builder) builder->Release();
    if (file) file->Release();
    return made;
}

}  // namespace geist
