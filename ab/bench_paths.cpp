// A/B driver: the same source links against the ReCpp of master (A) or of the branch (B)
#include <rpp/paths.h>
#include <rpp/timer.h>
#include <cstdio>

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

// usage: bench_paths <label> <working folder> <path>...
int main(int argc, char** argv)
{
    if (argc < 3)
        return 1;
    rpp::change_dir(argv[2]);
    for (int i = 3; i < argc; ++i)
    {
        const char* path = argv[i];
        const double ns = best_ns(2000, [&] { rpp::weakly_canonical(path); });
        std::printf("%s %-64s %8.0f ns  %s\n", argv[1], path, ns, rpp::weakly_canonical(path).c_str());
    }
    return 0;
}
