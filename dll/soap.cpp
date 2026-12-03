// Soap: relaxing soap-cutting clips in the top left corner, over loading screens and/or battles (Shift+F5).
// The clips are the player's own files in binaries\x64\soap (mp4, mov, wmv, m4v), decoded with Media Foundation
// (video as NV12, scaled down and turned into BGRA here) and their sound played through XAudio2 2.9 - both part of Windows.
// Only this PC sees and hears them: nothing reaches the game's simulation, the match or other players.
#include <windows.h>
#include <initguid.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <xaudio2.h>
#include <shellapi.h>
#include <stdio.h>
#include <string>
#include <vector>
#include <algorithm>
#include "goh_replay.h"

SoapCtl g_soap;

static char g_dir[MAX_PATH];
static volatile LONG g_in_game;          // a battle or a replay runs (worker thread)
static volatile LONG g_loading;          // the game is on a loading screen (from the frame rate, ui thread)
static volatile LONG g_files_dirty = 1;  // read the folder again

// ---- the folder ----------------------------------------------------------------------------------------------------
static std::vector<std::wstring> g_files;
static size_t g_next_file;
static unsigned g_rng = 0x2545f491u;
static unsigned rnd() { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5; return g_rng; }

extern "C" int soap_join_parts(const wchar_t *dir);   // soap_join.c

static void soap_folder(wchar_t *out, size_t n) {
    wchar_t dir[MAX_PATH];
    MultiByteToWideChar(CP_ACP, 0, g_dir, -1, dir, MAX_PATH);
    _snwprintf(out, n, L"%lssoap", dir);
    out[n - 1] = 0;
}

