// perf.c: where a match's time goes, measured in the game and in the server a hosting game starts beside it.
// One sample a second, a line every 10 s in the log (goh_replay.log / goh_replay_server.log), and a "hitch" line at once
// when the picture or the game clock stalls. Nothing is patched: threads' CPU times, the process's I/O and page faults,
// the whole PC's load, and (in the game) frame times and how fast the game clock runs.
// Why: hosts said the game lags when they host (2026-11-29). The server runs the whole match's simulation on the host's PC;
// these lines tell whether it, the game, the disk or the PC as a whole is short of time, and which thread.
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <stdio.h>
#include <stdint.h>
#include <stdarg.h>
#include "goh_replay.h"

#define WINDOW_S 10
#define MAXT 512

typedef struct { DWORD tid; uint64_t cpu; uint64_t win; uintptr_t start; HANDLE h; } Thr;
static Thr g_thr[MAXT];
static int g_nthr;
static int g_server;
static uint8_t *g_exe;
static uintptr_t g_exe_hi;
static volatile LONG g_battle;           // client: a battle or replay runs
static volatile LONG g_game_ms = -1;     // client: the game clock

// frames (client, ui thread)
static volatile LONG g_frames, g_over50, g_over100, g_max_frame_us;
static volatile LONG64 g_frame_us_sum;
static volatile LONG g_hitch_frame_us;   // a frame over HITCH_MS waits here for the sampler to report it with its second

typedef LONG (NTAPI *QueryThreadFn)(HANDLE, int, void *, ULONG, ULONG *);
static QueryThreadFn g_query;

static uint64_t ft64(FILETIME f) { return ((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime; }

// every line also goes to goh_perf.log beside the DLL, kept across runs (the per-process logs are replaced at each start),
// so several hosted matches can be compared afterwards. The game and its server write it in turns (append, shared).
static char g_perf_path[MAX_PATH];
static void plog(const char *fmt, ...) {
    char line[1200];
    va_list a;
    va_start(a, fmt);
    vsnprintf(line, sizeof line, fmt, a);
    va_end(a);
    rc_log("%s", line);
    if (!g_perf_path[0]) return;
    HANDLE f = CreateFileA(g_perf_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    char out[1300];
    int n = snprintf(out, sizeof out, "%04d-%02d-%02d %02d:%02d:%02d %s %s\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
                     g_server ? "S" : "G", line);
    DWORD w;
    WriteFile(f, out, (DWORD)n, &w, NULL);
    CloseHandle(f);
}

static uintptr_t thread_start(HANDLE h) {
    void *start = NULL;
    if (g_query && g_query(h, 9 /* ThreadQuerySetWin32StartAddress */, &start, sizeof start, NULL) == 0) return (uintptr_t)start;
    return 0;
}

static void where(uintptr_t a, char *out, size_t n) {
    if (!a) { snprintf(out, n, "?"); return; }
    if (a >= (uintptr_t)g_exe && a < g_exe_hi) { snprintf(out, n, "exe+%llx", (unsigned long long)(a - (uintptr_t)g_exe)); return; }
    HMODULE m = NULL;
    char name[MAX_PATH];
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)a, &m) &&
        GetModuleFileNameA(m, name, sizeof name)) {
        const char *s = strrchr(name, '\\');
        snprintf(out, n, "%s+%llx", s ? s + 1 : name, (unsigned long long)(a - (uintptr_t)m));
    } else snprintf(out, n, "%llx", (unsigned long long)a);
}

// new threads of this process get a handle kept open (the system-wide snapshot is the costly part: every 5 s only)
static void find_threads(void) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 te = {sizeof te};
    DWORD pid = GetCurrentProcessId();
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid || g_nthr >= MAXT) continue;
        int i = 0;
        while (i < g_nthr && g_thr[i].tid != te.th32ThreadID) i++;
        if (i < g_nthr) continue;
        HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
        if (!h) h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, te.th32ThreadID);
        if (!h) continue;
        FILETIME c, e, k, u;
        uint64_t cpu = GetThreadTimes(h, &c, &e, &k, &u) ? ft64(k) + ft64(u) : 0;
        g_thr[g_nthr++] = (Thr){te.th32ThreadID, cpu, 0, thread_start(h), h};
    }
    CloseHandle(snap);
}

