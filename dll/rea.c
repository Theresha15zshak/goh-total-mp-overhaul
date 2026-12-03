// The REA replay fix, run from inside our DLL.
//
// Replays in GoH only play like the battle went with the third-party "REA replay fix", a proxy xvidcore.dll whose
// DllMain hooks the game's random numbers, vehicle tracks/hulls and a few more spots. Releases up to 2026.12.02
// shipped its 1.067 copy as a second file: on 1.069 it found nothing, replays drifted (jittering infantry) and broke
// halfway, and the in-game update never replaced it. tools/rea_port.py carries it to 1.069; tools/build.py puts the
// result here as bytes (REA_IMAGE), and this file maps it like the loader would and runs its DllMain, in our
// DllMain, which is where its own copy ran.
//
// Never twice: an REA xvidcore.dll still in the game folder is mapped by the loader before any DllMain runs, so it
// is seen here (GetModuleHandle) and then ours stays off this run. When it is a copy from our own archives (64512 bytes:
// the 1.067 one or the 1.069 port) the game process also swaps the files back (xvidcore.dll -> xvidcore_rea_old.dll,
// xvidcore_orig.dll -> xvidcore.dll), so from the next start ours runs. Another build (the author's "Replays Unlocked",
// 76800 bytes for 1.069, with a replay bar of its own) is the player's choice: it is left in place and runs instead.
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "goh_replay.h"
#include "rea_image.h"

#define OUR_REA_SIZE 64512          // xvidcore.dll of our archives up to 2026.12.02 (1.067 copy and 1.069 port)
#define REA_PORT_BYTE_RVA 0x1096    // the port's "add rdi, 0xdd8" immediate (0xde0 in the 1.067 copy)
// the builds the port is made for (PE TimeDateStamp): game 1.069
#define STAMP_CLIENT 0x6afc6d57u
#define STAMP_SERVER 0x6afc6dafu

static IMAGE_NT_HEADERS64 *nt_of(const uint8_t *b) {
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)b;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return NULL;
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(b + dos->e_lfanew);
    return nt->Signature == IMAGE_NT_SIGNATURE && nt->FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64 ? nt : NULL;
}

static uint64_t file_size(const char *path);

// an REA copy among the loaded modules (the game's own xvidcore.dll is ~1 MB, REA's image under 256 KB): which one
static int rea_mapped(const char *dir) {
    HMODULE x = GetModuleHandleA("xvidcore.dll");
    if (!x) return REA_OFF;
    IMAGE_NT_HEADERS64 *nt = nt_of((const uint8_t *)x);
    if (!nt || nt->OptionalHeader.SizeOfImage >= 0x40000) return REA_OFF;
    char cur[MAX_PATH];
    snprintf(cur, sizeof cur, "%sxvidcore.dll", dir);
    if (file_size(cur) != OUR_REA_SIZE) return REA_FILE_OTHER;
    return *(const uint16_t *)((const uint8_t *)x + REA_PORT_BYTE_RVA) == 0x0dd8 ? REA_FILE_PORT : REA_FILE_OLD;
}