static void read_folder() {
    wchar_t dir[MAX_PATH], pat[MAX_PATH];
    soap_folder(dir, MAX_PATH);
    CreateDirectoryW(dir, nullptr);
    g_files.clear();
    static const wchar_t *EXT[] = {L".mp4", L".mov", L".m4v", L".wmv", L".avi", L".mkv", L".webm"};
    _snwprintf(pat, MAX_PATH, L"%ls\\*", dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            const wchar_t *dot = wcsrchr(fd.cFileName, L'.');
            if (!dot) continue;
            for (const wchar_t *e : EXT) if (!_wcsicmp(dot, e)) { g_files.push_back(std::wstring(dir) + L"\\" + fd.cFileName); break; }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    for (size_t i = g_files.size(); i > 1; i--) std::swap(g_files[i - 1], g_files[rnd() % i]);   // a new order each time
    g_next_file = 0;
    g_soap.files = (int)g_files.size();
}

// ---- the picture the ui thread takes ---------------------------------------------------------------------------------
static SRWLOCK g_pic_lock = SRWLOCK_INIT;
static std::vector<uint32_t> g_pic;      // BGRA, top row first
static int g_pic_w, g_pic_h;
static LONG g_pic_seq;

extern "C" int soap_picture(uint32_t *out, int cap, int *w, int *h, LONG *seq) {
    AcquireSRWLockShared(&g_pic_lock);
    int got = 0;
    if (g_pic_seq != *seq && g_pic_w > 0 && g_pic_w * g_pic_h <= cap) {
        memcpy(out, g_pic.data(), (size_t)g_pic_w * g_pic_h * 4);
        *w = g_pic_w; *h = g_pic_h; *seq = g_pic_seq;
        got = 1;
    }
    ReleaseSRWLockShared(&g_pic_lock);
    return got;
}

// ---- one clip: a video reader and a sound reader on the same file ----------------------------------------------------
static IXAudio2 *g_xa;
static IXAudio2MasteringVoice *g_master;

struct Clip {
    IMFSourceReader *vr = nullptr, *ar = nullptr;
    IXAudio2SourceVoice *v = nullptr;
    std::vector<BYTE> abuf[4];
    int anext = 0, arate = 0, ablock = 0;
    bool aeof = true, veof = true;
    UINT32 fw = 0, fh = 0;               // decoded frame (may be padded, e.g. 1088 for 1080)
    UINT32 cx = 0, cy = 0, cw = 0, ch = 0;   // the part that is the picture
    LONG pitch = 0;
    IMFSample *due = nullptr;            // the next frame, not yet time to show it
    LONGLONG due_t = 0, first_t = 0;     // first_t: the clip's own start time (not always 0)
    LARGE_INTEGER t0;                    // when the clip began
    std::string name;

    bool video_type() {
        IMFMediaType *cur = nullptr;
        if (FAILED(vr->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &cur))) return false;
        MFGetAttributeSize(cur, MF_MT_FRAME_SIZE, &fw, &fh);
        cx = cy = 0; cw = fw; ch = fh;
        MFVideoArea area;
        if (SUCCEEDED(cur->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8 *)&area, sizeof area, nullptr)) && area.Area.cx > 0 && area.Area.cy > 0) {
            cx = (UINT32)area.OffsetX.value; cy = (UINT32)area.OffsetY.value; cw = (UINT32)area.Area.cx; ch = (UINT32)area.Area.cy;
        }
        UINT32 stride = 0;
        pitch = SUCCEEDED(cur->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride)) ? (LONG)stride : (LONG)fw;
        cur->Release();
        return fw > 0 && fh > 0 && cx + cw <= fw && cy + ch <= fh;
    }

    bool open(const std::wstring &path) {
        close();
        IMFAttributes *at = nullptr;
        MFCreateAttributes(&at, 1);
        if (at) at->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
        HRESULT hr = MFCreateSourceReaderFromURL(path.c_str(), at, &vr);
        if (at) at->Release();
        if (FAILED(hr)) { vr = nullptr; return false; }
        vr->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
        vr->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);
        IMFMediaType *mt = nullptr;
        MFCreateMediaType(&mt);
        mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        mt->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        hr = vr->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, mt);
        mt->Release();
        if (FAILED(hr) || !video_type()) { close(); return false; }
        veof = false;
        first_t = -1;                    // taken from the first frame: a clip cut from a longer one may begin at 1.3 s
        open_sound(path);
        char n[MAX_PATH];
        const wchar_t *slash = wcsrchr(path.c_str(), L'\\');
        WideCharToMultiByte(CP_UTF8, 0, slash ? slash + 1 : path.c_str(), -1, n, sizeof n, nullptr, nullptr);
        name = n;
        QueryPerformanceCounter(&t0);
        return true;
    }

    void open_sound(const std::wstring &path) {
        aeof = true;
        if (!g_xa || FAILED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &ar))) { ar = nullptr; return; }
        ar->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
        if (FAILED(ar->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE))) { ar->Release(); ar = nullptr; return; }
        IMFMediaType *mt = nullptr;
        MFCreateMediaType(&mt);
        mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        mt->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        mt->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        HRESULT hr = ar->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, mt);
        mt->Release();
        IMFMediaType *cur = nullptr;
        if (FAILED(hr) || FAILED(ar->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, &cur))) { ar->Release(); ar = nullptr; return; }
        UINT32 chn = 0, hz = 0;
        cur->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &chn);
        cur->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &hz);
        cur->Release();
        WAVEFORMATEX wf = {};
        wf.wFormatTag = WAVE_FORMAT_PCM;
        wf.nChannels = (WORD)chn;
        wf.nSamplesPerSec = hz;
        wf.wBitsPerSample = 16;
        wf.nBlockAlign = (WORD)(chn * 2);
        wf.nAvgBytesPerSec = hz * wf.nBlockAlign;
        if (!chn || !hz || FAILED(g_xa->CreateSourceVoice(&v, &wf))) { v = nullptr; ar->Release(); ar = nullptr; return; }
        arate = (int)hz;
        ablock = wf.nBlockAlign;
        aeof = false;
        anext = 0;
        v->SetVolume(g_soap.muted ? 0.f : g_soap.volume);
        feed();
        v->Start(0);
    }

    void close() {
        if (v) { v->DestroyVoice(); v = nullptr; }
        if (ar) { ar->Release(); ar = nullptr; }
        if (vr) { vr->Release(); vr = nullptr; }
        if (due) { due->Release(); due = nullptr; }
        for (auto &b : abuf) { b.clear(); b.shrink_to_fit(); }
        aeof = veof = true;
        name.clear();
    }

    bool on() const { return vr != nullptr; }

    // ~1.5 s of sound queued, like the music decks
    void feed() {
        if (!v || aeof) return;
        XAUDIO2_VOICE_STATE st;
        v->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        UINT32 queued = st.BuffersQueued;
        while (queued < 3 && !aeof) {
            auto &b = abuf[anext];
            b.clear();
            size_t want = (size_t)arate * ablock / 2;
            for (int empty = 0; b.size() < want && empty < 64;) {
                DWORD flags = 0;
                IMFSample *s = nullptr;
                HRESULT hr = ar->ReadSample((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr, &flags, nullptr, &s);
                if (FAILED(hr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) { if (s) s->Release(); aeof = true; break; }
                if (!s) { empty++; continue; }
                IMFMediaBuffer *mb = nullptr;
                if (SUCCEEDED(s->ConvertToContiguousBuffer(&mb))) {
                    BYTE *p = nullptr;
                    DWORD n = 0;
                    if (SUCCEEDED(mb->Lock(&p, nullptr, &n))) { b.insert(b.end(), p, p + n); mb->Unlock(); }
                    mb->Release();
                }
                s->Release();
            }
            if (b.empty()) break;
            XAUDIO2_BUFFER xb = {};
            xb.AudioBytes = (UINT32)b.size();
            xb.pAudioData = b.data();
            if (aeof) xb.Flags = XAUDIO2_END_OF_STREAM;
            if (FAILED(v->SubmitSourceBuffer(&xb))) { aeof = true; break; }
            anext = (anext + 1) % 4;
            queued++;
        }
    }

    bool sound_done() {
        if (!v) return true;
        XAUDIO2_VOICE_STATE st;
        v->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        return aeof && st.BuffersQueued == 0;
    }

    LONGLONG clock_100ns() {
        LARGE_INTEGER now, f;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&f);
        return (LONGLONG)((now.QuadPart - t0.QuadPart) * 1e7 / f.QuadPart);
    }

    // NV12 -> BGRA, scaled down by a whole step so a phone clip (1080x1920) costs little; the GPU scales the rest
    void show(IMFSample *s) {
        IMFMediaBuffer *mb = nullptr;
        if (FAILED(s->GetBufferByIndex(0, &mb))) return;
        BYTE *p = nullptr;
        LONG lp = pitch;
        IMF2DBuffer *b2 = nullptr;
        bool locked2d = SUCCEEDED(mb->QueryInterface(IID_PPV_ARGS(&b2))) && SUCCEEDED(b2->Lock2D(&p, &lp));
        DWORD len = 0;
        if (!locked2d && FAILED(mb->Lock(&p, nullptr, &len))) { if (b2) b2->Release(); mb->Release(); return; }
        if (lp <= 0) lp = (LONG)fw;
        DWORD cur = 0, maxl = 0;
        mb->GetCurrentLength(&cur);
        mb->GetMaxLength(&maxl);
        static int told;
        if (!told++) rc_log("soap: frame %ux%u, picture %u,%u %ux%u, pitch %ld, 2d %d, buffer %lu/%lu", fw, fh, cx, cy, cw, ch, lp, locked2d, cur, maxl);
        int step = (int)std::max(1u, std::max(cw, ch) / 720);
        int w = (int)cw / step, h = (int)ch / step;
        const BYTE *Y = p, *UV = p + (size_t)lp * fh;
        AcquireSRWLockExclusive(&g_pic_lock);
        g_pic.resize((size_t)w * h);
        for (int y = 0; y < h; y++) {
            int sy = (int)cy + y * step;
            const BYTE *yr = Y + (size_t)sy * lp, *uvr = UV + (size_t)(sy / 2) * lp;
            uint32_t *o = g_pic.data() + (size_t)y * w;
            for (int x = 0; x < w; x++) {
                int sx = (int)cx + x * step;
                int c = 298 * (yr[sx] - 16), d = uvr[sx & ~1] - 128, e = uvr[(sx & ~1) + 1] - 128;   // BT.709, studio range
                int r = (c + 459 * e + 128) >> 8, g = (c - 55 * d - 136 * e + 128) >> 8, bl = (c + 541 * d + 128) >> 8;
                r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; bl = bl < 0 ? 0 : bl > 255 ? 255 : bl;
                o[x] = 0xff000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)bl;
            }
        }
        g_pic_w = w; g_pic_h = h;
        g_pic_seq++;
        ReleaseSRWLockExclusive(&g_pic_lock);
        if (locked2d) b2->Unlock2D(); else mb->Unlock();
        if (b2) b2->Release();
        mb->Release();
    }

    // shows the latest frame that is due now; the ones before it, too late, are only decoded
    void video_step() {
        LONGLONG now = clock_100ns();
        IMFSample *pick = nullptr;
        for (int n = 0; n < 16 && !veof; n++) {
            if (!due) {
                DWORD flags = 0;
                LONGLONG t = 0;
                HRESULT hr = vr->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, &t, &due);
                if (FAILED(hr) || (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR))) { if (due) { due->Release(); due = nullptr; } veof = true; break; }
                if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) && !video_type()) { if (due) { due->Release(); due = nullptr; } veof = true; break; }
                if (!due) continue;
                if (first_t < 0) first_t = t > 0 && t < 30000000 ? t : 0;
                due_t = t - first_t;
            }
            if (due_t > now) break;                         // not yet
            if (pick) pick->Release();
            pick = due;
            due = nullptr;
        }
        if (pick) { show(pick); pick->Release(); }
    }

    bool finished() { return veof && !due && sound_done(); }
};

