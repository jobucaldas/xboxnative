/* SPDX-License-Identifier: GPL-3.0-or-later */
/* x86 PEB.Ldr fixture DLL. On DLL_PROCESS_ATTACH it walks PEB.Ldr's
 * InLoadOrderModuleList looking for its own module handle: the loader must have
 * listed a module before it runs the module's DllMain. self_seen() reports
 * what attach found. Built twice (dll-self.dll preloaded by the exe's imports,
 * dll-self2.dll loaded at run time). Freestanding i686 PE32, no CRT. */
typedef unsigned int u32;
static u32 g_seen = 0;

static u32 fs_dword(u32 off) {
    u32 value;
    __asm__ volatile("movl %%fs:(%1), %0" : "=r"(value) : "r"(off));
    return value;
}

u32 __stdcall self_seen(void) { return g_seen; }

int __stdcall DllMain(void *hinst, u32 reason, void *reserved) {
    (void)reserved;
    if (reason == 1) {
        u32 ldr = *(u32 *)(fs_dword(0x30) + 0x0C);
        u32 head = ldr + 0x0C, node = *(u32 *)head;
        for (u32 guard = 0; node != head && guard < 64; ++guard, node = *(u32 *)node)
            if (*(u32 *)(node + 0x18) == (u32)hinst) g_seen = 1;  /* DllBase of this LDR_DATA_TABLE_ENTRY32 */
    }
    return 1;
}