static uint64_t file_size(const char *path) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &a)) return (uint64_t)-1;
    return ((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow;
}

// the game's own xvidcore.dll back in place for the next start (renaming a mapped DLL is allowed)
static void restore_files(const char *dir) {
    char cur[MAX_PATH], orig[MAX_PATH], old[MAX_PATH];
    snprintf(cur, sizeof cur, "%sxvidcore.dll", dir);
    snprintf(orig, sizeof orig, "%sxvidcore_orig.dll", dir);
    snprintf(old, sizeof old, "%sxvidcore_rea_old.dll", dir);
    uint64_t c = file_size(cur), o = file_size(orig);
    if (c != OUR_REA_SIZE) return;                                   // the game's own, or another build the player chose
    if (o == (uint64_t)-1 || o < 300000) { rc_log("rea: xvidcore.dll is REA but no xvidcore_orig.dll: files left alone"); return; }
    if (!MoveFileExA(cur, old, MOVEFILE_REPLACE_EXISTING)) { rc_log("rea: cannot move xvidcore.dll away (%lu)", GetLastError()); return; }
    if (!MoveFileA(orig, cur)) {
        DWORD e = GetLastError();
        MoveFileA(old, cur);
        rc_log("rea: cannot put xvidcore_orig.dll back (%lu): files as they were", e);
        return;
    }
    rc_log("rea: the game's own xvidcore.dll is back, the REA file is xvidcore_rea_old.dll; the mod's copy runs from the next start");
}

static uint8_t *alloc_near(uintptr_t want, uintptr_t game, SIZE_T size) {
    uint8_t *b = VirtualAlloc((void *)want, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    for (uintptr_t a = game + 0x10000000; !b && a < game + 0x70000000; a += 0x10000)
        b = VirtualAlloc((void *)a, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    return b;
}

static int map_and_run(uintptr_t game) {
    const uint8_t *img = REA_IMAGE;
    if (sizeof REA_IMAGE < 0x400) { rc_log("rea: not in this build"); return 0; }
    IMAGE_NT_HEADERS64 *nt = nt_of(img);
    if (!nt) { rc_log("rea: bad image"); return 0; }
    IMAGE_OPTIONAL_HEADER64 *oh = &nt->OptionalHeader;
    // where its own copy sat (its preferred base, within 2 GB of the game), else near the game
    uint8_t *b = alloc_near((uintptr_t)oh->ImageBase, game, oh->SizeOfImage);
    if (!b) { rc_log("rea: no memory for the image"); return 0; }
    memcpy(b, img, oh->SizeOfHeaders);
    IMAGE_SECTION_HEADER *s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++)
        if (s[i].SizeOfRawData) memcpy(b + s[i].VirtualAddress, img + s[i].PointerToRawData,
                                       s[i].SizeOfRawData < s[i].Misc.VirtualSize || !s[i].Misc.VirtualSize ? s[i].SizeOfRawData : s[i].Misc.VirtualSize);
    // relocations
    intptr_t delta = (intptr_t)b - (intptr_t)oh->ImageBase;
    IMAGE_DATA_DIRECTORY *rd = &oh->DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    if (delta && rd->Size) {
        for (uint32_t at = 0; at + sizeof(IMAGE_BASE_RELOCATION) <= rd->Size;) {
            IMAGE_BASE_RELOCATION *r = (IMAGE_BASE_RELOCATION *)(b + rd->VirtualAddress + at);
            if (!r->SizeOfBlock) break;
            uint16_t *e = (uint16_t *)(r + 1);
            for (uint32_t k = 0; k < (r->SizeOfBlock - sizeof *r) / 2; k++) {
                int type = e[k] >> 12;
                if (type == IMAGE_REL_BASED_DIR64) *(uint64_t *)(b + r->VirtualAddress + (e[k] & 0xfff)) += delta;
                else if (type != IMAGE_REL_BASED_ABSOLUTE) { rc_log("rea: relocation type %d", type); VirtualFree(b, 0, MEM_RELEASE); return 0; }
            }
            at += r->SizeOfBlock;
        }
    }
    // imports: the C runtime and kernel32, all loaded in the game already
    IMAGE_DATA_DIRECTORY *id = &oh->DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(b + id->VirtualAddress); id->Size && d->Name; d++) {
        const char *name = (const char *)(b + d->Name);
        HMODULE m = GetModuleHandleA(name);
        if (!m) m = LoadLibraryA(name);
        if (!m) { rc_log("rea: no %s", name); VirtualFree(b, 0, MEM_RELEASE); return 0; }
        uint64_t *ilt = (uint64_t *)(b + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        uint64_t *iat = (uint64_t *)(b + d->FirstThunk);
        for (; *ilt; ilt++, iat++) {
            FARPROC f = IMAGE_SNAP_BY_ORDINAL64(*ilt) ? GetProcAddress(m, (LPCSTR)(uintptr_t)IMAGE_ORDINAL64(*ilt))
                                                      : GetProcAddress(m, ((IMAGE_IMPORT_BY_NAME *)(b + *ilt))->Name);
            if (!f) { rc_log("rea: %s lacks an import", name); VirtualFree(b, 0, MEM_RELEASE); return 0; }
            *iat = (uint64_t)(uintptr_t)f;
        }
    }
    // page rights as the sections ask
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        DWORD c = s[i].Characteristics, prot, was;
        int x = !!(c & IMAGE_SCN_MEM_EXECUTE), w = !!(c & IMAGE_SCN_MEM_WRITE);
        prot = x ? (w ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ) : (w ? PAGE_READWRITE : PAGE_READONLY);
        SIZE_T n = s[i].Misc.VirtualSize ? s[i].Misc.VirtualSize : s[i].SizeOfRawData;
        if (n) VirtualProtect(b + s[i].VirtualAddress, n, prot, &was);
    }
    VirtualProtect(b, oh->SizeOfHeaders, PAGE_READONLY, &(DWORD){0});
    FlushInstructionCache(GetCurrentProcess(), b, oh->SizeOfImage);
    // unwind data: game frames run through its hooks, exceptions must walk past them
    IMAGE_DATA_DIRECTORY *ed = &oh->DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (ed->Size && !RtlAddFunctionTable((PRUNTIME_FUNCTION)(b + ed->VirtualAddress), ed->Size / sizeof(RUNTIME_FUNCTION), (DWORD64)(uintptr_t)b))
        rc_log("rea: unwind data not registered");
    // TLS callbacks (the C runtime's; the code keeps no thread-locals of its own)
    IMAGE_DATA_DIRECTORY *td = &oh->DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS];
    if (td->Size) {
        IMAGE_TLS_DIRECTORY64 *t = (IMAGE_TLS_DIRECTORY64 *)(b + td->VirtualAddress);
        if (t->AddressOfIndex) *(DWORD *)(uintptr_t)t->AddressOfIndex = 0;
        for (PIMAGE_TLS_CALLBACK *cb = (PIMAGE_TLS_CALLBACK *)(uintptr_t)t->AddressOfCallBacks; cb && *cb; cb++)
            (*cb)(b, DLL_PROCESS_ATTACH, NULL);
    }
    BOOL (WINAPI *entry)(HINSTANCE, DWORD, LPVOID) = (BOOL (WINAPI *)(HINSTANCE, DWORD, LPVOID))(b + oh->AddressOfEntryPoint);
    BOOL ok = entry((HINSTANCE)b, DLL_PROCESS_ATTACH, NULL);
    rc_log("rea: replay fix running from the mod at %p (its DllMain %d)", b, ok);
    return ok ? 1 : 0;
}

