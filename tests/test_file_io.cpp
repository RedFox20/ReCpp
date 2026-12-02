#if _MSC_VER
#pragma execution_character_set("utf-8")
#endif
#include <rpp/file_io.h>
#include <rpp/debugging.h>
#include <rpp/tests.h>
#include <rpp/timepoint.h> // rpp::sleep_ms, rpp::TimePoint
#include <rpp/timer.h> // rpp::Timer
#include <rpp/threads.h> // rpp::yield
#include <atomic> // std::atomic_bool
#include <cerrno> // EINTR
#include <cstdlib> // getenv, setenv
#include <cstdio> // clearerr
#include <thread> // std::thread
#include <fcntl.h> // fcntl, FD_CLOEXEC, _O_TEXT
#if _MSC_VER
    #include <io.h> // _pipe, dup2
    #include <sys/stat.h> // _S_IREAD
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN 1
    #endif
    #ifndef NOMINMAX
        #define NOMINMAX 1
    #endif
    #include <windows.h> // CreateNamedPipeA
    #include <winioctl.h> // FSCTL_SET_REPARSE_POINT
#else
    #include <unistd.h> // pipe, dup2
    #include <csignal> // sigaction
    #include <pthread.h> // pthread_kill
    #include <sys/stat.h> // mkfifo, S_IRUSR
    #include <utime.h> // utime
#endif
#if __APPLE__
    #include <TargetConditionals.h> // TARGET_OS_IPHONE
#endif
using namespace rpp;
#if !_WIN32
namespace rpp { extern bool dir_iter_ignores_d_type; } // the test seam of paths.cpp
#endif

