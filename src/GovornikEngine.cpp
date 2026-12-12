// GovornikTTS.dll - a minimal SAPI 5 text-to-speech ENGINE.
//
// A SAPI voice is just an in-process COM object that implements two interfaces:
//   * ISpTTSEngine      - SAPI calls Speak() to turn text into audio samples
//   * ISpObjectWithToken - SAPI hands us our "voice token" (registry config)
//
// When an app speaks with our voice, SAPI:
//   1. creates this object (via the class factory below),
//   2. calls SetObjectToken() so we can read which Govornik voice to use,
//   3. calls GetOutputFormat() to learn our audio format,
//   4. calls Speak() with the (already XML-parsed) text fragments.
// We fetch audio from Govornik and write the PCM samples to the "site" SAPI
// gives us. That's the whole engine.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <sapi.h>
#include <sapiddk.h>   // ISpTTSEngine lives here (Windows SDK)
#include <new>
#include "Http.h"

// This sample's own CLSID (distinct from any real product so it won't collide).
// {D1923D82-02FE-4CDE-9C45-9EF2C0240CC9}
static const CLSID CLSID_GovornikSample =
    { 0xd1923d82, 0x02fe, 0x4cde, { 0x9c, 0x45, 0x9e, 0xf2, 0xc0, 0x24, 0x0c, 0xc9 } };

static HMODULE       g_hModule = nullptr;
static volatile LONG g_cObjects = 0;   // live engine objects
static volatile LONG g_cLocks = 0;     // IClassFactory::LockServer count

// -------------------------------------------------------------- the engine
class CEngine : public ISpTTSEngine, public ISpObjectWithToken
{
    LONG            m_cRef = 1;
    ISpObjectToken* m_pToken = nullptr;
public:
    CEngine() { InterlockedIncrement(&g_cObjects); }
    ~CEngine() { if (m_pToken) m_pToken->Release(); InterlockedDecrement(&g_cObjects); }

    // --- IUnknown: the base of every COM object. QueryInterface hands out the
    //     interfaces we implement; AddRef/Release are reference counting (the
    //     object deletes itself when the count hits zero). ---
    STDMETHOD(QueryInterface)(REFIID riid, void** ppv) override
    {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_ISpTTSEngine)
            *ppv = static_cast<ISpTTSEngine*>(this);
        else if (riid == IID_ISpObjectWithToken)
            *ppv = static_cast<ISpObjectWithToken*>(this);
        else { *ppv = nullptr; return E_NOINTERFACE; }
        AddRef();
        return S_OK;
    }
    STDMETHOD_(ULONG, AddRef)() override { return InterlockedIncrement(&m_cRef); }
    STDMETHOD_(ULONG, Release)() override
    {
        LONG c = InterlockedDecrement(&m_cRef);
        if (!c) delete this;
        return c;
    }

    // --- ISpObjectWithToken: SAPI gives us our voice token (registry config) ---
    STDMETHOD(SetObjectToken)(ISpObjectToken* p) override
    {
        if (!p) return E_INVALIDARG;
        if (m_pToken) m_pToken->Release();
        m_pToken = p; m_pToken->AddRef();
        return S_OK;
    }
    STDMETHOD(GetObjectToken)(ISpObjectToken** pp) override
    {
        if (!pp) return E_POINTER;
        *pp = m_pToken;
        if (m_pToken) m_pToken->AddRef();
        return m_pToken ? S_OK : S_FALSE;
    }

    // --- ISpTTSEngine ---

    // Tell SAPI our audio format: 16 kHz, 16-bit, mono PCM (what most Govornik
    // voices return; Speak converts the others). SAPI resamples to the output
    // device for us. (The two ignored
    // arguments are the format the host would *prefer* - we don't care and
    // always return our own; SAPI adapts.)
    STDMETHOD(GetOutputFormat)(const GUID*, const WAVEFORMATEX*,
                               GUID* pFmtId, WAVEFORMATEX** ppCoMemWfx) override
    {
        if (!pFmtId || !ppCoMemWfx) return E_POINTER;
        WAVEFORMATEX* wfx = (WAVEFORMATEX*)CoTaskMemAlloc(sizeof(WAVEFORMATEX));
        if (!wfx) return E_OUTOFMEMORY;
        wfx->wFormatTag = WAVE_FORMAT_PCM;
        wfx->nChannels = 1;
        wfx->nSamplesPerSec = 16000;
        wfx->wBitsPerSample = 16;
        wfx->nBlockAlign = 2;
        wfx->nAvgBytesPerSec = 16000 * 2;
        wfx->cbSize = 0;
        *pFmtId = SPDFID_WaveFormatEx;
        *ppCoMemWfx = wfx;
        return S_OK;
    }

    // The core: turn the text fragments into audio.
    STDMETHOD(Speak)(DWORD, REFGUID, const WAVEFORMATEX*,
                     const SPVTEXTFRAG* pFrags, ISpTTSEngineSite* site) override
    {
        if (!site) return E_POINTER;

        // Which Govornik voice? Read it from our token (the registrar wrote it).
        std::wstring voice = L"lars";
        if (m_pToken)
        {
            LPWSTR psz = nullptr;
            if (SUCCEEDED(m_pToken->GetStringValue(L"GovornikVoice", &psz)) && psz)
            {
                voice = psz;
                CoTaskMemFree(psz);
            }
        }

        // SAPI has already parsed any XML/SSML: we just get plain text runs.
        for (const SPVTEXTFRAG* f = pFrags; f; f = f->pNext)
        {
            if (site->GetActions() & SPVES_ABORT) break;      // host asked to stop
            if (!f->pTextStart || f->ulTextLen == 0) continue; // skip non-text
            // Not every fragment is speech: for a bookmark (<bookmark>/<mark>)
            // the text is the bookmark's *name*, and silence has nothing to
            // say. Skip both, or the voice would read bookmark names aloud.
            if (f->State.eAction == SPVA_Bookmark ||
                f->State.eAction == SPVA_Silence) continue;

            std::wstring text(f->pTextStart, f->ulTextLen);

            std::vector<BYTE> wav;
            if (!GovornikSynth(text, voice, wav)) continue;    // network error -> skip

            // Decode to the format we promised SAPI in GetOutputFormat. SAPI
            // trusts that promise: audio at any other rate would play too
            // slow or too fast.
            std::vector<short> pcm;
            if (!WavToPcm16k(wav, pcm)) continue;
            const BYTE* bytes = (const BYTE*)pcm.data();
            const size_t len = pcm.size() * sizeof(short);

            // Hand the PCM to SAPI in small chunks, honoring an abort request.
            const size_t CHUNK = 4096;
            for (size_t off = 0; off < len; off += CHUNK)
            {
                if (site->GetActions() & SPVES_ABORT) return S_OK;
                ULONG n = (ULONG)((len - off < CHUNK) ? (len - off) : CHUNK);
                ULONG written = 0;
                if (FAILED(site->Write(bytes + off, n, &written))) return E_FAIL;
            }
        }
        return S_OK;
    }
};

