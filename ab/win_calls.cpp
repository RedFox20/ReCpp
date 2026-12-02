// The cost of Windows real_path() variants on an existing path whose NT name can miss its drive
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cstdio>
#include <cwchar>
#include <string>

static double best_ns(int calls, auto&& call)
{
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    double best = 1e30;
    for (int round = 0; round < 7; ++round)
    {
        LARGE_INTEGER start;
        LARGE_INTEGER end;
        QueryPerformanceCounter(&start);
        for (int i = 0; i < calls; ++i)
            call();
        QueryPerformanceCounter(&end);
        const double ns = double(end.QuadPart - start.QuadPart) * 1e9 / double(freq.QuadPart) / calls;
        if (ns < best)
            best = ns;
    }
    return best;
}

static HANDLE open_path(const wchar_t* path)
{
    const DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    return CreateFileW(path, 0, share, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
}

static std::wstring final_name(HANDLE file, DWORD flags)
{
    wchar_t buf[1024];
    const DWORD len = GetFinalPathNameByHandleW(file, buf, 1024, flags);
    if (len == 0 || len >= 1024)
        return {};
    return std::wstring{buf, len};
}

// "X:" and the tail of nt_name when the device of drive X starts nt_name, else ""
static std::wstring map_drive(wchar_t drive, const std::wstring& nt_name)
{
    const wchar_t drive_name[3] = { drive, L':', L'\0' };
    wchar_t device[MAX_PATH];
    if (!QueryDosDeviceW(drive_name, device, MAX_PATH))
        return {};
    const size_t n = wcslen(device);
    if (nt_name.size() <= n || nt_name[n] != L'\\' || nt_name.compare(0, n, device) != 0)
        return {};
    return std::wstring{drive_name} + nt_name.substr(n);
}

static std::wstring dos_name(HANDLE file)
{
    const std::wstring name = final_name(file, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    return name.size() > 4 ? name.substr(4) : std::wstring{};
}

// master: one VOLUME_NAME_DOS call
static std::wstring real_dos(const wchar_t* path)
{
    HANDLE file = open_path(path);
    if (file == INVALID_HANDLE_VALUE)
        return {};
    std::wstring result = dos_name(file);
    CloseHandle(file);
    return result;
}

// branch: the NT name maps to the drive of path, else VOLUME_NAME_DOS. With scan, each other drive is tried first
static std::wstring real_nt(const wchar_t* path, bool scan)
{
    HANDLE file = open_path(path);
    if (file == INVALID_HANDLE_VALUE)
        return {};
    const std::wstring nt_name = final_name(file, FILE_NAME_NORMALIZED | VOLUME_NAME_NT);
    std::wstring result = map_drive(wchar_t(path[0] & ~0x20), nt_name);
    const DWORD drives = (scan && result.empty()) ? GetLogicalDrives() : 0;
    for (int i = 0; i < 26 && result.empty(); ++i)
    {
        if (drives & (1u << i))
            result = map_drive(wchar_t(L'A' + i), nt_name);
    }
    if (result.empty())
        result = dos_name(file);
    CloseHandle(file);
    return result;
}

// usage: win_calls <existing absolute path>...
int wmain(int argc, wchar_t** argv)
{
    const int calls = 2000;
    for (int i = 1; i < argc; ++i)
    {
        const wchar_t* path = argv[i];
        const double dos_ns = best_ns(calls, [&] { real_dos(path); });
        std::printf("%-64ls master DOS   %8.0f ns  %ls\n", path, dos_ns, real_dos(path).c_str());
        const double nt_ns = best_ns(calls, [&] { real_nt(path, false); });
        std::printf("%-64ls NT, else DOS %8.0f ns  %ls\n", path, nt_ns, real_nt(path, false).c_str());
        const double scan_ns = best_ns(calls, [&] { real_nt(path, true); });
        std::printf("%-64ls NT, scan     %8.0f ns  %ls\n", path, scan_ns, real_nt(path, true).c_str());
    }
    return 0;
}
