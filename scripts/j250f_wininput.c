/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Opt-in Windows ARM32 receiver for J250fRemoteInput.asl.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wmistr.h>

typedef ULONG (WINAPI *OPEN_BLOCK)(GUID *, ULONG, HANDLE *);
typedef ULONG (WINAPI *QUERY_BLOCK)(HANDLE, ULONG *, void *);
typedef ULONG (WINAPI *CLOSE_BLOCK)(HANDLE);

static GUID InputGuid =
    {0x6a31c9b2, 0x15d7, 0x4438, {0xa0, 0x50, 0xb2, 0x3e, 0xde, 0xf4, 0x47, 0xcf}};

static BOOL read_event(QUERY_BLOCK query, HANDLE block, DWORD *event)
{
    union {
        WNODE_ALL_DATA node;
        BYTE bytes[1024];
    } result;
    ULONG size = sizeof(result);
    ULONG offset, length;
    if (query(block, &size, &result) != ERROR_SUCCESS ||
        size < sizeof(result.node) || size > sizeof(result) ||
        result.node.InstanceCount != 1)
        return FALSE;
    if (result.node.WnodeHeader.Flags & WNODE_FLAG_FIXED_INSTANCE_SIZE) {
        offset = result.node.DataBlockOffset;
        length = result.node.FixedInstanceSize;
    } else {
        offset = result.node.OffsetInstanceDataAndLength[0].OffsetInstanceData;
        length = result.node.OffsetInstanceDataAndLength[0].LengthInstanceData;
    }
    if (length != 4 || offset < sizeof(WNODE_HEADER) || offset > size - 4)
        return FALSE;
    *event = (DWORD)result.bytes[offset] | ((DWORD)result.bytes[offset + 1] << 8) |
             ((DWORD)result.bytes[offset + 2] << 16) | ((DWORD)result.bytes[offset + 3] << 24);
    return TRUE;
}

static void key(INPUT *input, WORD vk, DWORD flags)
{
    input->type = INPUT_KEYBOARD;
    input->ki.wVk = vk;
    input->ki.wScan = 0;
    input->ki.dwFlags = flags;
    input->ki.time = 0;
    input->ki.dwExtraInfo = 0;
}

static void pointer(INPUT *input, LONG x, LONG y, DWORD flags)
{
    input->type = INPUT_MOUSE;
    input->mi.dx = x;
    input->mi.dy = y;
    input->mi.mouseData = 0;
    input->mi.dwFlags = flags;
    input->mi.time = 0;
    input->mi.dwExtraInfo = 0;
}

static void inject(DWORD event)
{
    static const WORD mods[] = {VK_SHIFT, VK_CONTROL, VK_MENU};
    INPUT input[8];
    UINT count = 0;
    DWORD kind = (event >> 22) & 3;
    DWORD bits = (event >> 8) & 7;

    if (kind == 1) {
        WORD vk = event & 0xff;
        if (vk == 0 || vk == 0xff)
            return;
        for (UINT i = 0; i < 3; ++i)
            if (bits & (1u << i))
                key(&input[count++], mods[i], 0);
        key(&input[count++], vk, 0);
        key(&input[count++], vk, KEYEVENTF_KEYUP);
        for (UINT i = 3; i-- > 0;)
            if (bits & (1u << i))
                key(&input[count++], mods[i], KEYEVENTF_KEYUP);
    } else if (kind >= 2) {
        DWORD x = event & 1023;
        DWORD y = (event >> 10) & 1023;
        if (x >= 540 || y >= 960)
            return;
        pointer(&input[count++], x * 65535 / 539, y * 65535 / 959,
                MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE);
        if (kind == 3) {
            BOOL right = (event & (1u << 20)) != 0;
            pointer(&input[count++], 0, 0, right ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN);
            pointer(&input[count++], 0, 0, right ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP);
        }
    }
    if (count != 0)
        SendInput(count, input, sizeof(input[0]));
}

void WINAPI receiver_entry(void)
{
    HMODULE advapi = LoadLibraryW(L"advapi32.dll");
    OPEN_BLOCK open_block = advapi ? (OPEN_BLOCK)GetProcAddress(advapi, "WmiOpenBlock") : NULL;
    QUERY_BLOCK query = advapi ? (QUERY_BLOCK)GetProcAddress(advapi, "WmiQueryAllDataW") : NULL;
    CLOSE_BLOCK close_block = advapi ? (CLOSE_BLOCK)GetProcAddress(advapi, "WmiCloseBlock") : NULL;
    HANDLE block = NULL;
    DWORD last, event;

    if (open_block != NULL && query != NULL && close_block != NULL) {
        for (unsigned attempt = 0; attempt < 60; ++attempt) {
            if (open_block(&InputGuid, WMIGUID_QUERY, &block) == ERROR_SUCCESS) {
                if (read_event(query, block, &last))
                    break;
                close_block(block);
            }
            block = NULL;
            Sleep(500);
        }
    }

    if (block == NULL) {
        static const char message[] = "J250F remote input ACPI block is unavailable.\r\n";
        DWORD written;
        WriteFile(GetStdHandle(STD_ERROR_HANDLE), message, sizeof(message) - 1, &written, NULL);
        ExitProcess(1);
    }

    for (;;) {
        Sleep(25);
        if (read_event(query, block, &event) && event != last) {
            last = event;
            inject(event);
        }
    }
}
