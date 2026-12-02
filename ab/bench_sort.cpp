// A/B of rpp::sort: A = master insertion_sort, B = this branch insertion_sort, heap_sort and sort
#include <rpp/sort.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#ifdef RPP_SORT_INSERTION_MAX
    static const char* TREE = "B";
#else
    static const char* TREE = "A";
#endif

#ifdef NDEBUG
    static const size_t INSERTION_LIMIT = 4096;
#else
    static const size_t INSERTION_LIMIT = 512;
#endif

#ifdef RPP_SORT_INSERTION_MAX
// candidate: sift down along the larger child with one compare per level, then climb back to the root item's place
template<typename T, typename Comparison>
NOINLINE void heap_bu(T* data, size_t count, const Comparison& comparison)
{
    auto sift_down = [&](size_t root, size_t end)
    {
        size_t node = root;
        for (size_t child = 2 * node + 1; child < end; child = 2 * node + 1)
        {
            if (child + 1 < end && comparison(data[child], data[child + 1]))
                ++child;
            node = child;
        }
        while (node != root && comparison(data[node], data[root]))
            node = (node - 1) / 2;
        if (node == root)
            return;
        std::swap(data[root], data[node]);
        for (node = (node - 1) / 2; node != root; node = (node - 1) / 2)
            std::swap(data[root], data[node]);
    };
    for (size_t root = count / 2; root > 0; --root)
        sift_down(root - 1, count);
    for (size_t end = count; end > 1; --end)
    {
        std::swap(data[0], data[end - 1]);
        sift_down(0, end - 1);
    }
}

// candidate: the move insertion as a pointer walk
template<typename T, typename Comparison>
NOINLINE void ins_ptr(T* data, size_t count, const Comparison& comparison)
{
    for (T* it = data + 1; it < data + count; ++it)
    {
        if (!comparison(*it, it[-1]))
            continue;
        T value = std::move(*it);
        T* hole = it;
        do
        {
            *hole = std::move(hole[-1]);
            --hole;
        } while (hole != data && comparison(value, hole[-1]));
        *hole = std::move(value);
    }
}
#endif

struct pod16 { int64_t key; int64_t payload; };
static bool operator<(const pod16& a, const pod16& b) { return a.key < b.key; }

static uint32_t rng_state = 104729;
static uint32_t next_random()
{
    rng_state = rng_state * 1664525u + 1013904223u;
    return rng_state >> 8;
}

template <class T> T random_value();
template <> uint8_t random_value<uint8_t>() { return uint8_t(next_random()); }
template <> int32_t random_value<int32_t>() { return int32_t(next_random()); }
template <> int64_t random_value<int64_t>() { return int64_t(next_random()) * 7919; }
template <> pod16 random_value<pod16>() { return { int64_t(next_random()), 0 }; }
template <> std::string random_value<std::string>()
{
    std::string s(4 + next_random() % 28, 'a');
    for (char& c : s)
        c = char('a' + next_random() % 26);
    return s;
}
template <> std::vector<int> random_value<std::vector<int>>()
{
    std::vector<int> v(1 + next_random() % 6);
    for (int& x : v)
        x = int(next_random() % 4);
    return v;
}

static volatile size_t sink;

static double now_ns()
{
    using clock = std::chrono::steady_clock;
    return double(std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now().time_since_epoch()).count());
}

// ns per sort of one list: best of 7 rounds, minus the best time of the copy which each sort needs
template <class T, class Sort>
double time_sort(const std::vector<std::vector<T>>& inputs, Sort&& sort)
{
    std::vector<std::vector<T>> work = inputs;
    double best_sort = 1e30;
    double best_copy = 1e30;
    for (int round = 0; round < 7; ++round)
    {
        double start = now_ns();
        for (size_t i = 0; i < inputs.size(); ++i)
            work[i] = inputs[i];
        const double copy = now_ns() - start;
        start = now_ns();
        for (size_t i = 0; i < inputs.size(); ++i)
        {
            work[i] = inputs[i];
            sort(work[i].data(), work[i].size());
            sink = sink + work[i].size();
        }
        best_sort = std::min(best_sort, now_ns() - start);
        best_copy = std::min(best_copy, copy);
    }
    for (const std::vector<T>& w : work)
    {
        if (!std::is_sorted(w.begin(), w.end()))
        {
            std::printf("NOT SORTED\n");
            std::exit(1);
        }
    }
    return std::max(0.0, best_sort - best_copy) / double(inputs.size());
}

template <class T>
void bench_type(const char* name)
{
    const auto less = [](const T& a, const T& b) { return a < b; };
    const size_t sizes[] = { 4, 8, 12, 16, 20, 24, 28, 32, 40, 48, 56, 64, 80, 96, 112, 128,
                             160, 192, 256, 320, 384, 512, 1024, 4096, 100000 };
    for (size_t n : sizes)
    {
        const size_t lists = std::max<size_t>(1, 200000 / (n * (n < 512 ? 1 : 4)));
        std::vector<std::vector<T>> inputs(lists);
        for (std::vector<T>& list : inputs)
        {
            list.resize(n);
            for (T& v : list)
                v = random_value<T>();
        }
        auto row = [&](const char* algo, double ns) { std::printf("AB,%s,%s,%zu,%s,%.0f\n", TREE, name, n, algo, ns); };
        if (n <= INSERTION_LIMIT)
            row("insertion", time_sort(inputs, [&](T* d, size_t c) { rpp::insertion_sort(d, c, less); }));
    #ifdef RPP_SORT_INSERTION_MAX
        if (n <= INSERTION_LIMIT && std::is_trivially_copyable_v<T>)
            row("insptr", time_sort(inputs, [&](T* d, size_t c) { ins_ptr(d, c, less); }));
        row("heap", time_sort(inputs, [&](T* d, size_t c) { rpp::heap_sort(d, c, less); }));
        row("heapbu", time_sort(inputs, [&](T* d, size_t c) { heap_bu(d, c, less); }));
        row("std", time_sort(inputs, [&](T* d, size_t c) { std::sort(d, d + c, less); }));
    #endif
    }
    std::fflush(stdout);
}

int main()
{
    bench_type<uint8_t>("pod1");
    bench_type<int32_t>("pod4");
    bench_type<int64_t>("pod8");
    bench_type<pod16>("pod16");
    bench_type<std::string>("string");
    bench_type<std::vector<int>>("vector<int>");
    return 0;
}