TestImpl(test_file_io)
{
    std::string TestDir;
    std::string TestFile;
#if RPP_ENABLE_UNICODE
    rpp::ustring TestUnicodeFile;
    rpp::ustring TestUnicodeDir;
#endif

    int TestFileSize = 0;
    std::string TestFileContents;

    TestInit(test_file_io)
    {
    }
    TestCaseSetup() // setup before every test
    {
        TestFileSize = 0;
        TestFileContents = "";
        TestDir  = path_combine(temp_dir(), "_rpp_test_tmp");
        TestFile = path_combine(temp_dir(), "_rpp_test.txt");
    }
    TestCaseCleanup() // cleanup after every test
    {
        if (folder_exists(TestDir))
            Assert(delete_folder(TestDir, delete_mode::recursive));
        if (file_exists(TestFile))
            Assert(delete_file(TestFile));
    #if RPP_ENABLE_UNICODE
        // only for wstring tests
        if (!TestUnicodeDir.empty() && folder_exists(TestUnicodeDir))
            Assert(delete_folder(TestUnicodeDir, delete_mode::recursive));
        if (!TestUnicodeFile.empty() && file_exists(TestUnicodeFile))
            Assert(delete_file(TestUnicodeFile));
    #endif
    }

    void prepare_unicode_file_paths()
    {
        TestDir  = path_combine(temp_dir(), "_rpp_test_tmp_unicode_😀𝄞ℵ€");
        TestFile = path_combine(temp_dir(), "_rpp_test_unicode_😀𝄞ℵ€.txt");
#if RPP_ENABLE_UNICODE
        TestUnicodeDir  = path_combine(temp_diru(), u"_rpp_test_tmp_unicode_😀𝄞ℵ€");
        TestUnicodeFile = path_combine(temp_diru(), u"_rpp_test_unicode_😀𝄞ℵ€.txt");
#endif // RPP_ENABLE_UNICODE
    }

    void create_test_file(rpp::strview filename)
    {
        TestFileContents = "abc1abc2abc3abc4abc5abc6abc7abc8abc9abc10"
                           "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                           "0123456789!@#$%^&*()_+-=[]{};':\",.<>/?`~";
        TestFileSize = rpp::file::write_new(filename, TestFileContents);
        AssertMsg(TestFileSize == (int)TestFileContents.size(), "rpp::file create failed: '%s'", filename.to_cstr());
    }
#if RPP_ENABLE_UNICODE
    void create_test_file(ustrview filename)
    {
        ustring filePath = filename.to_string();
        rpp::file out { filePath, rpp::file::CREATENEW };
        AssertMsg(out.good(), "rpp::file unicode create failed: '%s'", rpp::to_string(filePath).c_str());

        TestFileContents = "abc1abc2abc3abc4abc5abc6abc7abc8abc9abc10"
                           "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                           "0123456789!@#$%^&*()_+-=[]{};':\",.<>/?`~";
        out.write(TestFileContents);
        out.flush(); // flush before size() so fstat sees the written data
        TestFileSize = out.size();
        out.close();
    }
#endif

    TestCase(basic_file)
    {
        create_test_file(TestFile);
        file f = { TestFile };
        AssertThat(f.good(), true);
        AssertThat(f.bad(), false);
        AssertThat(f.size() > 0, true);
        AssertThat(f.size(), TestFileSize);
        AssertThat(f.read_text(), TestFileContents);
    }

#if !_MSC_VER && !RPP_ANDROID && !OCLEA && !__EMSCRIPTEN__
    TestCase(is_symlink_sees_the_link_and_file_exists_its_target)
    {
        create_test_file(TestFile);
        Assert(create_folder(TestDir));
        const std::string link = path_combine(TestDir, "link");
        AssertThat(symlink(TestFile.c_str(), link.c_str()), 0);
        AssertTrue(is_symlink(link));
        AssertTrue(file_exists(link));
        AssertFalse(is_symlink(TestFile));
        AssertFalse(file_exists(TestDir));
    }
#endif

#if !RPP_ANDROID && !OCLEA && !__EMSCRIPTEN__ // the targets of the symlink case above, plus Windows
    TestCase(delete_folder_never_follows_a_link)
    {
        const std::string outside = path_combine(TestDir, "outside");
        const std::string inner = path_combine(TestDir, "inner");
        const std::string link = path_combine(TestDir, "link");
        Assert(create_folder(outside));
        Assert(create_folder(inner));
        create_test_file(path_combine(outside, "keep.txt"));
    #if _MSC_VER // a Windows symlink needs Developer Mode or admin rights
        if (!create_symlink(outside, link))
            return;
    #else
        AssertTrue(create_symlink(outside, link));
    #endif
        AssertTrue(create_symlink(outside, path_combine(inner, "link")));
        AssertTrue(delete_folder(link, delete_mode::recursive));
        AssertFalse(is_symlink(link));
        AssertTrue(file_exists(path_combine(outside, "keep.txt")));
        AssertTrue(delete_folder(inner, delete_mode::recursive));
        AssertFalse(folder_exists(inner));
        AssertTrue(file_exists(path_combine(outside, "keep.txt")));
        for (const std::string& spelling : { link + "/", link + "//" }) // lstat() of "link/" reads the target
        {
            AssertTrue(create_symlink(outside, link));
            AssertTrue(delete_folder(spelling, delete_mode::recursive));
            AssertFalse(is_symlink(link));
            AssertTrue(file_exists(path_combine(outside, "keep.txt")));
        }
    }

#if _MSC_VER // a cloud placeholder has a reparse tag which is no name surrogate, so it is no link
    TestCase(delete_folder_keeps_a_reparse_file_which_is_no_link)
    {
        Assert(create_folder(TestDir));
        const std::string file = path_combine(TestDir, "placeholder.txt");
        create_test_file(file);
        HANDLE handle = CreateFileA(file.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        Assert(handle != INVALID_HANDLE_VALUE);
        REPARSE_GUID_DATA_BUFFER reparse {};
        reparse.ReparseTag = 0x123; // a third party tag
        reparse.ReparseGuid = { 0x7c5ad1a2, 0x3c4b, 0x4e5f, { 1, 2, 3, 4, 5, 6, 7, 8 } };
        DWORD bytes = 0;
        const bool tagged = DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, &reparse,
                                            REPARSE_GUID_DATA_BUFFER_HEADER_SIZE, nullptr, 0, &bytes, nullptr) != FALSE;
        CloseHandle(handle);
        AssertTrue(tagged);
        AssertTrue(is_symlink(file));
        AssertFalse(delete_folder(file, delete_mode::recursive));
        AssertTrue(DeleteFileA(file.c_str()) != FALSE); // the file is still there
    }
#endif

    TestCase(weakly_canonical_resolves_the_links_of_the_existing_head)
    {
        const std::string real = path_combine(TestDir, "real");
        const std::string link = path_combine(TestDir, "link");
        Assert(create_folder(real));
    #if _WIN32 // a Windows symlink needs Developer Mode or admin rights
        if (!create_symlink(real, link))
            return;
    #else
        AssertTrue(create_symlink(real, link));
    #endif
        AssertThat(weakly_canonical(link), weakly_canonical(real));
        AssertThat(weakly_canonical(link + "/missing/x"), weakly_canonical(real) + "/missing/x");
    }

#if !_WIN32 // Windows full_path() folds the text with no file access, so it keeps the links
    TestCase(full_path_of_a_missing_path_resolves_the_links_of_the_existing_head)
    {
        const std::string real = path_combine(TestDir, "real");
        const std::string link = path_combine(TestDir, "link");
        Assert(create_folder(real));
        AssertTrue(create_symlink(real, link));
        AssertThat(full_path(link + "/missing/x"), full_path(real) + "/missing/x");
    }
#endif
#endif

    TestCase(weakly_canonical_folds_the_missing_rest)
    {
        Assert(create_folder(TestDir));
        const std::string canonical = weakly_canonical(TestDir);
        const std::string root = canonical.substr(0, canonical.find('/') + 1);
        AssertTrue(is_absolute(canonical));
        AssertThat(weakly_canonical(TestDir + "/missing/./x/"), canonical + "/missing/x");
        AssertThat(weakly_canonical(TestDir + "/missing/../x"), canonical + "/x");
        AssertThat(weakly_canonical(TestDir + "/missing/../../x"), path_combine(folder_path(canonical), "x"));
        AssertThat(weakly_canonical(root + "_rpp_missing/../.."), root);
    }

    TestCase(weakly_canonical_splits_the_path_at_the_separators_of_the_platform)
    {
        Assert(create_folder(TestDir));
        const std::string canonical = weakly_canonical(TestDir);
    #if _WIN32
        AssertThat(weakly_canonical(TestDir + "\\missing\\x"), canonical + "/missing/x");
    #else // a POSIX file name can hold '\', so "a\" is not the head of "a\..\x"
        AssertThat(mkdir((TestDir + "/a\\").c_str(), 0700), 0);
        AssertThat(weakly_canonical(TestDir + "/a\\..\\x"), canonical + "/a\\..\\x");
        AssertThat(rmdir((TestDir + "/a\\").c_str()), 0);
    #endif
    }

    TestCase(weakly_canonical_gives_a_path_with_no_existing_part_unchanged)
    {
        AssertThat(weakly_canonical("_rpp_missing/x"), std::string{"_rpp_missing/x"}); // Win32 folds ".." before the open
    }

    TestCase(weakly_canonical_of_a_relative_path_equals_that_of_its_full_path)
    {
        Assert(create_folder(TestDir));
        AssertThat(weakly_canonical("."), weakly_canonical(full_path(".")));
    #if _WIN32 // only a Windows path carries a drive letter
        const std::string canonical = weakly_canonical(TestDir);
        std::string lower = TestDir;
        lower[0] = char(lower[0] | 0x20);
        AssertThat(weakly_canonical(lower), canonical);
        AssertThat(weakly_canonical(lower + "/missing"), canonical + "/missing");
        AssertThat(weakly_canonical("\\\\?\\" + normalized(TestDir, '\\')), canonical); // no drive letter, so the DOS name
        AssertThat(weakly_canonical(TestDir.substr(0, 3)), canonical.substr(0, 3));
    #endif
    }

#if _WIN32 // only Windows has drive letters
    // weakly_canonical() of drive + tail, where a free drive letter names folder as subst does
    std::string weakly_canonical_on_new_drive(const std::string& folder, const char* tail)
    {
        const DWORD drives = GetLogicalDrives();
        char letter = 'Z';
        while (letter > 'A' && (drives & (1u << (letter - 'A'))) != 0)
            --letter;
        AssertTrue((drives & (1u << (letter - 'A'))) == 0);
        const char drive[3] = { letter, ':', '\0' };
        AssertTrue(DefineDosDeviceA(DDD_NO_BROADCAST_SYSTEM, drive, normalized(folder, '\\').c_str()));
        const std::string result = weakly_canonical(std::string{drive} + tail);
        DefineDosDeviceA(DDD_REMOVE_DEFINITION | DDD_NO_BROADCAST_SYSTEM, drive, nullptr);
        return result;
    }

    // the NT name of a subst drive is on the device of its folder, so real_path() scans the drives
    TestCase(weakly_canonical_of_a_subst_drive_gives_the_drive_of_its_folder)
    {
        Assert(create_folder(TestDir + "/sub"));
        const std::string canonical = weakly_canonical(TestDir);
        AssertThat(weakly_canonical_on_new_drive(TestDir, "/sub"), canonical + "/sub");
        AssertThat(weakly_canonical_on_new_drive(TestDir, "/missing"), canonical + "/missing");
    }

    // the device of a network drive holds a semicolon, so real_path() asks for the DOS name of each such device
    TestCase(weakly_canonical_of_a_drive_whose_device_holds_a_semicolon_gives_the_drive_of_its_folder)
    {
        const std::string folder = TestDir + "/semi;colon";
        Assert(create_folder(folder + "/sub"));
        const std::string canonical = weakly_canonical(folder);
        AssertThat(weakly_canonical_on_new_drive(folder, "/sub"), canonical + "/sub");
        AssertThat(weakly_canonical_on_new_drive(folder, "/missing"), canonical + "/missing");
    }

    // the DOS name of a UNC path is "\\?\UNC\host\share\x", so the result must keep "//host"
    TestCase(weakly_canonical_of_a_unc_path_keeps_its_host)
    {
        Assert(create_folder(TestDir + "/sub"));
        const std::string unc = "//localhost/" + TestDir.substr(0, 1) + "$" + TestDir.substr(2);
        if (!folder_exists(unc)) // the admin share "C$" needs an admin user
        {
            print_info("%s is not shared, so the case checks nothing\n", unc.c_str());
            return;
        }
        const std::string canonical = weakly_canonical(TestDir);
        const std::string expected = "//localhost/" + canonical.substr(0, 1) + "$" + canonical.substr(2);
        AssertThat(weakly_canonical(unc + "/sub"), expected + "/sub");
        AssertThat(weakly_canonical(unc + "/missing"), expected + "/missing");
        AssertThat(weakly_canonical_on_new_drive(unc, "/sub"), expected + "/sub");
        AssertThat(weakly_canonical_on_new_drive(unc, "/missing"), expected + "/missing");
    }
#endif

    TestCase(full_path_of_a_missing_path_is_absolute)
    {
        Assert(create_folder(TestDir));
        const std::string full = full_path(TestDir);
        AssertTrue(is_absolute(full));
        AssertThat(full_path(TestDir + "/missing/x"), full + "/missing/x");
        AssertThat(full_path(TestDir + "/missing/../x"), full + "/x");
        AssertThat(full_path("_rpp_missing/x"), path_combine(full_path("."), "_rpp_missing/x"));
        AssertThat(full_path(""), std::string{});
    }

#if !_WIN32 // Windows locks its working folder, so no case can delete it
    TestCase(full_path_of_a_missing_relative_path_starts_at_the_working_folder)
    {
        const std::string cwd = working_dir();
        Assert(create_folder(TestDir));
        AssertTrue(change_dir("/"));
        const std::string at_root = full_path("_rpp_missing");
        AssertTrue(change_dir(TestDir));
        AssertTrue(delete_folder(TestDir));
        const std::string lost = full_path("_rpp_missing");
        AssertTrue(change_dir(cwd));
        AssertThat(at_root, std::string{"/_rpp_missing"});
        AssertThat(lost, std::string{});
    }
#endif

#if RPP_ENABLE_UNICODE
    TestCase(full_path_of_a_missing_unicode_path_is_absolute)
    {
        prepare_unicode_file_paths();
        Assert(create_folder(TestUnicodeDir));
        AssertThat(full_path(TestUnicodeDir + u"/missing"), full_path(TestUnicodeDir) + u"/missing");
    }
#endif

    TestCase(create_temp_folder_makes_a_new_folder_for_the_owner)
    {
        const std::string first = create_temp_folder("_rpp_test_tmp_");
        const std::string second = create_temp_folder("_rpp_test_tmp_");
        AssertTrue(folder_exists(first));
        AssertTrue(folder_exists(second));
        AssertNotEqual(first, second);
        AssertTrue(first.starts_with(path_combine(temp_dir(), "_rpp_test_tmp_")));
    #if !_WIN32 // a Windows folder gets the access rights of the temp folder
        AssertThat(file_mode(first), 0700);
    #endif
        AssertTrue(delete_folder(first));
        AssertTrue(delete_folder(second));
    }

    TestCase(create_temp_folder_refuses_a_prefix_with_a_separator)
    {
        AssertThat(create_temp_folder("_rpp_missing/x"), std::string{});
        AssertThat(create_temp_folder("_rpp_missing\\x"), std::string{});
    }

#if __linux__ && !RPP_ANDROID // temp_dir() reads TMP
    TestCase(create_temp_folder_stays_in_a_root_temp_folder)
    {
        const std::string saved = temp_dir();
        setenv("TMP", "/", 1);
        const std::string folder = create_temp_folder("_rpp_test_tmp_");
        setenv("TMP", saved.c_str(), 1);
        if (!folder.empty())
            delete_folder(folder);
        AssertTrue(folder.empty() || folder.starts_with("/_rpp_test_tmp_")); // only root can write in "/"
    }
#endif

    TestCase(is_device_sees_a_fifo_and_a_link_to_it)
    {
        create_test_file(TestFile);
        Assert(create_folder(TestDir));
        AssertFalse(is_device(TestFile));
        AssertFalse(is_device(TestDir));
        AssertFalse(is_device(path_combine(TestDir, "missing")));
    #if _MSC_VER // the FIFO twin: a named pipe, and the NUL character device
        const char* pipe_name = "\\\\.\\pipe\\rpp_is_device_test";
        HANDLE pipe = CreateNamedPipeA(pipe_name, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT, 1, 0, 0, 0, nullptr);
        AssertNotEqual(pipe, INVALID_HANDLE_VALUE);
        const bool pipe_is_device = is_device(pipe_name);
        HANDLE client = CreateFileA(pipe_name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        const bool busy_pipe_is_device = is_device(pipe_name);
        if (client != INVALID_HANDLE_VALUE)
            CloseHandle(client);
        CloseHandle(pipe);
        AssertTrue(pipe_is_device);
        AssertNotEqual(client, INVALID_HANDLE_VALUE); // is_device() did not take the only pipe instance
        AssertTrue(busy_pipe_is_device);
        AssertFalse(is_device("\\\\.\\pipe\\rpp_is_device_missing"));
        AssertTrue(is_device("NUL"));
    #elif !__EMSCRIPTEN__ // the Emscripten file system has no FIFO
        const std::string fifo = path_combine(TestDir, "fifo");
        AssertThat(mkfifo(fifo.c_str(), 0600), 0);
        AssertTrue(is_device(fifo));
        #if !RPP_ANDROID && !OCLEA // the same targets as the symlink cases above
            const std::string link = path_combine(TestDir, "link");
            const std::string dangling = path_combine(TestDir, "dangling");
            AssertTrue(create_symlink(fifo, link));
            AssertTrue(create_symlink("missing", dangling));
            AssertTrue(is_device(link));
            AssertFalse(is_device(dangling));
        #endif
    #endif
    }

    TestCase(set_file_mode_and_file_mode_round_trip)
    {
        create_test_file(TestFile);
        Assert(create_folder(TestDir));
        const std::string missing = path_combine(TestDir, "missing");
        AssertThat(file_mode(missing), -1);
        AssertFalse(set_file_mode(missing, 0644));
    #if _MSC_VER // Windows keeps only the owner write bit, as the read-only attribute
        AssertTrue(set_file_mode(TestFile, 0444));
        AssertThat(file_mode(TestFile) & 0200, 0);
        AssertTrue(set_file_mode(TestFile, 0644));
        AssertThat(file_mode(TestFile) & 0200, 0200);
    #else
        AssertTrue(set_file_mode(TestFile, 0700));
        AssertThat(file_mode(TestFile), 0700);
        AssertTrue(set_file_mode(TestFile, 0644));
        AssertThat(file_mode(TestFile), 0644);
        AssertTrue(set_file_mode(TestDir, 0644));
        AssertThat(file_mode(TestDir), 0644);
        AssertTrue(set_file_mode(TestDir, 0700));
        AssertThat(file_mode(TestDir), 0700);
    #endif
    }

    TestCase(file_mode_flags_make_a_file_and_a_folder_read_only_and_writable)
    {
    #if _MSC_VER // the UCRT defines only the owner bits
        static_assert(mode_owner_read == _S_IREAD && mode_owner_write == _S_IWRITE && mode_owner_exec == _S_IEXEC);
    #else
        static_assert(mode_owner_read == S_IRUSR && mode_owner_write == S_IWUSR && mode_owner_exec == S_IXUSR);
        static_assert(mode_group_read == S_IRGRP && mode_group_write == S_IWGRP && mode_group_exec == S_IXGRP);
        static_assert(mode_others_read == S_IROTH && mode_others_write == S_IWOTH && mode_others_exec == S_IXOTH);
    #endif
        create_test_file(TestFile);
        Assert(create_folder(TestDir));
        for (const std::string& path : { TestFile, TestDir })
        {
            const int writable = file_mode(path);
            AssertTrue(set_file_mode(path, writable & ~mode_owner_write));
            AssertThat(file_mode(path) & mode_owner_write, 0);
            AssertTrue(set_file_mode(path, writable | mode_owner_write));
            AssertThat(file_mode(path), writable);
        }
    }

    TestCase(free_disk_space_counts_the_temp_dir_and_fails_for_a_missing_path)
    {
        AssertGreater(free_disk_space(temp_dir()), int64(0));
    #if !__EMSCRIPTEN__ // Emscripten statvfs() gives fixed counts, also for a missing path
        AssertThat(free_disk_space(path_combine(TestDir, "missing")), int64(-1));
    #endif
    }

    TestCase(is_absolute_follows_the_rules_of_the_platform)
    {
        AssertFalse(is_absolute(""));
        AssertFalse(is_absolute("x"));
        AssertFalse(is_absolute("./x"));
        AssertFalse(is_absolute("../x"));
        AssertTrue(is_absolute(temp_dir()));
    #if _WIN32
        AssertTrue(is_absolute("C:/x"));
        AssertTrue(is_absolute("c:\\x"));
        AssertTrue(is_absolute("\\\\server\\x"));
        AssertTrue(is_absolute("//server/x"));
        AssertTrue(is_absolute("\\\\?\\C:\\x"));
        AssertTrue(is_absolute("\\??\\C:\\x")); // the NT prefix, as in std::filesystem of MSVC
        AssertFalse(is_absolute("/x"));
        AssertFalse(is_absolute("\\x"));
        AssertFalse(is_absolute("C:x"));
        AssertFalse(is_absolute("C:"));
        AssertFalse(is_absolute("///x"));
    #else
        AssertTrue(is_absolute("/"));
        AssertTrue(is_absolute("/x"));
        AssertTrue(is_absolute("//server/x"));
        AssertFalse(is_absolute("C:/x"));
        AssertFalse(is_absolute("\\x"));
    #endif
    #if RPP_ENABLE_UNICODE
        AssertTrue(is_absolute(temp_diru()));
        AssertFalse(is_absolute(ustrview{u"x"}));
    #endif
    }

    TestCase(seek_before_the_start_fails)
    {
        create_test_file(TestFile);
        file f = { TestFile };
        AssertThat(f.seek(-10, SEEK_SET), -1);
        AssertThat(f.seekl(-10, SEEK_SET), int64(-1));
        AssertThat(f.tell(), 0);
    }

#if RPP_ENABLE_UNICODE
    TestCase(basic_file_utf16)
    {
        prepare_unicode_file_paths();
        create_test_file(TestUnicodeFile);

        file f = { TestUnicodeFile };
        AssertThat(f.good(), true);
        AssertThat(f.bad(), false);
        AssertThat(f.size() > 0, true);
        AssertThat(f.size(), TestFileSize);
        AssertThat(f.read_text(), TestFileContents);
        AssertTrue(file_or_folder_exists(TestUnicodeFile));
        AssertFalse(is_symlink(TestUnicodeFile));
        AssertThat(file_created(TestUnicodeFile), file_created(TestFile));
        AssertThat(file_accessed(TestUnicodeFile), file_accessed(TestFile));
        AssertThat(file_modified(TestUnicodeFile), file_modified(TestFile));
        const rpp::ustrview a = u"a/", b = u"/b/", c = u"c", d = u"/d/";
        AssertThat(path_combine(a, b, c, d), u"a/b/c/d");
    }

    TestCase(path_combine_trims_slashes_between_four_parts)
    {
        AssertThat(path_combine("a/", "/b/", "c", "/d/"), "a/b/c/d");
        AssertThat(path_combine("a", "", "c", ""), "a/c");
        create_test_file(TestFile);
        AssertTrue(file_or_folder_exists(TestFile));
        AssertFalse(file_or_folder_exists(path_combine(TestDir, "missing")));
        AssertFalse(is_symlink(TestFile));
    }
#endif // RPP_ENABLE_UNICODE

    // the state field of a /proc stat line follows the last ')', and 'S' is an interruptible sleep
    static bool sleeps(const std::string& statPath)
    {
        const std::string text = rpp::file::read_all_text(statPath);
        const rpp::strview stat = text;
        const char* end = stat.rfind(')');
        return end && end + 2 < stat.end() && end[2] == 'S';
    }

#if __linux__
    TestCase(read_all_text_reads_a_file_which_reports_size_0)
    {
        const std::string stat = rpp::file::read_all_text("/proc/self/stat");
        AssertThat(rpp::strview{stat}.starts_with(std::to_string(getpid()) + " ("), true);
    }
#endif

    // a pipe has no size to seek to, so only a read to EOF gets its bytes
    TestCase(read_stdin_text_reads_a_pipe_to_eof)
    {
        std::string sent(10'000, '\0');
        for (size_t i = 0; i < sent.size(); ++i) sent[i] = char(i);
        int fds[2];
    #if _MSC_VER // the read end gets the default text mode of stdin, which stops at Ctrl+Z
        AssertThat(_pipe(fds, 65536, _O_TEXT), 0);
        _setmode(fds[1], _O_BINARY);
    #else
        AssertThat(pipe(fds), 0);
    #endif
        const int savedStdin = dup(0);
        dup2(fds[0], 0);
        close(fds[0]);
    #if !_MSC_VER // a handler without SA_RESTART stops a blocked read with EINTR
        static std::atomic_bool handled;
        handled = false;
        struct sigaction onSignal {};
        struct sigaction oldSignal {};
        onSignal.sa_handler = [](int) { handled = true; };
        sigaction(SIGUSR1, &onSignal, &oldSignal);
        const pthread_t reader = pthread_self();
    #if __linux__
        const std::string readerStat = "/proc/self/task/" + std::to_string(gettid()) + "/stat";
    #endif
    #endif
        int written = 0;
        std::thread writer { [&] { // the pipe can hold less than sent, so the write runs beside the read
        #if !_MSC_VER
            const rpp::TimePoint end = rpp::TimePoint::now() + rpp::seconds(1); // hang guard for both waits
        #if __linux__ // the signal must come while the reader sleeps in read()
            while (!sleeps(readerStat) && rpp::TimePoint::now() < end) rpp::yield();
        #else
            rpp::sleep_ms(5); // the reader blocks in its first fread by now
        #endif
            pthread_kill(reader, SIGUSR1);
            while (!handled && rpp::TimePoint::now() < end) rpp::yield(); // a write before the handler lets read() return data
        #endif
            written = int(write(fds[1], sent.data(), unsigned(sent.size())));
            close(fds[1]);
        }};
        const std::string received = file::read_stdin_text();
        char rest[4096]; // a short read must fail the case, not block the writer
        for (int n = 1; n > 0 || (n < 0 && errno == EINTR);) n = int(read(0, rest, unsigned(sizeof(rest))));
        writer.join();
    #if !_MSC_VER
        sigaction(SIGUSR1, &oldSignal, nullptr);
    #endif
    #if _MSC_VER // the call must give stdin back in the mode it found
        AssertThat(_setmode(0, _O_TEXT), _O_TEXT);
    #endif
        dup2(savedStdin, 0);
        close(savedStdin);
        clearerr(stdin);
        AssertThat(written, int(sent.size()));
        AssertThat(received.size(), sent.size());
        AssertTrue(received == sent);
    }

#if !(_MSC_VER && _DEBUG) // the debug CRT asserts in _setmode() before it calls the invalid parameter handler
    // on MSVC a closed fd 0 fails _setmode(), whose default invalid parameter handler ends the process
    TestCase(read_stdin_text_returns_empty_for_a_closed_stdin)
    {
        const int savedStdin = dup(0);
        close(0);
        const std::string received = file::read_stdin_text();
        dup2(savedStdin, 0);
        close(savedStdin);
        clearerr(stdin);
        AssertThat(received.size(), size_t(0));
    }
#endif

    TestCase(if_initializer)
    {
        create_test_file(TestFile);
        if (file f = { TestFile, file::READONLY })
        {
            Assert(f.good());
            Assert(!f.bad());
        }
        else
        {
            AssertFailed("file if_initializer failed: '%s'", TestFile.c_str());
        }
    }

    TestCase(current_source_file_and_folder_exists)
    {
        // can only run this test on host machines
    #if _MSC_VER || (__linux__ && !RPP_ANDROID && !OCLEA && !__EMSCRIPTEN__)
        Assert(file_exists(__FILE__));
    #endif
        Assert(!file_exists("/complete/rubbish/path.txt"));

        std::string dir = working_dir();
        Assert(folder_exists(dir));
        Assert(folder_exists(dir + "/"));
        Assert(!folder_exists("/complete/rubbish/path"));
    }

#if RPP_ENABLE_UNICODE
    TestCase(current_source_file_and_folder_exists_utf16)
    {
        // can only run this test on host machines
    #if _MSC_VER || (__linux__ && !RPP_ANDROID && !OCLEA && !__EMSCRIPTEN__)
        Assert(file_exists(rpp::to_ustring(__FILE__)));
    #endif
        Assert(!file_exists(u"/complete/rubbish/path.txt"_sv));

        ustring dir = rpp::working_diru();
        Assert(folder_exists(dir));
        Assert(folder_exists(dir + u"/"));
        Assert(!folder_exists(u"/complete/rubbish/path"_sv));
    }
#endif

    TestCase(file_times_select_created_accessed_and_modified)
    {
        create_test_file(TestFile);
    #if !_MSC_VER // distinct atime and mtime catch a swapped selector
        const utimbuf times { 1'000'000, 2'000'000 };
        AssertThat(utime(TestFile.c_str(), &times), 0);
    #endif
        time_t created, accessed, modified;
        Assert(file_info(TestFile, nullptr, &created, &accessed, &modified));
        AssertThat(file_created(TestFile), created);
        AssertThat(file_accessed(TestFile), accessed);
        AssertThat(file_modified(TestFile), modified);
    #if !_MSC_VER
        AssertThat(accessed, time_t(1'000'000));
        AssertThat(modified, time_t(2'000'000));
    #endif
        AssertThat(file_modified(path_combine(TestDir, "missing")), time_t(0));
    }

#if __linux__ && !RPP_ANDROID && !OCLEA && !__EMSCRIPTEN__
    TestCase(dir_iterator_classifies_each_entry_type)
    {
        Assert(create_folder(TestDir));
        create_test_file(path_combine(TestDir, "file"));
        Assert(create_folder(path_combine(TestDir, "dir")));
        AssertThat(symlink("file", path_combine(TestDir, "link").c_str()), 0);
        AssertThat(mkfifo(path_combine(TestDir, "fifo").c_str(), 0600), 0);
        for (bool unknown_type : {false, true}) // true takes the lstat() path of a file system which gives DT_UNKNOWN
        {
            dir_iter_ignores_d_type = unknown_type;
            int entries = 0;
            for (auto e : dir_iterator{TestDir})
            {
                AssertThat(e.is_file(), e.name == "file");
                AssertThat(e.is_dir(), e.name == "dir");
                AssertThat(e.is_symlink(), e.name == "link");
                AssertThat(e.is_device(), e.name == "fifo");
                ++entries;
            }
            dir_iter_ignores_d_type = false;
            AssertThat(entries, 4);
        }
    }
#endif

    TestCase(size)
    {
        create_test_file(TestFile);
        AssertThat(file_size(TestFile), TestFileSize);
        AssertThat(file_sizel(TestFile), (int64)TestFileSize);
    }

#if RPP_ENABLE_UNICODE
    TestCase(size_utf16)
    {
        prepare_unicode_file_paths();
        create_test_file(TestFile);
        create_test_file(TestUnicodeFile);
        AssertThat(file_size(TestFile), TestFileSize);
        AssertThat(file_sizel(TestFile), (int64)TestFileSize);
        AssertThat(file_size(TestUnicodeFile), TestFileSize);
        AssertThat(file_sizel(TestUnicodeFile), (int64)TestFileSize);
    }
#endif

    TestCase(write_size_sanity)
    {
        Assert(create_folder(TestDir));
        file f = { TestDir + "/_size_sanity_test.txt", file::CREATENEW };
        Assert(f.good());
        int expectedSize = 0;
        srand((uint)time(nullptr));
        for (int i = 0; i < 10; ++i)
        {
            int randCount = rand() % 8192;
            auto data = std::vector<char>(randCount, 'A');
            int written = f.write(data.data(), (int)data.size());
            AssertThat(written, randCount);
            expectedSize += randCount;
        }

        f.flush(); // flush before size() so fstat sees the written data
        int fileSize = f.size();
        AssertThat(fileSize, expectedSize);
        f.close();
    }

    TestCase(size_of_a_read_only_file_keeps_its_read_buffer)
    {
        Assert(create_folder(TestDir));
        const std::string path = TestDir + "/_size_read_test.txt";
        AssertThat(file::write_new(path, "abcdefgh"), 8);
        file input{ path, file::READONLY };
        char ch = 0;
        AssertThat(input.read(&ch, 1), 1);
    #if __linux__ && !RPP_ANDROID // a seek drops the stdio read buffer, and the seek back refills it with a read()
        auto read_calls = []() -> int64
        {
            const std::string io = file::read_all_text("/proc/thread-self/io");
            return rpp::strview{io}.skip_after("syscr:").trim().to_int64();
        };
        const int64 before = read_calls();
        const int64 overhead = read_calls() - before;
        const int64 baseline = read_calls();
        AssertThat(input.size(), 8);
        AssertThat(input.sizel(), int64(8));
        AssertThat(read_calls() - baseline, overhead);
    #else
        AssertThat(input.size(), 8);
        AssertThat(input.sizel(), int64(8));
    #endif
        AssertThat(input.read(&ch, 1), 1);
        AssertThat(ch, 'b');
        AssertThat(input.tell(), 2);
    }

#if !RPP_ANDROID && !TARGET_OS_IPHONE // fstat() serves every size query there, and it misses a buffered write
    TestCase(size_of_a_writable_file_counts_a_buffered_write)
    {
        Assert(create_folder(TestDir));
        file output{ TestDir + "/_size_write_test.txt", file::CREATENEW };
        AssertThat(output.write("12345", 5), 5);
        AssertThat(output.size(), 5);
        AssertThat(output.sizel(), int64(5));
    }
#endif

    TestCase(create_delete_folder)
    {
        AssertFalse(create_folder("")); // this is most likely a programming error, so give false
        AssertTrue(create_folder("./")); // because "./" always exists, it should return true

        // these tests are extremely volatile, don't run without a step-in debugger
        //Assert(create_folder("dangerous"));
        //Assert(change_dir("dangerous"));
        //Assert(delete_folder("", true) == false); // can delete system root dir
        //Assert(delete_folder("./", true) == false); // may accidentally delete current folder
        //Assert(change_dir(".."));
        //Assert(delete_folder("dangerous"));

        Assert(create_folder(TestDir+"/folder/path"));
        Assert(folder_exists(TestDir+"/folder/path"));
        Assert(delete_folder(TestDir+"/", delete_mode::recursive));
        Assert(!folder_exists(TestDir));

        Assert(create_folder(TestDir+"/folder/path"));
        Assert(folder_exists(TestDir+"/folder/path"));
        Assert(delete_folder(TestDir, delete_mode::recursive));
        Assert(!folder_exists(TestDir));

        Assert(create_folder(TestDir+"/folder/path/"));
        Assert(folder_exists(TestDir+"/folder/path/"));
        Assert(delete_folder(TestDir, delete_mode::recursive));
        Assert(!folder_exists(TestDir));
    }

    // no parent on the path exists, so create_folder() starts at the root slash
    TestCase(create_folder_with_no_existing_parent)
    {
    #if _MSC_VER || __EMSCRIPTEN__ // only here can a user write to the root folder
        const std::string root_dir = "/_rpp_test_root_dir";
        if (folder_exists(root_dir))
            delete_folder(root_dir, delete_mode::recursive);
        AssertTrue(create_folder(root_dir + "/sub"));
        AssertTrue(folder_exists(root_dir + "/sub"));
        AssertTrue(delete_folder(root_dir, delete_mode::recursive));
    #endif
    }

    TestCase(preallocate_extends_the_file)
    {
        file f { TestFile, file::CREATENEW };
        AssertTrue(f.good());
    #if _MSC_VER
        AssertFalse(f.preallocate(4096)); // not implemented on Windows
    #else
        AssertTrue(f.preallocate(4096));
        AssertThat(f.size(), 4096);
    #endif
    }

    // fallocate mode 0 never shrinks a file, so a smaller preallocation keeps the data past it
    TestCase(preallocate_keeps_the_data_of_a_larger_file)
    {
    #if !_MSC_VER // preallocate() is not implemented on Windows
        file f { TestFile, file::CREATENEW };
        AssertTrue(f.good());
        const std::string data(8192, 'x');
        AssertThat(f.write(data.data(), static_cast<int>(data.size())), 8192);
        f.flush();
        AssertTrue(f.preallocate(4096));
        AssertThat(f.size(), 8192);
        AssertThat(file::read_all_text(TestFile), data);
    #endif
    }

    // a sparse file has a length but no blocks, so a preallocation inside that length still reserves the blocks
    TestCase(preallocate_reserves_the_blocks_of_a_sparse_file)
    {
    #if !_MSC_VER // preallocate() is not implemented on Windows
        file f { TestFile, file::CREATENEW };
        AssertTrue(f.good());
        f.truncate(8192);
        AssertTrue(f.preallocate(4096));
        AssertThat(f.size(), 8192);
        struct stat st {};
        AssertThat(stat(TestFile.c_str(), &st), 0);
        AssertGreaterOrEqual(int64(st.st_blocks) * 512, 4096);
    #endif
    }

    TestCase(sync_writes_the_buffered_data_to_the_file)
    {
        file f { TestFile, file::READWRITE }; // the DELETE access of CREATENEW on Windows denies the second open
        AssertTrue(f.good());
        AssertThat(f.write(strview{"synced"}), 6);
    #if __EMSCRIPTEN__
        AssertFalse(f.sync()); // no storage device holds the data
    #else
        AssertTrue(f.sync());
    #endif
        AssertThat(file::read_all_text(TestFile), std::string{"synced"}); // a second handle sees the bytes
        f.close();
        AssertFalse(f.sync());
    }

#if RPP_ENABLE_UNICODE
    TestCase(create_delete_folder_utf16)
    {
        prepare_unicode_file_paths();
    
        AssertFalse(create_folder(u""_sv)); // this is most likely a programming error, so give false
        AssertTrue(create_folder(u"./"_sv)); // because "./" always exists, it should return true

        Assert(create_folder(TestUnicodeDir + u"/folder/path"_sv));
        Assert(folder_exists(TestUnicodeDir + u"/folder/path"_sv));
        Assert(delete_folder(TestUnicodeDir + u"/", delete_mode::recursive));
        Assert(!folder_exists(TestUnicodeDir));

        Assert(create_folder(TestUnicodeDir + u"/folder/path"_sv));
        Assert(folder_exists(TestUnicodeDir + u"/folder/path"_sv));
        Assert(delete_folder(TestUnicodeDir, delete_mode::recursive));
        Assert(!folder_exists(TestUnicodeDir));

        Assert(create_folder(TestUnicodeDir + u"/folder/path/"_sv));
        Assert(folder_exists(TestUnicodeDir + u"/folder/path/"_sv));
        Assert(delete_folder(TestUnicodeDir, delete_mode::recursive));
        Assert(!folder_exists(TestUnicodeDir));
    }
#endif

    TestCase(path_utils)
    {
        AssertThat(merge_dirups("../lib/../bin/file.txt"), "../bin/file.txt");
        AssertThat(merge_dirups("/home/user/../x"), "/home/x");
        AssertThat(merge_dirups("a//b/../c/"), "a/c/");

        AssertThat(file_name("/root/dir/file.ext"   ), "file");
        AssertThat(file_name("/root/dir/file"       ), "file");
        AssertThat(file_name("/root/dir/"           ), "");
        AssertThat(file_name("file.ext"             ), "file");
        AssertThat(file_name(""                     ), "");

        AssertThat(file_nameext("/root/dir/file.ext"), "file.ext");
        AssertThat(file_nameext("/root/dir/file"    ), "file");
        AssertThat(file_nameext("/root/dir/"        ), "");
        AssertThat(file_nameext("file.ext"          ), "file.ext");
        AssertThat(file_nameext(""                  ), "");

        AssertThat(file_ext("/root/dir/file.ext"), "ext");
        AssertThat(file_ext("/root/dir/file"    ), "");
        AssertThat(file_ext("/root/dir/"        ), "");
        AssertThat(file_ext("file.ext"          ), "ext");
        AssertThat(file_ext("/.git/f.reallylong"), "");
        AssertThat(file_ext("/.git/filewnoext"  ), "");
        AssertThat(file_ext(""                  ), "");

        AssertThat(file_replace_ext("/dir/file.old", "new"), "/dir/file.new");
        AssertThat(file_replace_ext("/dir/file",     "new"), "/dir/file.new");
        AssertThat(file_replace_ext("/dir/",         "new"), "/dir/");
        AssertThat(file_replace_ext("file.old",      "new"), "file.new");
        AssertThat(file_replace_ext("",              "new"), "");

        AssertThat(folder_name("/root/dir/file.ext" ), "dir");
        AssertThat(folder_name("/root/dir/file"     ), "dir");
        AssertThat(folder_name("/root/dir/"         ), "dir");
        AssertThat(folder_name("dir/"               ), "dir");
        AssertThat(folder_name("file.ext"           ), "");
        AssertThat(folder_name(""                   ), "");

        AssertThat(folder_path("/root/dir/file.ext" ), "/root/dir/");
        AssertThat(folder_path("/root/dir/file"     ), "/root/dir/");
        AssertThat(folder_path("/root/dir/"         ), "/root/dir/");
        AssertThat(folder_path("dir/"               ), "dir/");
        AssertThat(folder_path("file.ext"           ), "");
        AssertThat(folder_path(""                   ), "");

        AssertThat(normalized("/root\\dir\\file.ext", '/'), "/root/dir/file.ext");
        AssertThat(normalized("\\root/dir/file.ext",  '/'), "/root/dir/file.ext");

        AssertThat(normalized("/root\\dir\\file.ext", '\\'), "\\root\\dir\\file.ext");
        AssertThat(normalized("\\root/dir/file.ext",  '\\'), "\\root\\dir\\file.ext");
    }

#if RPP_ENABLE_UNICODE
    TestCase(path_utils_utf16)
    {
        AssertThat(merge_dirups(u"../lib/../bin/file.txt"_sv), u"../bin/file.txt"_sv);

        AssertThat(file_name(u"/root/dir/file.ext"_sv   ), u"file"_sv);
        AssertThat(file_name(u"/root/dir/file"_sv       ), u"file"_sv);
        AssertThat(file_name(u"/root/dir/"_sv           ), u""_sv);
        AssertThat(file_name(u"file.ext"_sv             ), u"file"_sv);
        AssertThat(file_name(u""_sv                     ), u""_sv);

        AssertThat(file_nameext(u"/root/dir/file.ext"_sv), u"file.ext"_sv);
        AssertThat(file_nameext(u"/root/dir/file"_sv    ), u"file"_sv);
        AssertThat(file_nameext(u"/root/dir/"_sv        ), u""_sv);
        AssertThat(file_nameext(u"file.ext"_sv          ), u"file.ext"_sv);
        AssertThat(file_nameext(u""_sv                  ), u""_sv);

        AssertThat(file_ext(u"/root/dir/file.ext"_sv), u"ext"_sv);
        AssertThat(file_ext(u"/root/dir/file"_sv    ), u""_sv);
        AssertThat(file_ext(u"/root/dir/"_sv        ), u""_sv);
        AssertThat(file_ext(u"file.ext"_sv          ), u"ext"_sv);
        AssertThat(file_ext(u"/.git/f.reallylong"_sv), u""_sv);
        AssertThat(file_ext(u"/.git/filewnoext"_sv  ), u""_sv);
        AssertThat(file_ext(u""_sv                  ), u""_sv);

        AssertThat(file_replace_ext(u"/dir/file.old"_sv, u"new"_sv), u"/dir/file.new"_sv);
        AssertThat(file_replace_ext(u"/dir/file"_sv,     u"new"_sv), u"/dir/file.new"_sv);
        AssertThat(file_replace_ext(u"/dir/"_sv,         u"new"_sv), u"/dir/"_sv);
        AssertThat(file_replace_ext(u"file.old"_sv,      u"new"_sv), u"file.new"_sv);
        AssertThat(file_replace_ext(u""_sv,              u"new"_sv), u""_sv);

        AssertThat(folder_name(u"/root/dir/file.ext"_sv ), u"dir"_sv);
        AssertThat(folder_name(u"/root/dir/file"_sv     ), u"dir"_sv);
        AssertThat(folder_name(u"/root/dir/"_sv         ), u"dir"_sv);
        AssertThat(folder_name(u"dir/"_sv               ), u"dir"_sv);
        AssertThat(folder_name(u"file.ext"_sv           ), u""_sv);
        AssertThat(folder_name(u""_sv                   ), u""_sv);

        AssertThat(folder_path(u"/root/dir/file.ext"_sv ), u"/root/dir/"_sv);
        AssertThat(folder_path(u"/root/dir/file"_sv     ), u"/root/dir/"_sv);
        AssertThat(folder_path(u"/root/dir/"_sv         ), u"/root/dir/"_sv);
        AssertThat(folder_path(u"dir/"_sv               ), u"dir/"_sv);
        AssertThat(folder_path(u"file.ext"_sv           ), u""_sv);
        AssertThat(folder_path(u""_sv                   ), u""_sv);

        AssertThat(normalized(u"/root\\dir\\file.ext"_sv, '/'), u"/root/dir/file.ext"_sv);
        AssertThat(normalized(u"\\root/dir/file.ext"_sv,  '/'), u"/root/dir/file.ext"_sv);
    }
#endif

    TestCase(path_combine2)
    {
        AssertThat(path_combine("tmp",  "file.txt" ), "tmp/file.txt");
        AssertThat(path_combine("tmp/", "file.txt" ), "tmp/file.txt");
        AssertThat(path_combine("tmp/", "/file.txt"), "tmp/file.txt");
        AssertThat(path_combine("tmp/", "/folder//"), "tmp/folder");
        AssertThat(path_combine("tmp/", ""         ), "tmp");
        AssertThat(path_combine("tmp",  ""         ), "tmp");
        AssertThat(path_combine("",     "tmp"      ), "tmp");
        AssertThat(path_combine("",     "/tmp"     ), "tmp");
        AssertThat(path_combine("",     "/tmp/"    ), "tmp");
        AssertThat(path_combine("",     ""         ), "");
    }

#if RPP_ENABLE_UNICODE
    TestCase(path_combine2_utf16)
    {
        AssertThat(path_combine(u"tmp"_sv,  u"file.txt"_sv ), u"tmp/file.txt");
        AssertThat(path_combine(u"tmp/"_sv, u"file.txt"_sv ), u"tmp/file.txt");
        AssertThat(path_combine(u"tmp/"_sv, u"/file.txt"_sv), u"tmp/file.txt");
        AssertThat(path_combine(u"tmp/"_sv, u"/folder//"_sv), u"tmp/folder");
        AssertThat(path_combine(u"tmp/"_sv, u""_sv         ), u"tmp");
        AssertThat(path_combine(u"tmp"_sv,  u""_sv         ), u"tmp");
        AssertThat(path_combine(u""_sv,     u"tmp"_sv      ), u"tmp");
        AssertThat(path_combine(u""_sv,     u"/tmp"_sv     ), u"tmp");
        AssertThat(path_combine(u""_sv,     u"/tmp/"_sv    ), u"tmp");
        AssertThat(path_combine(u""_sv,     u""_sv         ), u"");
    }
#endif
    
    TestCase(path_combine3)
    {
        AssertThat(path_combine("tmp",  "path", "file.txt" ), "tmp/path/file.txt");
        AssertThat(path_combine("tmp/", "path", "file.txt" ), "tmp/path/file.txt");
        AssertThat(path_combine("tmp/", "path/", "file.txt" ),"tmp/path/file.txt");
        AssertThat(path_combine("tmp/", "path", "/file.txt"), "tmp/path/file.txt");
        AssertThat(path_combine("tmp/", "path", "/folder//"), "tmp/path/folder");
        AssertThat(path_combine("tmp/", "/path/", "/folder//"), "tmp/path/folder");
        AssertThat(path_combine("tmp/", "path", ""         ), "tmp/path");
        AssertThat(path_combine("tmp/", "path/", ""        ), "tmp/path");
        AssertThat(path_combine("tmp",  "",     ""         ), "tmp");
        AssertThat(path_combine("",     "",     "tmp"      ), "tmp");
        AssertThat(path_combine("",     "",     "/tmp"     ), "tmp");
        AssertThat(path_combine("",     "",     "/tmp/"    ), "tmp");
        AssertThat(path_combine("",     "/",     "tmp"     ), "tmp");
        AssertThat(path_combine("",     "/",     "/tmp"    ), "tmp");
        AssertThat(path_combine("",     "/",     "/tmp/"   ), "tmp");
        AssertThat(path_combine("",     "",     ""         ), "");
    }
    
#if RPP_ENABLE_UNICODE
    TestCase(path_combine3_utf16)
    {
        AssertThat(path_combine(u"tmp"_sv,  u"path"_sv, u"file.txt"_sv ), u"tmp/path/file.txt");
        AssertThat(path_combine(u"tmp/"_sv, u"path"_sv, u"file.txt"_sv ), u"tmp/path/file.txt");
        AssertThat(path_combine(u"tmp/"_sv, u"path/"_sv, u"file.txt"_sv ),u"tmp/path/file.txt");
        AssertThat(path_combine(u"tmp/"_sv, u"path"_sv, u"/file.txt"_sv), u"tmp/path/file.txt");
        AssertThat(path_combine(u"tmp/"_sv, u"path"_sv, u"/folder//"_sv), u"tmp/path/folder");
        AssertThat(path_combine(u"tmp/"_sv, u"/path/"_sv, u"/folder//"_sv), u"tmp/path/folder");
        AssertThat(path_combine(u"tmp/"_sv, u"path"_sv, u""_sv         ), u"tmp/path");
        AssertThat(path_combine(u"tmp/"_sv, u"path/"_sv, u""_sv        ), u"tmp/path");
        AssertThat(path_combine(u"tmp"_sv,  u""_sv     , u""_sv         ), u"tmp");
        AssertThat(path_combine(u""_sv,     u""_sv     , u"tmp"_sv      ), u"tmp");
        AssertThat(path_combine(u""_sv,     u""_sv     , u"/tmp"_sv     ), u"tmp");
        AssertThat(path_combine(u""_sv,     u""_sv     , u"/tmp/"_sv    ), u"tmp");
        AssertThat(path_combine(u""_sv,     u"/"_sv    , u"tmp"_sv      ), u"tmp");
        AssertThat(path_combine(u""_sv,     u"/"_sv    , u"/tmp"_sv     ), u"tmp");
        AssertThat(path_combine(u""_sv,     u"/"_sv    , u"/tmp/"_sv    ), u"tmp");
        AssertThat(path_combine(u""_sv,     u""_sv     , u""_sv         ), u"");
    }
#endif

    template<typename StringT, typename String2T>
    static bool contains(const std::vector<StringT>& v, const String2T& s)
    {
        for (const StringT& item : v)
            if (item == s) return true;
        return false;
    }

    static void print_paths(const char* what, const std::vector<string>& paths)
    {
        for (size_t i = 0; i < paths.size(); ++i) {
            print_info("%s[%zu] = '%s'\n", what, i, paths[i].c_str());
        }
    }
#if RPP_ENABLE_UNICODE
    static void print_paths(const char* what, const std::vector<ustring>& paths)
    {
        for (size_t i = 0; i < paths.size(); ++i) {
            print_info("%s[%zu] = '%s'\n", what, i, rpp::to_string(paths[i]).c_str());
        }
    }
#endif // RPP_ENABLE_UNICODE

    static std::vector<char> generate_test_data(int size)
    {
        std::vector<char> result(size);
        // Fill with random alphanumeric characters to enable content validation
        const char alphanumeric[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
        const int alphanumeric_len = std::size(alphanumeric) - 1; // -1 for null terminator
        srand((unsigned int)time(nullptr));
        for (int i = 0; i < size; ++i) {
            result[i] = alphanumeric[rand() % alphanumeric_len];
        }
        return result;
    }

    TestCase(file_and_folder_listing)
    {
        std::string originalDir = rpp::working_dir();
        Assert(create_folder(TestDir+"/folder/path"));
        Assert(rpp::change_dir(TestDir));
        file::write_new("folder/test1.txt",      "text1");
        file::write_new("folder/path/test2.txt", "text2");
        file::write_new("folder/path/test3.txt", "text3");
        file::write_new("folder/path/dummy.obj", "dummy");

        // TEST: list_files (names only)
        std::vector<std::string> relpaths = list_files("folder/path", ".txt");
        print_paths("relpaths", relpaths);
        AssertThat(relpaths.size(), 2u);
        Assert(contains(relpaths, "test2.txt"));
        Assert(contains(relpaths, "test3.txt"));

        // TEST: list_files dir_relpath_combine (relative to folder/path)
        std::vector<std::string> relpaths_r = list_files("folder/path", ".txt", rpp::dir_relpath_combine);
        print_paths("relpaths_r", relpaths_r);
        AssertThat(relpaths_r.size(), 2u);
        Assert(contains(relpaths_r, "folder/path/test2.txt"));
        Assert(contains(relpaths_r, "folder/path/test3.txt"));

        // TEST: list_files dir_recursive
        std::vector<std::string> relpaths2 = list_files("", ".txt", rpp::dir_recursive);
        print_paths("relpaths2", relpaths2);
        AssertThat(relpaths2.size(), 3u);
        Assert(contains(relpaths2, "folder/test1.txt"));
        Assert(contains(relpaths2, "folder/path/test2.txt"));
        Assert(contains(relpaths2, "folder/path/test3.txt"));

        // TEST: list_files dir_fullpath
        std::string fullpath = full_path(TestDir);
        std::vector<std::string> fullpaths = list_files("folder/path", ".txt", rpp::dir_fullpath);
        print_paths("fullpaths", fullpaths);
        AssertThat(fullpaths.size(), 2u);
        Assert(contains(fullpaths, path_combine(fullpath,"folder/path/test2.txt")));
        Assert(contains(fullpaths, path_combine(fullpath,"folder/path/test3.txt")));

        std::vector<std::string> fullpaths2 = list_files("folder", ".txt", rpp::dir_fullpath);
        print_paths("fullpaths2", fullpaths2);
        AssertThat(fullpaths2.size(), 1u);
        Assert(contains(fullpaths2, path_combine(fullpath,"folder/test1.txt")));

        // TEST: list_files dir_fullpath_recursive from a relative root, which the top call resolves once
        std::vector<std::string> fullpaths4 = list_files("folder", ".txt", rpp::dir_fullpath_recursive);
        AssertThat(fullpaths4.size(), 3u);
        Assert(contains(fullpaths4, path_combine(fullpath,"folder/test1.txt")));
        Assert(contains(fullpaths4, path_combine(fullpath,"folder/path/test2.txt")));
        Assert(contains(fullpaths4, path_combine(fullpath,"folder/path/test3.txt")));
        AssertThat(list_files("missing", ".txt", rpp::dir_fullpath_recursive).size(), 0u);

        // TEST: list_files dir_fullpath_recursive
        std::vector<std::string> fullpaths3 = list_files("", ".txt", rpp::dir_fullpath_recursive);
        print_paths("fullpaths3", fullpaths3);
        AssertThat(fullpaths3.size(), 3u);
        Assert(contains(fullpaths3, path_combine(fullpath,"folder/test1.txt")));
        Assert(contains(fullpaths3, path_combine(fullpath,"folder/path/test2.txt")));
        Assert(contains(fullpaths3, path_combine(fullpath,"folder/path/test3.txt")));

        // TEST: list_dirs_relpath (relative to folder)
        std::vector<std::string> dirs_r = list_dirs("folder", rpp::dir_relpath_combine_recursive);
        print_paths("dirs_r", dirs_r);
        Assert(contains(dirs_r, "folder/path"));

        // TEST: list_alldir dir_recursive
        std::vector<std::string> dirs, files; // NOLINT(readability-isolate-declaration)
        list_alldir(dirs, files, "", rpp::dir_recursive);
        print_paths("dirs", dirs);
        print_paths("files", files);
        Assert(contains(dirs, "folder"));
        Assert(contains(dirs, "folder/path"));
        Assert(contains(files, "folder/test1.txt"));
        Assert(contains(files, "folder/path/test2.txt"));
        Assert(contains(files, "folder/path/test3.txt"));
        Assert(contains(files, "folder/path/dummy.obj"));

        Assert(rpp::change_dir(originalDir));
        Assert(delete_folder(TestDir+"/", delete_mode::recursive));
    }

    // a full-path listing resolves its deep root once, so it costs about as much as a listing which prefixes the same root
    TestCase(recursive_full_path_listing_resolves_its_root_once)
    {
        Assert(create_folder(TestDir));
        const std::string base = full_path(TestDir); // the listing which prefixes the root takes it as given
        AssertNotEqual(base, std::string{});
        const std::string root = base + "/a/b/c/d/e/f/g/h/i/j/k/l/root";
        constexpr int NUM_DIRS = 100;
        for (int i = 0; i < NUM_DIRS; ++i)
            Assert(create_folder(path_combine(root, "child" + std::to_string(i))));
        size_t relative_count = 0;
        size_t full_count = 0;
        const double relative = best_of_3([&]
        {
            rpp::Timer timer;
            relative_count = list_dirs(root, rpp::dir_relpath_combine_recursive).size();
            return timer.elapsed_micros();
        });
        const double full = best_of_3([&]
        {
            rpp::Timer timer;
            full_count = list_dirs(root, rpp::dir_fullpath_recursive).size();
            return timer.elapsed_micros();
        });
        AssertThat(relative_count, size_t(NUM_DIRS));
        AssertThat(full_count, size_t(NUM_DIRS));
        AssertLess(full, relative * 2.0);
        Assert(delete_folder(TestDir, delete_mode::recursive));
    }

#if RPP_ENABLE_UNICODE
    TestCase(file_and_folder_listing_utf16)
    {
        prepare_unicode_file_paths();
        ustring originalDir = rpp::working_diru();
        AssertTrue(create_folder(TestUnicodeDir+u"/folder/path"_sv));
        AssertTrue(rpp::change_dir(TestUnicodeDir));
        file::write_new(u"folder/test1.txt"_sv,      "text1");
        file::write_new(u"folder/path/test2.txt"_sv, "text2");
        file::write_new(u"folder/path/test3.txt"_sv, "text3");
        file::write_new(u"folder/path/dummy.obj"_sv, "dummy");

        // TEST: list_files (names only)
        std::vector<ustring> relpaths = list_files(u"folder/path"_sv, u".txt"_sv);
        print_paths("relpaths", relpaths);
        AssertThat(relpaths.size(), 2u);
        Assert(contains(relpaths, u"test2.txt"_sv));
        Assert(contains(relpaths, u"test3.txt"_sv));

        // TEST: list_files dir_relpath_combine (relative to folder/path)
        std::vector<ustring> relpaths_r = list_files(u"folder/path"_sv, u".txt"_sv, rpp::dir_relpath_combine);
        print_paths("relpaths_r", relpaths_r);
        AssertThat(relpaths_r.size(), 2u);
        Assert(contains(relpaths_r, u"folder/path/test2.txt"_sv));
        Assert(contains(relpaths_r, u"folder/path/test3.txt"_sv));

        // TEST: list_files dir_recursive
        std::vector<ustring> relpaths2 = list_files(u""_sv, u".txt"_sv, rpp::dir_recursive);
        print_paths("relpaths2", relpaths2);
        AssertThat(relpaths2.size(), 3u);
        Assert(contains(relpaths2, u"folder/test1.txt"_sv));
        Assert(contains(relpaths2, u"folder/path/test2.txt"_sv));
        Assert(contains(relpaths2, u"folder/path/test3.txt"_sv));

        // TEST: list_files dir_fullpath
        ustring fullpath = full_path(TestUnicodeDir);
        std::vector<ustring> fullpaths = list_files(u"folder/path"_sv, u".txt"_sv, rpp::dir_fullpath);
        print_paths("fullpaths", fullpaths);
        AssertThat(fullpaths.size(), 2u);
        Assert(contains(fullpaths, path_combine(fullpath, u"folder/path/test2.txt"_sv)));
        Assert(contains(fullpaths, path_combine(fullpath, u"folder/path/test3.txt"_sv)));

        std::vector<ustring> fullpaths2 = list_files(u"folder"_sv, u".txt"_sv, rpp::dir_fullpath);
        print_paths("fullpaths2", fullpaths2);
        AssertThat(fullpaths2.size(), 1u);
        Assert(contains(fullpaths2, path_combine(fullpath, u"folder/test1.txt"_sv)));

        // TEST: list_files dir_fullpath_recursive
        std::vector<ustring> fullpaths3 = list_files(u""_sv, u".txt", rpp::dir_fullpath_recursive);
        print_paths("fullpaths3", fullpaths3);
        AssertThat(fullpaths3.size(), 3u);
        Assert(contains(fullpaths3, path_combine(fullpath, u"folder/test1.txt")));
        Assert(contains(fullpaths3, path_combine(fullpath, u"folder/path/test2.txt")));
        Assert(contains(fullpaths3, path_combine(fullpath, u"folder/path/test3.txt")));

        // TEST: list_dirs_relpath (relative to folder)
        std::vector<ustring> dirs_r = list_dirs(u"folder"_sv, rpp::dir_relpath_combine_recursive);
        print_paths("dirs_r", dirs_r);
        Assert(contains(dirs_r, u"folder/path"));

        // TEST: list_alldir dir_recursive
        std::vector<ustring> dirs, files; // NOLINT(readability-isolate-declaration)
        list_alldir(dirs, files, u""_sv, rpp::dir_recursive);
        print_paths("dirs", dirs);
        print_paths("files", files);
        Assert(contains(dirs, u"folder"));
        Assert(contains(dirs, u"folder/path"));
        Assert(contains(files, u"folder/test1.txt"));
        Assert(contains(files, u"folder/path/test2.txt"));
        Assert(contains(files, u"folder/path/test3.txt"));
        Assert(contains(files, u"folder/path/dummy.obj"));

        Assert(rpp::change_dir(originalDir));
        Assert(delete_folder(TestDir+"/", delete_mode::recursive));
    }
#endif 

    TestCase(system_dirs)
    {
        print_info("working_dir: \"%s\"\n", working_dir().c_str());
        print_info("module_dir:  \"%s\"\n", module_dir().c_str());
        print_info("module_path: \"%s\"\n", module_path().c_str());
        print_info("temp_dir:    \"%s\"\n", temp_dir().c_str());
        print_info("home_dir:    \"%s\"\n", home_dir().c_str());

        const auto last = [](const std::string& s) -> char { return s.back(); };
        AssertThat(last(working_dir()), '/');
        AssertThat(last(module_dir()), '/');
        AssertThat(last(temp_dir()), '/');
        AssertThat(last(home_dir()), '/');
    }

#if !_WIN32
    TestCase(home_dir_leaves_the_environment_unchanged)
    {
        const char* home = getenv("HOME");
        const std::string saved = home ? home : "";
        setenv("HOME", "/tmp/rpp_home", 1);
        AssertThat(home_dir(), "/tmp/rpp_home/");
        AssertThat(std::string{getenv("HOME")}, "/tmp/rpp_home");
        if (home) setenv("HOME", saved.c_str(), 1);
        else unsetenv("HOME");
    }
#endif

#if __linux__
    // a /proc file reports size 0, so read_all() must read it to EOF
    TestCase(read_all_reads_a_proc_file_to_the_end)
    {
        load_buffer buf = file::read_all("/proc/self/status");
        AssertGreater(buf.size(), 0);
        AssertTrue(strview(buf.data(), buf.size()).starts_with("Name:"));
        AssertTrue(buf.data() && buf.data()[buf.size()] == '\0');
        // a short input fills only the stack chunk, so its string takes the exact size, not a whole chunk
        const std::string stat = file::read_all_text("/proc/self/stat");
        AssertGreater(stat.size(), size_t(0));
        AssertLess(stat.capacity(), size_t(1024));
    }
#endif

    // an empty input takes the read-to-EOF path, which must not allocate before the first byte arrives
    TestCase(reading_an_empty_file_allocates_nothing)
    {
        Assert(create_folder(TestDir));
        const std::string empty = path_combine(TestDir, "empty.txt");
        Assert(file::write_new(empty, "") == 0);
        AssertTrue(file::read_all(empty).data() == nullptr);
        AssertLess(file::read_all_text(empty).capacity(), size_t(64));
    }

    TestCase(write_new_tells_an_empty_payload_from_a_failed_open)
    {
        Assert(create_folder(TestDir));
        const std::string parent = path_combine(TestDir, "parent.txt");
        const std::string child = path_combine(parent, "child.txt"); // the parent is a file, so the open fails
        AssertThat(file::write_new(parent, ""), 0);
        AssertThat(file::write_new(child, ""), -1);
        AssertThat(file::write_new(child, "abc"), -1);
        AssertTrue(file::write_all(parent, ""));
        AssertTrue(file::write_all(parent, "abc"));
        AssertFalse(file::write_all(child, ""));
        AssertFalse(file::write_all(child, "abc"));
    #if __linux__ // /dev/full takes the open and fails the flush with ENOSPC
        AssertThat(file::write_new("/dev/full", "abc"), -1);
        AssertFalse(file::write_all("/dev/full", "abc"));
    #endif
    }

#if !_WIN32 && !__EMSCRIPTEN__ // the Emscripten file system has no FIFO
    // a FIFO has no size, so read_all() and read_text() must grow past the first chunk
    TestCase(read_all_reads_a_fifo_longer_than_one_chunk)
    {
        Assert(create_folder(TestDir));
        const std::string fifo = path_combine(TestDir, "fifo");
        AssertThat(mkfifo(fifo.c_str(), 0600), 0);
        std::string payload(10000, 'x');
        auto feed = [&] { return std::thread{[&] {
            int fd = ::open(fifo.c_str(), O_WRONLY);
            (void)!::write(fd, payload.data(), payload.size());
            ::close(fd);
        }}; };
        std::thread writer = feed();
        load_buffer buf = file::read_all(fifo);
        writer.join();
        AssertThat(std::string(buf.data(), size_t(buf.size())), payload);
        writer = feed();
        AssertThat(file::read_all_text(fifo), payload);
        writer.join();
        // an input which ends at the end of the first chunk takes no second chunk
        payload.resize(4096);
        writer = feed();
        std::string text = file::read_all_text(fifo);
        writer.join();
        AssertThat(text, payload);
        AssertLess(text.capacity(), size_t(8192));
    }
#endif

#if _MSC_VER
    // a named pipe has no position, so read_all() and read_text() must read it to EOF past the first chunk
    TestCase(read_all_reads_a_named_pipe_longer_than_one_chunk)
    {
        const char* pipe_name = "\\\\.\\pipe\\rpp_read_all_test";
        std::string payload(10000, 'x');
        auto feed = [&] {
            HANDLE pipe = CreateNamedPipeA(pipe_name, PIPE_ACCESS_OUTBOUND, PIPE_TYPE_BYTE | PIPE_WAIT, 1, 65536, 65536, 0, nullptr);
            AssertNotEqual(pipe, INVALID_HANDLE_VALUE);
            return std::thread{[&payload, pipe] {
                (void)ConnectNamedPipe(pipe, nullptr); // false with ERROR_PIPE_CONNECTED when the reader came first
                DWORD written = 0;
                (void)WriteFile(pipe, payload.data(), DWORD(payload.size()), &written, nullptr);
                (void)FlushFileBuffers(pipe); // returns after the reader took every byte
                CloseHandle(pipe);
            }};
        };
        std::thread writer = feed();
        load_buffer buf = file::read_all(pipe_name);
        writer.join();
        AssertThat(std::string(buf.data(), size_t(buf.size())), payload);
        writer = feed();
        AssertThat(file::read_all_text(pipe_name), payload);
        writer.join();
        // an input which ends at the end of the first chunk takes no second chunk
        payload.resize(4096);
        writer = feed();
        std::string text = file::read_all_text(pipe_name);
        writer.join();
        AssertThat(text, payload);
        AssertLess(text.capacity(), size_t(8192));
    }
#endif

#if !__EMSCRIPTEN__ // the wasm module is not a file in the virtual file system
    // test_obfuscated_string scans this file for plaintext, so it must name a real executable
    TestCase(module_path_names_the_running_executable)
    {
        std::string exe = module_path();
        AssertNotEqual(exe, std::string{});
        AssertTrue(file_exists(exe));
        AssertGreater(file_size(exe), 0);
        AssertThat(module_dir(), folder_path(strview{exe}));
    }
#endif

    // validate that UTF16 file paths work correctly
    TestCase(can_handle_utf8_file_paths)
    {
        prepare_unicode_file_paths();

        AssertTrue(file::write_all(TestFile, "abcdefgh"));
        AssertTrue(file_exists(TestFile));
        AssertThat(file::read_all_text(TestFile), "abcdefgh");
        AssertTrue(delete_file(TestFile));

        AssertTrue(create_folder(TestDir));
        AssertTrue(folder_exists(TestDir));
        AssertTrue(delete_folder(TestDir, delete_mode::recursive));
    }

#if RPP_ENABLE_UNICODE
    TestCase(can_handle_utf16_file_paths)
    {
        prepare_unicode_file_paths();

        AssertTrue(file::write_all(TestUnicodeFile, "abcdefgh"));
        AssertTrue(file_exists(TestUnicodeFile));
        AssertThat(file::read_all_text(TestUnicodeFile), "abcdefgh");
        AssertTrue(delete_file(TestUnicodeFile));

        // test that we can create a directory with unicode characters
        AssertTrue(create_folder(TestUnicodeDir));
        AssertTrue(folder_exists(TestUnicodeDir));
        AssertTrue(delete_folder(TestUnicodeDir, delete_mode::recursive));
    }
#endif 

    TestCase(rename_file_basic)
    {
        AssertTrue(file::write_all(TestFile, "rename_me"));
        std::string dest = path_combine(temp_dir(), "_rpp_test_renamed.txt");
        AssertTrue(rename_file(TestFile, dest));
        AssertFalse(file_exists(TestFile)); // original removed
        AssertTrue(file_exists(dest));
        AssertThat(file::read_all_text(dest), "rename_me");
        delete_file(dest);
    }

    TestCase(rename_file_overwrites_existing)
    {
        AssertTrue(file::write_all(TestFile, "original"));
        std::string dest = path_combine(temp_dir(), "_rpp_test_renamed.txt");
        AssertTrue(file::write_all(dest, "old_content"));
        AssertTrue(rename_file(TestFile, dest));
        AssertFalse(file_exists(TestFile));
        AssertThat(file::read_all_text(dest), "original");
        delete_file(dest);
    }

    TestCase(rename_file_nonexistent)
    {
        std::string src = path_combine(temp_dir(), "_rpp_no_such_file.txt");
        std::string dest = path_combine(temp_dir(), "_rpp_test_renamed.txt");
        AssertFalse(rename_file(src, dest));
        AssertFalse(file_exists(dest));
    }

    TestCase(move_file_is_rename)
    {
        AssertTrue(file::write_all(TestFile, "move_me"));
        std::string dest = path_combine(temp_dir(), "_rpp_test_moved.txt");
        AssertTrue(move_file(TestFile, dest));
        AssertFalse(file_exists(TestFile));
        AssertTrue(file_exists(dest));
        AssertThat(file::read_all_text(dest), "move_me");
        delete_file(dest);
    }

#if RPP_ENABLE_UNICODE
    TestCase(rename_file_unicode)
    {
        prepare_unicode_file_paths();
        AssertTrue(file::write_all(TestUnicodeFile, "unicode_rename"));
        rpp::ustring dest = path_combine(temp_diru(), u"_rpp_test_renamed_😀.txt");
        AssertTrue(rename_file(TestUnicodeFile, dest));
        AssertFalse(file_exists(TestUnicodeFile));
        AssertTrue(file_exists(dest));
        AssertThat(file::read_all_text(dest), "unicode_rename");
        delete_file(dest);
    }
#endif

    TestCase(truncate_front)
    {
        const int FILE_SIZE = 4096;
        const int TRUNCATE_SIZE = FILE_SIZE / 2;
        std::vector<char> testData = generate_test_data(FILE_SIZE);
        AssertThat(file::write_new(TestFile, testData.data(), (int)testData.size()), FILE_SIZE);

        file f { TestFile, file::READWRITE };
        f.truncate_front(TRUNCATE_SIZE);
        AssertThat(f.size(), TRUNCATE_SIZE);
        f.close();
        AssertThat(file_size(TestFile), TRUNCATE_SIZE);
        
        // Read file back and verify content matches the last portion of original data
        std::string content = file::read_all_text(TestFile);
        AssertThat((int)content.size(), TRUNCATE_SIZE);
        std::string expectedContent(testData.data() + FILE_SIZE - TRUNCATE_SIZE, TRUNCATE_SIZE);
        AssertThat(content, expectedContent);
    }

    TestCase(truncate_front_sb)
    {
        const int FILE_SIZE = 4 * 1024 * 1024;
        const int TRUNCATE_SIZE = FILE_SIZE / 2;
        std::vector<char> testData = generate_test_data(FILE_SIZE);
        AssertThat(file::write_new(TestFile, testData.data(), (int)testData.size()), FILE_SIZE);

        file f = { TestFile, file::READWRITE };
        f.truncate_front_sb(TRUNCATE_SIZE);
        AssertThat(f.size(), TRUNCATE_SIZE);
        f.close();
        
        // Verify file size on disk
        AssertThat(file_sizel(TestFile), (int64)TRUNCATE_SIZE);
        
        // Read file back and verify content matches the last portion of original data
        std::string content = file::read_all_text(TestFile);
        AssertThat((int)content.size(), TRUNCATE_SIZE);
        std::string expectedContent(testData.data() + FILE_SIZE - TRUNCATE_SIZE, TRUNCATE_SIZE);
        AssertThat(content, expectedContent);
    }

#if !__EMSCRIPTEN__ // flock() is a no-op stub there, so a second lock always succeeds
    // flock() and LockFileEx() lock per open handle, so a second handle in this process conflicts like another process
    TestCase(file_lock_second_lock_fails_while_first_lives)
    {
        file_lock first = file_lock::try_lock(TestFile);
        AssertTrue(first.is_locked());
        AssertTrue(file_exists(TestFile));
    #if !_MSC_VER
        const int fd_flags = fcntl(int(first.handle), F_GETFD);
        AssertNotEqual(fd_flags, -1);
        AssertTrue((fd_flags & FD_CLOEXEC) != 0); // an exec() child must not inherit the lock
    #endif

        file_lock second = file_lock::try_lock(TestFile);
        AssertFalse(second.is_locked());
        AssertTrue(first.is_locked());
    }
#endif

    TestCase(file_lock_relocks_after_first_is_destroyed)
    {
        {
            file_lock first = file_lock::try_lock(TestFile);
            AssertTrue(first.is_locked());
        }
        AssertTrue(file_exists(TestFile));
        file_lock second = file_lock::try_lock(TestFile);
        AssertTrue(second.is_locked());

        second.unlock();
        AssertFalse(second.is_locked());
        AssertTrue(file_lock::try_lock(TestFile).is_locked());
    }

    TestCase(file_lock_move_keeps_the_lock)
    {
        file_lock first = file_lock::try_lock(TestFile);
        file_lock moved = std::move(first);
        AssertFalse(first.is_locked()); // NOLINT(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
        AssertTrue(moved.is_locked());
    #if !__EMSCRIPTEN__ // flock() is a no-op stub there
        AssertFalse(file_lock::try_lock(TestFile).is_locked());
    #endif

        moved = file_lock{};
        AssertTrue(file_lock::try_lock(TestFile).is_locked());
    }

    TestCase(file_lock_fails_in_a_missing_folder)
    {
        file_lock lock = file_lock::try_lock(path_combine(TestDir, "missing", "app.lock"));
        AssertFalse(lock.is_locked());
    }
#if RPP_ENABLE_UNICODE
    TestCase(file_lock_utf16_path_locks_the_same_file_as_utf8)
    {
        prepare_unicode_file_paths();
        file_lock first = file_lock::try_lock(TestUnicodeFile);
        AssertTrue(first.is_locked());
        AssertTrue(file_exists(TestUnicodeFile));
        AssertFalse(file_lock::try_lock(TestUnicodeFile).is_locked());
        AssertFalse(file_lock::try_lock(TestFile).is_locked());

        first.unlock();
        AssertTrue(file_lock::try_lock(TestFile).is_locked());
    }
#endif

};
