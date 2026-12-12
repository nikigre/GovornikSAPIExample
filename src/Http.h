// Tiny WinHTTP helpers for talking to the Govornik TTS server (s1.govornik.eu).
// Kept deliberately small so the example stays readable.
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>
#include <vector>

// GET https://s1.govornik.eu<path>  ->  body text (UTF-8 decoded to bytes in
// `out`). Returns false on any error or non-200 status.
bool GovornikGet(const std::wstring& path, std::string& out);

// POST a synthesis request (text + voice) and return the WAV bytes.
// Most Govornik voices return 16 kHz mono 16-bit PCM, but not all: some come
// back at 22.05 or 44.1 kHz - so always look at the WAV header.
bool GovornikSynth(const std::wstring& text, const std::wstring& voice,
                   std::vector<BYTE>& wavOut);

// Decodes a 16-bit PCM WAV into 16 kHz mono samples - the format the engine
// promises SAPI in GetOutputFormat. Other rates are resampled, stereo is
// mixed down. Returns false if it isn't a 16-bit PCM WAV.
bool WavToPcm16k(const std::vector<BYTE>& wav, std::vector<short>& pcm);
