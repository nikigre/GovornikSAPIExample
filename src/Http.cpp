#include "Http.h"
#include <winhttp.h>
#include <mmsystem.h>   // WAVE_FORMAT_PCM
#include <cmath>
#pragma comment(lib, "winhttp.lib")

// The one Govornik server this sample uses.
static const wchar_t* kGovornikHost = L"s1.govornik.eu";

// Fixed project identifier the API expects. Register your own free "source" at
// https://govornik.eu/prijava-projekta/ for real projects.
static const char* kSource = "sapi-example";

namespace {

struct WHandle
{
    HINTERNET h = nullptr;
    ~WHandle() { if (h) WinHttpCloseHandle(h); }
    operator HINTERNET() const { return h; }
};

// UTF-8 percent-encoding for x-www-form-urlencoded values.
std::string UrlEncode(const std::wstring& w)
{
    int need = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(),
                                   nullptr, 0, nullptr, nullptr);
    std::string s(need, '\0');
    if (need)
        WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], need,
                            nullptr, nullptr);
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s)
    {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')
            out.push_back((char)c);
        else { out.push_back('%'); out.push_back(hex[c >> 4]); out.push_back(hex[c & 15]); }
    }
    return out;
}

// Shared request core. method = L"GET" or L"POST"; for POST, `body` is the form.
bool Request(const wchar_t* method, const std::wstring& path,
             const std::string& body, std::vector<BYTE>& out)
{
    out.clear();
    WHandle s, c, r;
    s.h = WinHttpOpen(L"GovornikSAPIExample/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return false;
    WinHttpSetTimeouts(s, 15000, 15000, 30000, 60000);

    c.h = WinHttpConnect(s, kGovornikHost, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!c) return false;

    r.h = WinHttpOpenRequest(c, method, path.c_str(), nullptr, WINHTTP_NO_REFERER,
                             WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!r) return false;

    const wchar_t* hdr = body.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS
        : L"Content-Type: application/x-www-form-urlencoded";
    if (!WinHttpSendRequest(r, hdr, hdr ? (DWORD)-1L : 0,
                            (LPVOID)(body.empty() ? nullptr : body.data()),
                            (DWORD)body.size(), (DWORD)body.size(), 0))
        return false;
    if (!WinHttpReceiveResponse(r, nullptr)) return false;

    DWORD status = 0, len = sizeof(status);
    WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &len,
                        WINHTTP_NO_HEADER_INDEX);
    if (status != 200) return false;

    for (;;)
    {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(r, &avail)) return false;
        if (!avail) break;
        size_t old = out.size();
        out.resize(old + avail);
        DWORD read = 0;
        if (!WinHttpReadData(r, out.data() + old, avail, &read)) return false;
        out.resize(old + read);
        if (!read) break;
    }
    return !out.empty();
}

} // namespace

bool GovornikGet(const std::wstring& path, std::string& out)
{
    std::vector<BYTE> bytes;
    if (!Request(L"GET", path, std::string(), bytes)) return false;
    out.assign((const char*)bytes.data(), bytes.size());
    return true;
}

bool GovornikSynth(const std::wstring& text, const std::wstring& voice,
                   std::vector<BYTE>& wavOut)
{
    std::string body = "text=" + UrlEncode(text) +
                       "&voice=" + UrlEncode(voice) +
                       "&source=" + std::string(kSource) +
                       "&format=wav";
    return Request(L"POST", L"/", body, wavOut);
}

// Resamples mono audio with a windowed-sinc filter. When downsampling it
// also low-pass filters at the new Nyquist frequency, so 44.1 kHz input
// doesn't fold high frequencies back as hiss.
static std::vector<short> Resample(const std::vector<float>& in, double inRate, double outRate)
{
    const double pi = 3.14159265358979323846;
    const double ratio = outRate / inRate;
    const double cutoff = (ratio < 1.0 ? ratio : 1.0) * 0.95;   // fraction of input Nyquist
    const double half = 16.0 / cutoff;                           // kernel half-width (input samples)
    std::vector<short> out((size_t)(in.size() * ratio));
    for (size_t i = 0; i < out.size(); ++i)
    {
        const double t = i / ratio;                              // position in the input
        double acc = 0, wsum = 0;
        for (long long k = (long long)ceil(t - half); k <= (long long)floor(t + half); ++k)
        {
            if (k < 0 || k >= (long long)in.size()) continue;
            const double x = k - t, sx = cutoff * x;
            const double sinc = sx == 0 ? 1.0 : sin(pi * sx) / (pi * sx);
            const double w = 0.42 + 0.5 * cos(pi * x / half) + 0.08 * cos(2 * pi * x / half); // Blackman
            acc += in[(size_t)k] * sinc * w;
            wsum += sinc * w;
        }
        const double v = wsum != 0 ? acc / wsum : 0;
        out[i] = (short)(v > 32767 ? 32767 : v < -32768 ? -32768 : lround(v));
    }
    return out;
}

bool WavToPcm16k(const std::vector<BYTE>& wav, std::vector<short>& pcm)
{
    pcm.clear();
    const BYTE* p = wav.data();
    size_t n = wav.size();
    if (n < 12 || memcmp(p, "RIFF", 4) || memcmp(p + 8, "WAVE", 4)) return false;

    // Walk the chunks: "fmt " says what the samples are, "data" holds them.
    WORD tag = WAVE_FORMAT_PCM, channels = 1, bits = 16;
    DWORD rate = 16000;
    size_t off = 12;
    while (off + 8 <= n)
    {
        DWORD chunk;
        memcpy(&chunk, p + off + 4, 4);
        size_t dataOff = off + 8;
        size_t take = (chunk <= n - dataOff) ? chunk : (n - dataOff);
        if (!memcmp(p + off, "fmt ", 4) && take >= 16)
        {
            memcpy(&tag, p + dataOff, 2);
            memcpy(&channels, p + dataOff + 2, 2);
            memcpy(&rate, p + dataOff + 4, 4);
            memcpy(&bits, p + dataOff + 14, 2);
        }
        else if (!memcmp(p + off, "data", 4))
        {
            if ((tag != WAVE_FORMAT_PCM && tag != 0xFFFE) || bits != 16 || !channels || !rate)
                return false;
            const short* s = (const short*)(p + dataOff);
            const size_t frames = take / 2 / channels;

            // Mix down to mono.
            std::vector<float> mono(frames);
            for (size_t f = 0; f < frames; ++f)
            {
                int sum = 0;
                for (WORD c = 0; c < channels; ++c) sum += s[f * channels + c];
                mono[f] = (float)sum / channels;
            }

            if (rate == 16000)
                for (float v : mono) pcm.push_back((short)lroundf(v));
            else
                pcm = Resample(mono, rate, 16000);
            return !pcm.empty();
        }
        off = dataOff + take + (take & 1); // chunks are word-aligned
    }
    return false;
}
