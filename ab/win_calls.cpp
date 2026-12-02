// The cost of each Win32 call which real_path() can use, and of whole real_path() variants
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

using real_fn = std::wstring (*)(const std::wstring&);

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

static HANDLE open_path(const std::wstring& path)
{
    const DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    return CreateFileW(path.c_str(), 0, share, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
}

static std::wstring final_name(HANDLE file, DWORD flags)
{
    wchar_t buf[1024];
    const DWORD len = GetFinalPathNameByHandleW(file, buf, 1024, flags);
    if (len == 0 || len >= 1024)
        return {};
    return std::wstring{buf, len};
}

struct drive
{
    std::wstring device; // such as "\Device\HarddiskVolume3"
    std::wstring letter; // such as "C:"
};

static std::vector<drive> list_drives()
{
    std::vector<drive> out;
    wchar_t letters[512];
    const DWORD len = GetLogicalDriveStringsW(512, letters);
    for (const wchar_t* p = letters; p < letters + len && *p; p += wcslen(p) + 1)
    {
        const std::wstring letter{p, 2};
        wchar_t device[512];
        if (QueryDosDeviceW(letter.c_str(), device, 512))
            out.push_back({device, letter});
    }
    return out;
}

static std::wstring drop_prefix(const std::wstring& name)
{
    return name.size() > 4 ? name.substr(4) : std::wstring{};
}

static std::wstring real_dos(const std::wstring& path)
{
    HANDLE file = open_path(path);
    if (file == INVALID_HANDLE_VALUE)
        return {};
    const std::wstring name = final_name(file, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    CloseHandle(file);
    return drop_prefix(name);
}

static std::wstring real_nt(const std::wstring& path)
{
    static const std::vector<drive> drives = list_drives();
    HANDLE file = open_path(path);
    if (file == INVALID_HANDLE_VALUE)
        return {};
    const std::wstring name = final_name(file, FILE_NAME_NORMALIZED | VOLUME_NAME_NT);
    std::wstring result;
    for (const drive& d : drives)
    {
        const size_t n = d.device.size();
        if (name.size() > n && name.compare(0, n, d.device) == 0 && name[n] == L'\\')
        {
            result = d.letter + name.substr(n);
            break;
        }
    }
    if (result.empty()) // no drive letter names this device, so ask the mount manager
        result = drop_prefix(final_name(file, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS));
    CloseHandle(file);
    return result;
}

static std::wstring real_opened(const std::wstring& path)
{
    HANDLE file = open_path(path);
    if (file == INVALID_HANDLE_VALUE)
        return {};
    const std::wstring name = final_name(file, FILE_NAME_OPENED | VOLUME_NAME_DOS);
    CloseHandle(file);
    return drop_prefix(name);
}

static std::wstring real_probe(const std::wstring& path)
{
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
        return {};
    return real_dos(path);
}

static std::wstring real_nt_probe(const std::wstring& path)
{
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
        return {};
    return real_nt(path);
}

// the weakly_canonical() head search: first runs on the whole path, then search on each shorter head
static std::wstring canonical(const std::wstring& path, real_fn first, real_fn search)
{
    std::wstring head = path;
    std::wstring result = first(head);
    while (result.empty() && !head.empty())
    {
        while (!head.empty() && (head.back() == L'\\' || head.back() == L'/'))
            head.pop_back();
        const size_t slash = head.find_last_of(L"\\/");
        head = slash == std::wstring::npos ? std::wstring{} : head.substr(0, slash + 1);
        result = search(head);
    }
    return result + L" + " + path.substr(head.size());
}

int wmain(int argc, wchar_t** argv)
{
    const std::wstring root = argc > 1 ? argv[1] : L".";
    const std::wstring dir = root + L"\\a\\b";
    const std::wstring missing = dir + L"\\new.txt";
    const int calls = 2000;

    HANDLE file = open_path(dir);
    std::printf("== Win32 calls, best of 7 x %d\n", calls);
    std::printf("%-44s %8.0f ns\n", "GetFullPathNameW", best_ns(calls, [&] {
        wchar_t buf[1024];
        GetFullPathNameW(dir.c_str(), 1024, buf, nullptr);
    }));
    std::printf("%-44s %8.0f ns\n", "GetFileAttributesW existing", best_ns(calls, [&] { GetFileAttributesW(dir.c_str()); }));
    std::printf("%-44s %8.0f ns\n", "GetFileAttributesW missing", best_ns(calls, [&] { GetFileAttributesW(missing.c_str()); }));
    std::printf("%-44s %8.0f ns\n", "CreateFileW + CloseHandle existing", best_ns(calls, [&] { CloseHandle(open_path(dir)); }));
    std::printf("%-44s %8.0f ns\n", "CreateFileW missing", best_ns(calls, [&] { open_path(missing); }));
    std::printf("%-44s %8.0f ns\n", "QueryDosDeviceW C:", best_ns(calls, [&] {
        wchar_t device[512];
        QueryDosDeviceW(L"C:", device, 512);
    }));
    const struct { const char* name; DWORD flags; } finals[] = {
        {"GetFinalPathNameByHandleW NORMALIZED|DOS", FILE_NAME_NORMALIZED | VOLUME_NAME_DOS},
        {"GetFinalPathNameByHandleW NORMALIZED|NT", FILE_NAME_NORMALIZED | VOLUME_NAME_NT},
        {"GetFinalPathNameByHandleW NORMALIZED|NONE", FILE_NAME_NORMALIZED | VOLUME_NAME_NONE},
        {"GetFinalPathNameByHandleW OPENED|DOS", FILE_NAME_OPENED | VOLUME_NAME_DOS},
        {"GetFinalPathNameByHandleW OPENED|NT", FILE_NAME_OPENED | VOLUME_NAME_NT},
    };
    for (const auto& f : finals)
    {
        const double ns = best_ns(calls, [&] { final_name(file, f.flags); });
        std::printf("%-44s %8.0f ns  %ls\n", f.name, ns, final_name(file, f.flags).c_str());
    }
    CloseHandle(file);

    const struct { const char* name; std::wstring path; } cases[] = {
        {"existing", dir},
        {"new file", missing},
        {"two missing levels", dir + L"\\missing\\file.txt"},
        {"symlink + new file", root + L"\\link\\new.txt"},
        {"junction + new file", root + L"\\junction\\new.txt"},
    };
    const struct { const char* name; real_fn first; real_fn search; } variants[] = {
        {"master DOS", real_dos, real_dos},
        {"NT + drive map", real_nt, real_nt},
        {"OPENED", real_opened, real_opened},
        {"probe each", real_probe, real_probe},
        {"probe search", real_dos, real_probe},
        {"NT + probe search", real_nt, real_nt_probe},
    };
    std::printf("\n== weakly_canonical() variants, best of 7 x %d\n", calls);
    for (const auto& c : cases)
    {
        for (const auto& v : variants)
        {
            const double ns = best_ns(calls, [&] { canonical(c.path, v.first, v.search); });
            const std::wstring result = canonical(c.path, v.first, v.search);
            std::printf("%-20s %-18s %8.0f ns  %ls\n", c.name, v.name, ns, result.c_str());
        }
    }
    return 0;
}