static Clip g_clip;

static bool next_clip() {
    if (InterlockedExchange(&g_files_dirty, 0)) read_folder();
    for (size_t tries = 0; tries < g_files.size(); tries++) {
        const std::wstring &f = g_files[g_next_file++ % g_files.size()];
        if (g_clip.open(f)) {
            rc_log("soap: %s", g_clip.name.c_str());
            return true;
        }
        char n[MAX_PATH];
        WideCharToMultiByte(CP_UTF8, 0, f.c_str(), -1, n, sizeof n, nullptr, nullptr);
        rc_log("soap: %s does not open (codec?)", n);
    }
    return false;
}

static bool wanted() {
    if (g_in_game) return g_soap.in_game != 0;
    return g_soap.loading && g_loading;
}

static DWORD WINAPI soap_thread(LPVOID) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    {   // clips kept in git as parts (soap_join.c): joined once, here, before the folder is read again
        wchar_t dir[MAX_PATH];
        soap_folder(dir, MAX_PATH);
        if (soap_join_parts(dir)) InterlockedExchange(&g_files_dirty, 1);
    }
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) { rc_log("soap: Media Foundation unavailable"); return 0; }
    HMODULE xa = LoadLibraryA("xaudio2_9.dll");
    auto create = xa ? (HRESULT(WINAPI *)(IXAudio2 **, UINT32, XAUDIO2_PROCESSOR))GetProcAddress(xa, "XAudio2Create") : nullptr;
    if (!create || FAILED(create(&g_xa, 0, XAUDIO2_DEFAULT_PROCESSOR)) ||
        FAILED(g_xa->CreateMasteringVoice(&g_master, XAUDIO2_DEFAULT_CHANNELS, XAUDIO2_DEFAULT_SAMPLERATE, 0, nullptr, nullptr, AudioCategory_GameMedia))) {
        rc_log("soap: XAudio2 unavailable, clips play without sound");
        g_xa = nullptr;
    }
    g_rng ^= GetTickCount();
    DWORD idle_since = 0;
    for (;;) {
        bool want = wanted();
        g_soap.playing = want && g_clip.on();
        if (!g_clip.on() && InterlockedExchange(&g_files_dirty, 0)) read_folder();   // RESCAN shows the count at once, in the menu too
        if (!want) {
            // a short gap (loading -> battle start) keeps the clip; a longer one ends it
            if (g_clip.on()) {
                if (g_clip.v) g_clip.v->SetVolume(0);
                if (!idle_since) idle_since = GetTickCount();
                if (GetTickCount() - idle_since > 3000) {
                    g_clip.close();
                    AcquireSRWLockExclusive(&g_pic_lock); g_pic_w = g_pic_h = 0; g_pic_seq++; ReleaseSRWLockExclusive(&g_pic_lock);
                }
            }
            Sleep(50);
            continue;
        }
        idle_since = 0;
        if (!g_clip.on() || g_clip.finished()) {
            if (!next_clip()) { g_clip.close(); Sleep(500); continue; }
        }
        if (g_clip.v) g_clip.v->SetVolume(g_soap.muted ? 0.f : std::max(0.f, std::min(1.f, (float)g_soap.volume)));
        lstrcpynA(g_soap.now, g_clip.name.c_str(), sizeof g_soap.now);
        g_clip.feed();
        g_clip.video_step();
        if (g_soap.skip) { g_soap.skip = 0; g_clip.close(); }
        Sleep(5);
    }
}

