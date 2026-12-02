// A/B driver: the same source links against the ReCpp of master (A) or of the branch (B)
#include <rpp/paths.h>
#include <rpp/timer.h>
#include <cstdio>
#include <string>

static double best_ns(int calls, auto&& call)
{
    double best = 1e30;
    for (int round = 0; round < 7; ++round)
    {
        rpp::Timer timer;
        for (int i = 0; i < calls; ++i)
            call();
        const double ns = timer.elapsed_millis() * 1e6 / calls;
        if (ns < best)
            best = ns;
    }
    return best;
}

int main(int argc, char** argv)
{
    const char* label = argc > 1 ? argv[1] : "?";
    const std::string root = argc > 2 ? argv[2] : ".";
    const std::string dir = root + "/a/b";
    rpp::change_dir(root);
    const struct { const char* name; std::string path; } cases[] = {
        {"existing absolute", dir},
        {"existing relative", "a/b"},
        {"new file absolute", dir + "/new.txt"},
        {"new file relative", "a/b/new.txt"},
        {"two missing levels", dir + "/missing/file.txt"},
        {"symlink + new file", root + "/link/new.txt"},
        {"junction + new file", root + "/junction/new.txt"},
    };
    const int calls = 2000;
    for (const auto& c : cases)
    {
        const double full_ns = best_ns(calls, [&] { rpp::full_path(c.path); });
        std::printf("%s full_path        %-20s %8.0f ns  %s\n", label, c.name, full_ns, rpp::full_path(c.path).c_str());
        const double weak_ns = best_ns(calls, [&] { rpp::weakly_canonical(c.path); });
        std::printf("%s weakly_canonical %-20s %8.0f ns  %s\n", label, c.name, weak_ns, rpp::weakly_canonical(c.path).c_str());
    }
    return 0;
}