int rea_start(const char *dir, int server, int on) {
    int file = rea_mapped(dir);
    if (file != REA_OFF) {
        rc_log("rea: an REA xvidcore.dll (%s) is loaded: it runs this time, the mod's copy stays off",
               file == REA_FILE_PORT ? "our 1.069 port" : file == REA_FILE_OLD ? "our old 1.067 copy, does nothing on 1.069" : "another build, kept");
        if (!server && file != REA_FILE_OTHER) restore_files(dir);
        return file;
    }
    {                   // in the folder but not mapped would be a surprise: never risk two copies
        char cur[MAX_PATH];
        snprintf(cur, sizeof cur, "%sxvidcore.dll", dir);
        uint64_t c = file_size(cur);
        if (c != (uint64_t)-1 && c < 300000) {
            rc_log("rea: an REA xvidcore.dll is in the folder but not loaded: mod's copy off");
            if (!server) restore_files(dir);
            return REA_OFF;
        }
    }
    if (!on) { rc_log("rea: off ([debug] rea=0)"); return REA_OFF; }
    const uint8_t *game = (const uint8_t *)GetModuleHandleA(NULL);
    IMAGE_NT_HEADERS64 *nt = nt_of(game);
    uint32_t want = server ? STAMP_SERVER : STAMP_CLIENT;
    if (!nt || nt->FileHeader.TimeDateStamp != want) {
        rc_log("rea: game build %08x, the port is for %08x: off", nt ? (unsigned)nt->FileHeader.TimeDateStamp : 0u, want);
        return REA_OFF;
    }
    return map_and_run((uintptr_t)game) ? REA_OURS : REA_OFF;
}