// ---- interface for the rest of the DLL ----------------------------------------------------------------------------------
static void ini_path(char *ini) { snprintf(ini, MAX_PATH, "%sgoh_soap.ini", g_dir); }

extern "C" void soap_start(const char *dir) {
    lstrcpynA(g_dir, dir, MAX_PATH);
    char ini[MAX_PATH];
    ini_path(ini);
    g_soap.loading = GetPrivateProfileIntA("soap", "loading", 0, ini);
    g_soap.in_game = GetPrivateProfileIntA("soap", "game", 0, ini);
    g_soap.muted = GetPrivateProfileIntA("soap", "muted", 0, ini);
    g_soap.volume = GetPrivateProfileIntA("soap", "volume", 60, ini) / 100.f;
    g_soap.size = GetPrivateProfileIntA("soap", "size", 34, ini) / 100.f;
    g_soap.corner = GetPrivateProfileIntA("soap", "corner", 0, ini) & 3;
    read_folder();
    InterlockedExchange(&g_files_dirty, 0);
    CloseHandle(CreateThread(nullptr, 0, soap_thread, nullptr, 0, nullptr));
}

extern "C" void soap_save(void) {
    char ini[MAX_PATH], v[16];
    ini_path(ini);
    WritePrivateProfileStringA("soap", "loading", g_soap.loading ? "1" : "0", ini);
    WritePrivateProfileStringA("soap", "game", g_soap.in_game ? "1" : "0", ini);
    WritePrivateProfileStringA("soap", "muted", g_soap.muted ? "1" : "0", ini);
    snprintf(v, sizeof v, "%d", (int)(g_soap.volume * 100 + .5f));
    WritePrivateProfileStringA("soap", "volume", v, ini);
    snprintf(v, sizeof v, "%d", (int)(g_soap.size * 100 + .5f));
    WritePrivateProfileStringA("soap", "size", v, ini);
    snprintf(v, sizeof v, "%d", g_soap.corner & 3);
    WritePrivateProfileStringA("soap", "corner", v, ini);
}

