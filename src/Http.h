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
// Govornik returns 16 kHz / 16-bit / mono PCM WAV.
bool GovornikSynth(const std::wstring& text, const std::wstring& voice,
                   std::vector<BYTE>& wavOut);

// Point `pcm`/`len` at the "data" chunk (raw PCM) inside a WAVE buffer.
bool ExtractWavePcm(const std::vector<BYTE>& wav, const BYTE** pcm, size_t* len);
