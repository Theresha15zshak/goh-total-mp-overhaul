// Soap clips split for git (GitHub takes no file over 100 MB): "<clip>.001", ".002", ... and "<clip>.sha256" ("<hex> <size>")
// in the soap folder are joined into "<clip>" at the game's start, on the soap thread. The whole is written to
// "<clip>.joining", checked against the size and SHA-256, and only then renamed and the parts deleted; a mismatch leaves
// the parts as they were. A clip that already exists is never touched.
#include <windows.h>
#include <bcrypt.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>

void rc_log(const char *fmt, ...);

static void utf8(const wchar_t *w, char *out, int n) { WideCharToMultiByte(CP_UTF8, 0, w, -1, out, n, NULL, NULL); }

static int read_want(const wchar_t *path, char *hex, uint64_t *size) {
    FILE *f = _wfopen(path, L"rb");
    if (!f) return 0;
    char line[160] = "";
    unsigned long long n = 0;
    int ok = fgets(line, sizeof line, f) && sscanf(line, "%64s %llu", hex, &n) == 2 && strlen(hex) == 64;
    fclose(f);
    *size = n;
    return ok;
}

// one clip: base is the full path without ".001"
static int join_one(const wchar_t *base) {
    wchar_t part[MAX_PATH], tmp[MAX_PATH], sum[MAX_PATH];
    char name[300];
    utf8(wcsrchr(base, L'\\') ? wcsrchr(base, L'\\') + 1 : base, name, sizeof name);
    if (GetFileAttributesW(base) != INVALID_FILE_ATTRIBUTES) return 0;           // already whole
    int parts = 0;
    for (int k = 1; k < 1000; k++) {
        _snwprintf(part, MAX_PATH, L"%ls.%03d", base, k);
        if (GetFileAttributesW(part) == INVALID_FILE_ATTRIBUTES) break;
        parts = k;
    }
    if (parts < 2) return 0;
    char want_hex[80] = "";
    uint64_t want_size = 0;
    _snwprintf(sum, MAX_PATH, L"%ls.sha256", base);
    int checked = read_want(sum, want_hex, &want_size);

    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hh = NULL;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) || BCryptCreateHash(alg, &hh, NULL, 0, NULL, 0, 0)) {
        if (alg) BCryptCloseAlgorithmProvider(alg, 0);
        rc_log("soap: %s: no SHA-256, parts left", name);
        return 0;
    }
    _snwprintf(tmp, MAX_PATH, L"%ls.joining", base);
    HANDLE out = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    int ok = out != INVALID_HANDLE_VALUE;
    uint64_t total = 0;
    const DWORD BUF = 4 << 20;
    uint8_t *buf = ok ? VirtualAlloc(NULL, BUF, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE) : NULL;
    ok = ok && buf;
    for (int k = 1; ok && k <= parts; k++) {
        _snwprintf(part, MAX_PATH, L"%ls.%03d", base, k);
        HANDLE in = CreateFileW(part, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
        if (in == INVALID_HANDLE_VALUE) { ok = 0; break; }
        DWORD got, put;
        while (ok && ReadFile(in, buf, BUF, &got, NULL) && got) {
            ok = WriteFile(out, buf, got, &put, NULL) && put == got && !BCryptHashData(hh, buf, got, 0);
            total += got;
        }
        CloseHandle(in);
    }
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    if (buf) VirtualFree(buf, 0, MEM_RELEASE);
    uint8_t digest[32];
    char hex[65];
    ok = ok && !BCryptFinishHash(hh, digest, sizeof digest, 0);
    BCryptDestroyHash(hh);
    BCryptCloseAlgorithmProvider(alg, 0);
    for (int i = 0; i < 32; i++) sprintf(hex + 2 * i, "%02x", digest[i]);
    if (ok && checked && (total != want_size || _stricmp(hex, want_hex))) {
        rc_log("soap: %s: joined %d parts but size %llu / SHA-256 %.12s does not match %llu / %.12s: parts left",
               name, parts, (unsigned long long)total, hex, (unsigned long long)want_size, want_hex);
        DeleteFileW(tmp);
        return 0;
    }
    if (!ok || !MoveFileExW(tmp, base, 0)) {
        DeleteFileW(tmp);
        rc_log("soap: %s: could not join the parts (%lu)", name, GetLastError());
        return 0;
    }
    for (int k = 1; k <= parts; k++) { _snwprintf(part, MAX_PATH, L"%ls.%03d", base, k); DeleteFileW(part); }
    if (checked) DeleteFileW(sum);
    rc_log("soap: %s joined from %d parts, %llu bytes%s", name, parts, (unsigned long long)total, checked ? ", SHA-256 checked" : "");
    return 1;
}

// every "*.001" in the folder; returns the clips joined
int soap_join_parts(const wchar_t *dir) {
    wchar_t pat[MAX_PATH], base[MAX_PATH];
    _snwprintf(pat, MAX_PATH, L"%ls\\*.001", dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int n = 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        size_t len = wcslen(fd.cFileName);
        if (len <= 4) continue;
        _snwprintf(base, MAX_PATH, L"%ls\\%.*ls", dir, (int)(len - 4), fd.cFileName);
        n += join_one(base);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return n;
}