extern "C" void soap_open_folder(void) {
    wchar_t p[MAX_PATH];
    soap_folder(p, MAX_PATH);
    CreateDirectoryW(p, nullptr);
    ShellExecuteW(nullptr, L"open", p, nullptr, nullptr, SW_SHOWNORMAL);
    InterlockedExchange(&g_files_dirty, 1);
}

extern "C" void soap_rescan(void) { InterlockedExchange(&g_files_dirty, 1); }

extern "C" void soap_tick(int in_game) { g_in_game = in_game != 0; }

// The ui thread, every frame the game presents. A loading screen is told by its frame rate: the game draws it at ~10 frames a
// second while the menus and battles run far faster (log 2026-11-28: 240/s in the menu, 11/s over a 48 s load). Under 25/s
// for 1.5 s with the game in front and no battle is a load; it lasts until the battle starts or the rate is back over 40/s for 2 s.
extern "C" void soap_frame(int foreground) {
    static LARGE_INTEGER f, last, slow_from, fast_from;
    static double avg = 1.0 / 60;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!f.QuadPart) { QueryPerformanceFrequency(&f); last = now; return; }
    double dt = (double)(now.QuadPart - last.QuadPart) / f.QuadPart;
    last = now;
    if (dt > 1) dt = 1;
    avg += (dt - avg) * 0.15;
    double fps = 1 / avg;
    auto since = [&](LARGE_INTEGER t) { return t.QuadPart ? (double)(now.QuadPart - t.QuadPart) / f.QuadPart : 0; };
    if (g_in_game) { g_loading = 0; slow_from.QuadPart = fast_from.QuadPart = 0; return; }
    if (!g_loading) {
        if (fps < 25 && foreground) { if (!slow_from.QuadPart) slow_from = now; }
        else slow_from.QuadPart = 0;
        if (since(slow_from) > 1.5) { g_loading = 1; fast_from.QuadPart = 0; rc_log("soap: a loading screen (%.0f frames/s)", fps); }
    } else {
        if (fps > 40) { if (!fast_from.QuadPart) fast_from = now; }
        else fast_from.QuadPart = 0;
        if (since(fast_from) > 2) { g_loading = 0; slow_from.QuadPart = 0; }
    }
    g_soap.loading_now = g_loading;
}