// every known thread: CPU time since the last call, added to the window; ended threads are dropped
static void sample_threads(uint64_t *busiest_tid_cpu, DWORD *busiest_tid) {
    *busiest_tid_cpu = 0; *busiest_tid = 0;
    for (int i = 0; i < g_nthr;) {
        FILETIME c, e, k, u;
        DWORD code = 0;
        if (!GetThreadTimes(g_thr[i].h, &c, &e, &k, &u)) { CloseHandle(g_thr[i].h); g_thr[i] = g_thr[--g_nthr]; continue; }
        uint64_t cpu = ft64(k) + ft64(u), d = cpu - g_thr[i].cpu;
        g_thr[i].cpu = cpu;
        g_thr[i].win += d;
        if (d > *busiest_tid_cpu) { *busiest_tid_cpu = d; *busiest_tid = g_thr[i].tid; }
        if (GetExitCodeThread(g_thr[i].h, &code) && code != STILL_ACTIVE) { CloseHandle(g_thr[i].h); g_thr[i] = g_thr[--g_nthr]; continue; }
        i++;
    }
}

static const char *prio_name(DWORD p) {
    switch (p) {
    case IDLE_PRIORITY_CLASS: return "idle";
    case BELOW_NORMAL_PRIORITY_CLASS: return "below normal";
    case NORMAL_PRIORITY_CLASS: return "normal";
    case ABOVE_NORMAL_PRIORITY_CLASS: return "above normal";
    case HIGH_PRIORITY_CLASS: return "high";
    case REALTIME_PRIORITY_CLASS: return "realtime";
    default: return "?";
    }
}

// the other process of the pair (the server for the game, the game for the server): its priority and CPU
static DWORD other_pid(void) {
    const char *want = g_server ? "call_to_arms.exe" : "call_to_arms_server.exe";
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32 pe = {sizeof pe};
    DWORD pid = 0;
    for (BOOL ok = Process32First(snap, &pe); ok; ok = Process32Next(snap, &pe))
        if (!_stricmp(pe.szExeFile, want)) { pid = pe.th32ProcessID; break; }
    CloseHandle(snap);
    return pid;
}

static void tell_process(const char *who, HANDLE h) {
    DWORD_PTR pm = 0, sm = 0;
    GetProcessAffinityMask(h, &pm, &sm);
    BOOL boost_off = FALSE;
    GetProcessPriorityBoost(h, &boost_off);
    plog("perf: %s priority %s, cores %d of %d (mask %llx), boost %s", who, prio_name(GetPriorityClass(h)),
           __builtin_popcountll(pm), __builtin_popcountll(sm), (unsigned long long)pm, boost_off ? "off" : "on");
}