// ------------------------------------------------------------- class factory
// COM's standard "how do I make one of these?" object. SAPI asks our DLL for
// the factory (DllGetClassObject), then calls CreateInstance() to get a CEngine.
class CFactory : public IClassFactory
{
    LONG m_cRef = 1;
public:
    STDMETHOD(QueryInterface)(REFIID riid, void** ppv) override
    {
        if (riid == IID_IUnknown || riid == IID_IClassFactory)
        { *ppv = static_cast<IClassFactory*>(this); AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() override { return InterlockedIncrement(&m_cRef); }
    STDMETHOD_(ULONG, Release)() override
    { LONG c = InterlockedDecrement(&m_cRef); if (!c) delete this; return c; }

    STDMETHOD(CreateInstance)(IUnknown* outer, REFIID riid, void** ppv) override
    {
        if (outer) return CLASS_E_NOAGGREGATION;
        CEngine* e = new (std::nothrow) CEngine();
        if (!e) return E_OUTOFMEMORY;
        HRESULT hr = e->QueryInterface(riid, ppv);
        e->Release();
        return hr;
    }
    // A client can pin the DLL in memory while it holds no objects.
    STDMETHOD(LockServer)(BOOL lock) override
    {
        if (lock) InterlockedIncrement(&g_cLocks); else InterlockedDecrement(&g_cLocks);
        return S_OK;
    }
};

// ------------------------------------------------------------- DLL exports
// (Registration is done by GovornikRegister.exe writing the registry directly,
//  so this DLL only needs the two COM entry points.)
STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv)
{
    if (rclsid != CLSID_GovornikSample) return CLASS_E_CLASSNOTAVAILABLE;
    CFactory* f = new (std::nothrow) CFactory();
    if (!f) return E_OUTOFMEMORY;
    HRESULT hr = f->QueryInterface(riid, ppv);
    f->Release();
    return hr;
}

STDAPI DllCanUnloadNow()
{
    return (g_cObjects == 0 && g_cLocks == 0) ? S_OK : S_FALSE;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) { g_hModule = h; DisableThreadLibraryCalls(h); }
    return TRUE;
}