static DWORD WINAPI perf_thread(LPVOID _) {
    (void)_;
    g_query = (QueryThreadFn)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationThread");
    MODULEINFO mi;
    g_exe = (uint8_t *)GetModuleHandleA(NULL);
    g_exe_hi = K32GetModuleInformation(GetCurrentProcess(), (HMODULE)g_exe, &mi, sizeof mi) ? (uintptr_t)g_exe + mi.SizeOfImage : (uintptr_t)g_exe;
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    int cores = (int)si.dwNumberOfProcessors;
    tell_process(g_server ? "server" : "game", GetCurrentProcess());
    DWORD other = 0;
    HANDLE oh = NULL;
    FILETIME a, b, c;
    GetSystemTimes(&a, &b, &c);
    uint64_t s_idle = ft64(a), s_kern = ft64(b), s_user = ft64(c);
    uint64_t w_idle = 0, w_all = 0, w_other = 0, o_cpu = 0;
    IO_COUNTERS io0 = {0};
    GetProcessIoCounters(GetCurrentProcess(), &io0);
    PROCESS_MEMORY_COUNTERS pm0 = {sizeof pm0};
    GetProcessMemoryInfo(GetCurrentProcess(), &pm0, sizeof pm0);
    int secs = 0, slow_secs = 0, min_clock = 1 << 30;
    LONG clock_was = -1, clock_win = 0;
    uint64_t busy1, top_second = 0;
    DWORD busy_tid;
    int warm = 0;
    LARGE_INTEGER qf, q0, q1;
    QueryPerformanceFrequency(&qf);
    find_threads();
    sample_threads(&busy1, &busy_tid);
    QueryPerformanceCounter(&q0);
    for (;;) {
        Sleep(1000);
        int active = g_server || g_battle;
        sample_threads(&busy1, &busy_tid);
        if (warm % 5 == 0) find_threads();
        if (busy1 > top_second) top_second = busy1;
        GetSystemTimes(&a, &b, &c);
        uint64_t idle = ft64(a), kern = ft64(b), user = ft64(c);
        w_idle += idle - s_idle; w_all += (kern - s_kern) + (user - s_user);   // kernel time includes idle
        s_idle = idle; s_kern = kern; s_user = user;
        // the other process
        if (!oh) {
            if (!other || (secs % 5) == 0) other = other_pid();
            if (other && (oh = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, other)) != NULL) {
                tell_process(g_server ? "the game beside it" : "the server beside it", oh);
                FILETIME x, y, k2, u2;
                if (GetProcessTimes(oh, &x, &y, &k2, &u2)) o_cpu = ft64(k2) + ft64(u2);
            }
        } else {
            DWORD code = 0;
            FILETIME x, y, k2, u2;
            if (!GetExitCodeProcess(oh, &code) || code != STILL_ACTIVE) { CloseHandle(oh); oh = NULL; other = 0; }
            else if (GetProcessTimes(oh, &x, &y, &k2, &u2)) { uint64_t t = ft64(k2) + ft64(u2); w_other += t - o_cpu; o_cpu = t; }
        }
        // the game clock: game ms gone in this real second
        LONG gm = g_game_ms;
        if (!g_server && g_battle && gm >= 0) {
            if (clock_was >= 0 && gm >= clock_was) {
                int d = gm - clock_was;
                clock_win += d;
                if (d < min_clock) min_clock = d;
                if (d < 800) slow_secs++;
            }
            clock_was = gm;
        } else clock_was = -1;
        // a hitch: a frame over 250 ms, or a second in which the game clock ran under half speed
        LONG hf = InterlockedExchange(&g_hitch_frame_us, 0);
        if (active && warm > 3 && hf > 0) {
            char w[96] = "?";
            for (int i = 0; i < g_nthr; i++) if (g_thr[i].tid == busy_tid) where(g_thr[i].start, w, sizeof w);
            plog("perf: hitch, a frame of %ld ms; busiest thread this second %lu (%s) %.0f%%", hf / 1000, busy_tid, w, busy1 / 1e5);
        }
        warm++;
        if (++secs < WINDOW_S) continue;
        // ---- the window's line
        if (active) {
            uint64_t mine = 0;
            for (int i = 0; i < g_nthr; i++) mine += g_thr[i].win;
            QueryPerformanceCounter(&q1);
            double wall = (double)(q1.QuadPart - q0.QuadPart) * 1e7 / qf.QuadPart;   // the window's real length, 100 ns
            double sys_busy = w_all ? 100.0 * (double)(w_all - w_idle) / (double)w_all : 0;
            IO_COUNTERS io = {0};
            GetProcessIoCounters(GetCurrentProcess(), &io);
            PROCESS_MEMORY_COUNTERS pmc = {sizeof pmc};
            GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc);
            char line[1024];
            int n = snprintf(line, sizeof line, "perf: %s %.2f cores, other %.2f, PC %.0f%% of %d | threads",
                             g_server ? "server" : "game", mine / wall, oh ? w_other / wall : 0.0, sys_busy, cores);
            for (int k = 0; k < 5; k++) {           // the five busiest threads of the window
                int best = -1;
                for (int i = 0; i < g_nthr; i++) if (g_thr[i].win && (best < 0 || g_thr[i].win > g_thr[best].win)) best = i;
                if (best < 0 || g_thr[best].win < (uint64_t)(wall * 0.03)) break;
                char w[96];
                where(g_thr[best].start, w, sizeof w);
                n += snprintf(line + n, sizeof line - n, " %lu %s %.0f%%", g_thr[best].tid, w, 100.0 * g_thr[best].win / wall);
                g_thr[best].win = 0;
            }
            n += snprintf(line + n, sizeof line - n, " | top second %.0f%% | io r %.1f w %.1f MB/s | faults %lu/s | ws %.1f GB",
                          top_second / 1e5, (io.ReadTransferCount - io0.ReadTransferCount) / 1048576.0 / secs,
                          (io.WriteTransferCount - io0.WriteTransferCount) / 1048576.0 / secs,
                          (unsigned long)((pmc.PageFaultCount - pm0.PageFaultCount) / secs), pmc.WorkingSetSize / 1073741824.0);
            if (!g_server) {
                LONG fr = InterlockedExchange(&g_frames, 0);
                LONG64 sum = InterlockedExchange64(&g_frame_us_sum, 0);
                n += snprintf(line + n, sizeof line - n, " | frames %ld, avg %.1f ms, >50 ms %ld, >100 ms %ld, max %ld ms",
                              fr, fr ? sum / 1000.0 / fr : 0.0, InterlockedExchange(&g_over50, 0), InterlockedExchange(&g_over100, 0),
                              InterlockedExchange(&g_max_frame_us, 0) / 1000);
                if (min_clock < (1 << 30))
                    n += snprintf(line + n, sizeof line - n, " | clock %.1f s in %d s, slowest second %d ms, slow seconds %d",
                                  clock_win / 1000.0, secs, min_clock, slow_secs);
            }
            plog("%s", line);
            io0 = io; pm0 = pmc;
        } else {
            InterlockedExchange(&g_frames, 0); InterlockedExchange64(&g_frame_us_sum, 0);
            InterlockedExchange(&g_over50, 0); InterlockedExchange(&g_over100, 0); InterlockedExchange(&g_max_frame_us, 0);
            GetProcessIoCounters(GetCurrentProcess(), &io0);
            GetProcessMemoryInfo(GetCurrentProcess(), &pm0, sizeof pm0);
        }
        for (int i = 0; i < g_nthr; i++) g_thr[i].win = 0;
        QueryPerformanceCounter(&q0);
        secs = 0; w_idle = w_all = w_other = 0; top_second = 0;
        clock_win = 0; min_clock = 1 << 30; slow_secs = 0;
    }
}

void perf_start(int server) {
    g_server = server;
    HMODULE self = NULL;
    char dir[MAX_PATH], ini[MAX_PATH];
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)perf_start, &self) &&
        GetModuleFileNameA(self, dir, sizeof dir) && strrchr(dir, '\\')) {
        strrchr(dir, '\\')[1] = 0;
        snprintf(g_perf_path, sizeof g_perf_path, "%sgoh_perf.log", dir);
        snprintf(ini, sizeof ini, "%sgoh_snapshots.ini", dir);
        // the switches a host lag test turns: which run is which is read back from this line
        if (server)
            plog("perf: ---- server started, server_pathing=%d force_replay=%d", GetPrivateProfileIntA("debug", "server_pathing", 1, ini),
                 GetPrivateProfileIntA("debug", "force_replay", 1, ini));
        else
            plog("perf: ---- game started, force_replay=%d", GetPrivateProfileIntA("debug", "force_replay", 1, ini));
    }
    CloseHandle(CreateThread(NULL, 0, perf_thread, NULL, 0, NULL));
}

// client worker, every 50 ms
void perf_battle(int on, int game_ms) {
    g_battle = on;
    g_game_ms = on ? game_ms : -1;
}

// client ui thread, every presented frame
void perf_frame(void) {
    static LARGE_INTEGER f, last;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!f.QuadPart) { QueryPerformanceFrequency(&f); last = now; return; }
    LONG us = (LONG)((now.QuadPart - last.QuadPart) * 1000000 / f.QuadPart);
    last = now;
    if (!g_battle) return;
    InterlockedIncrement(&g_frames);
    InterlockedAdd64(&g_frame_us_sum, us);
    if (us > 50000) InterlockedIncrement(&g_over50);
    if (us > 100000) InterlockedIncrement(&g_over100);
    LONG m = g_max_frame_us;
    while (us > m && InterlockedCompareExchange(&g_max_frame_us, us, m) != m) m = g_max_frame_us;
    if (us > 250000) InterlockedExchange(&g_hitch_frame_us, us);
}
