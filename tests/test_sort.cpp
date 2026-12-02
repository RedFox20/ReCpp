#include <rpp/tests.h>
#include <array>
#include <vector>
#include <string>
#include <rpp/sort.h>
#include <rpp/collections.h> // element_range, and the two overloads only this header offers
#include <rpp/sprint.h>

// return -1 if sorted, else index where sorting breaks
template<class T> int first_unsorted_index(const T* arr, size_t count)
{
    for (size_t i = 1; i < count; ++i)
        if (arr[i - 1] > arr[i]) /* prev > next */
            return (int)i;
    return -1;
}
template<class T> bool is_sorted(const T* arr, size_t count)
{
    return first_unsorted_index(arr, count) == -1;
}

std::string random_string(int maxlen)
{
    std::string str;
    int len = abs(rand()) % maxlen;
    for (int i = 0; i < len; ++i)
        str.push_back((char)(abs(rand()) % 26 + 'a')) ;
    return str;
}

std::vector<int> array_random_int(int count)
{
    srand(104729);
    std::vector<int> arr(count);
    for (int i = 0; i < count; ++i)
        arr[i] = abs(rand()) % 0xFFFF;
    return arr;
}

std::vector<std::string> array_random_str(int count)
{
    srand(104729);
    std::vector<std::string> arr(count);
    for (int i = 0; i < count; ++i)
        arr[i] = random_string(32);
    return arr;
}

std::vector<int> array_reverse(int count)
{
    std::vector<int> arr(count);
    int n = count;
    for (int i = 0; i < count; ++i)
        arr[i] = --n; // [4 3 2 1 0]
    return arr;
}

// a 16 byte POD item, whose key can repeat and whose payload tells equal keys apart
struct keyed
{
    int64_t key;
    int64_t payload;
    bool operator<(const keyed& b) const { return key < b.key || (key == b.key && payload < b.payload); }
    bool operator>(const keyed& b) const { return b < *this; }
    bool operator==(const keyed& b) const { return key == b.key && payload == b.payload; }
};

// counts the compares, which tell insertion_sort() and heap_sort() apart
struct counting_less
{
    size_t* compares;
    bool operator()(const int& a, const int& b) const
    {
        ++*compares;
        return a < b;
    }
};

// an item with its own swap, which a sort finds only through ADL
struct own_swap
{
    std::string name;
    static inline int swaps = 0;
    bool operator<(const own_swap& b) const { return name < b.name; }
    friend void swap(own_swap& a, own_swap& b) noexcept
    {
        a.name.swap(b.name);
        ++swaps;
    }
};

// most keys repeat, and the payload is the original index
std::vector<keyed> array_keyed(int count)
{
    srand(104729);
    std::vector<keyed> arr(count);
    for (int i = 0; i < count; ++i)
        arr[i] = keyed{ abs(rand()) % 16, i };
    return arr;
}

// a list size of each side of the cutoff which a test can allocate, also for RPP_SORT_INSERTION_MAX=SIZE_MAX
constexpr size_t TEST_CUTOFF = RPP_SORT_INSERTION_MAX < 700 ? size_t(RPP_SORT_INSERTION_MAX) : 700;

TestImpl(test_sort)
{
    TestInit(test_sort)
    {
    }

    // unstable_sort(), insertion_sort() and heap_sort() of random lists of each size must agree
    template<class T, class Make>
    void check_sort_by_size(const Make& make)
    {
        const auto less = [](const T& a, const T& b) { return a < b; };
        for (size_t count : { size_t(0), size_t(1), size_t(2), TEST_CUTOFF, TEST_CUTOFF + 1, size_t(700) })
        {
            uint32_t state = 104729;
            std::vector<T> values(count);
            for (T& value : values)
            {
                state = state * 1664525u + 1013904223u;
                value = make(state >> 8);
            }
            std::vector<T> by_insertion = values;
            std::vector<T> by_heap = values;
            rpp::unstable_sort(values);
            rpp::insertion_sort(by_insertion, less);
            rpp::heap_sort(by_heap, less);
            AssertTrue(is_sorted(values.data(), values.size()));
            AssertTrue(values == by_insertion);
            AssertTrue(values == by_heap);
        }
    }

    TestCase(insertion_sort_int)
    {
        std::vector<int> array = array_random_int(32);
        AssertFalse(is_sorted(array.data(), array.size()));

        rpp::insertion_sort(array.data(), array.size(), [](auto& a, auto& b) { return a < b; });
        AssertEqual(first_unsorted_index(array.data(), array.size()), -1);

        if (!is_sorted(array.data(), array.size()))
        {
            print_error("UNSORTED array after insertion_sort: %s\n", rpp::sprint(array).c_str());
        }
    }

    TestCase(insertion_sort_string)
    {
        std::vector<std::string> array = array_random_str(32);
        AssertFalse(is_sorted(array.data(), array.size()));

        rpp::insertion_sort(array.data(), array.size(), [](auto& a, auto& b) { return a < b; });
        AssertEqual(first_unsorted_index(array.data(), array.size()), -1);

        if (!is_sorted(array.data(), array.size()))
        {
            print_error("UNSORTED array after insertion_sort: %s\n", rpp::sprint(array).c_str());
        }
    }

    TestCase(insertion_sort_custom_sort_rule)
    {
        struct ipaddrinfo {
            std::string addr;
            std::string gateway;
        };

        std::vector<ipaddrinfo> array {
            { "192.168.1.102", "" },
            { "192.168.1.101", "" },
            { "192.168.1.110", "192.168.1.1" },
        };

        // first should be gateways
        // then by regular address
        rpp::insertion_sort(array.data(), array.size(), [](const ipaddrinfo& a, const ipaddrinfo& b)
        {
            if (!a.gateway.empty() && b.gateway.empty()) return true;
            if (!b.gateway.empty() && a.gateway.empty()) return false;
            return a.addr < b.addr;
        });

        AssertEqual(array[0].addr, "192.168.1.110"); // first because it has a gateway
        AssertEqual(array[1].addr, "192.168.1.101");
        AssertEqual(array[2].addr, "192.168.1.102");
    }

    TestCase(insertion_sort_no_swaps_on_equal)
    {
        // track the number of comparisons and swaps to detect redundant work on equal elements
        struct counted_int {
            int value;
            int* swap_count;
            counted_int() : value{0}, swap_count{nullptr} {}
            counted_int(int v, int* sc) : value{v}, swap_count{sc} {}
            counted_int(const counted_int&) = default;
            counted_int& operator=(const counted_int&) = default;
            counted_int(counted_int&& o) noexcept : value{o.value}, swap_count{o.swap_count} {
                if (swap_count) ++(*swap_count);
            }
            counted_int& operator=(counted_int&& o) noexcept {
                value = o.value; swap_count = o.swap_count;
                if (swap_count) ++(*swap_count);
                return *this;
            }
            // for is_sorted() comparator
            bool operator>(const counted_int& other) const { return value > other.value; }
        };

        int swap_count = 0;
        // all elements are equal, so a correct implementation should perform zero swaps
        std::vector<counted_int> array;
        array.reserve(10);
        for (int i = 0; i < 10; ++i)
            array.emplace_back(42, &swap_count);

        swap_count = 0; // reset after vector construction
        rpp::insertion_sort(array.data(), array.size(),
            [](const counted_int& a, const counted_int& b) { return a.value < b.value; });

        // with a correct < comparator, equal elements should never be swapped
        AssertEqual(swap_count, 0);
        AssertTrue(is_sorted(array.data(), array.size()));
    }

    TestCase(insertion_sort_container_overload)
    {
        std::vector<int> array = array_random_int(32);
        AssertFalse(is_sorted(array.data(), array.size()));

        rpp::insertion_sort(array, [](const int& a, const int& b) { return a < b; });
        AssertEqual(first_unsorted_index(array.data(), array.size()), -1);
    }

    TestCase(insertion_sort_container_overload_string)
    {
        std::vector<std::string> array = array_random_str(32);
        AssertFalse(is_sorted(array.data(), array.size()));

        rpp::insertion_sort(array, [](const std::string& a, const std::string& b) { return a < b; });
        AssertEqual(first_unsorted_index(array.data(), array.size()), -1);
    }

    // sort.h carries the generic overloads, so <rpp/sort.h> alone sorts a vector
    TestCase(sort_container_overload)
    {
        std::vector<int> array = array_random_int(32);
        AssertFalse(is_sorted(array.data(), array.size()));

        rpp::sort(array);
        AssertEqual(first_unsorted_index(array.data(), array.size()), -1);

        rpp::sort(array, [](const int& a, const int& b) { return a > b; });
        AssertGreaterOrEqual(array[0], array[31]);
    }

    // an explicit element type names the vector overload, which collections.h keeps
    TestCase(sort_takes_an_explicit_element_type)
    {
        std::vector<int> array = array_random_int(32);
        rpp::sort<int>(array);
        AssertEqual(first_unsorted_index(array.data(), array.size()), -1);
    }

    // a const range still sorts, because the by-value parameter copies the view, not the elements
    TestCase(sort_const_element_range_sorts_its_elements)
    {
        std::vector<int> array = array_random_int(32);
        const rpp::element_range<int> view = rpp::range(array);

        rpp::sort(view, [](const int& a, const int& b) { return a < b; });
        AssertEqual(first_unsorted_index(array.data(), array.size()), -1);
    }

    TestCase(sort_comparison_concept)
    {
        // valid comparator: bool(const T&, const T&)
        static_assert(rpp::sort_comparison<int, decltype([](const int& a, const int& b) { return a < b; })>);

        // invalid: comparator returning int instead of bool
        static_assert(!rpp::sort_comparison<int, decltype([](const int& a, const int& b) -> int { return a - b; })>);

        // invalid: comparator with wrong parameter types should not match
        static_assert(!rpp::sort_comparison<int, decltype([](const std::string& a, const std::string& b) { return a < b; })>);

        // invalid: comparator returning void
        static_assert(!rpp::sort_comparison<int, decltype([](const int&, const int&) -> void { })>);
    }

    TestCase(contiguous_container_concept)
    {
        static_assert(rpp::contiguous_container<std::vector<int>>);
        static_assert(rpp::contiguous_container<std::vector<std::string>>);
        static_assert(rpp::contiguous_container<std::array<int, 10>>);

        // a type that doesn't completely satisfy the contiguous_container requirements should not match
        // even if it looks slightly similar
        struct not_a_container { 
            int x{}, y{}, z{};
            int& data() { return x; } // similar, but not actually a container
            int size() const { return x*x; } // similar, but not actually a container
            int operator[](size_t index) const { return (&x)[index]; } // similar, but not actually a container
        };
        static_assert(!rpp::contiguous_container<not_a_container>);
    }

    TestCase(insertion_sort_custom_container)
    {
        // custom container with T* data(), int size() const, operator[](int) const
        struct int_container {
            std::vector<int> v;
            int* data() { return v.data(); }
            const int* data() const { return v.data(); }
            int size() const { return (int)v.size(); }
            const int& operator[](int index) const { return v[index]; }
            int& operator[](int index) { return v[index]; }
        };

        static_assert(rpp::contiguous_container<int_container>);

        int_container c;
        c.v = array_random_int(32);
        AssertFalse(is_sorted(c.data(), (size_t)c.size()));

        rpp::insertion_sort(c, [](const int& a, const int& b) { return a < b; });
        AssertEqual(first_unsorted_index(c.data(), (size_t)c.size()), -1);
    }

    TestCase(insertion_sort_keeps_the_order_of_equal_items)
    {
        std::vector<keyed> items = array_keyed(200);
        rpp::insertion_sort(items, [](const keyed& a, const keyed& b) { return a.key < b.key; });
        for (size_t i = 1; i < items.size(); ++i)
        {
            AssertTrue(items[i - 1].key <= items[i].key);
            if (items[i - 1].key == items[i].key)
                AssertLess(items[i - 1].payload, items[i].payload);
        }
    }

    // the payload is the original index, so a stable sort by key leaves each item less than the next
    TestCase(sort_keeps_the_order_of_equal_items_above_the_cutoff)
    {
        const auto by_key = [](const keyed& a, const keyed& b) { return a.key < b.key; };
        std::vector<keyed> items = array_keyed(1000);
        std::vector<keyed> range_items = items;
        rpp::sort(items, by_key);
        rpp::sort(rpp::range(range_items), by_key);
        for (size_t i = 1; i < items.size(); ++i)
            AssertTrue(items[i - 1] < items[i]);
        AssertTrue(range_items == items);

        // operator< compares only the key, so the overloads with no comparison also see equal items
        struct key_only
        {
            keyed k;
            bool operator<(const key_only& b) const { return k.key < b.k.key; }
        };
        std::vector<key_only> by_vector;
        for (const keyed& item : array_keyed(1000))
            by_vector.push_back(key_only{ item });
        std::array<key_only, 1000> by_array {};
        for (size_t i = 0; i < by_array.size(); ++i)
            by_array[i] = by_vector[i];
        rpp::sort(by_vector);
        rpp::sort(by_array);
        for (size_t i = 0; i < items.size(); ++i)
        {
            AssertTrue(by_vector[i].k == items[i]);
            AssertTrue(by_array[i].k == items[i]);
        }
    }

    TestCase(heap_sort_int)
    {
        std::vector<int> array = array_random_int(1000);
        rpp::heap_sort(array.data(), array.size(), [](const int& a, const int& b) { return a < b; });
        AssertEqual(first_unsorted_index(array.data(), array.size()), -1);

        std::vector<int> reverse = array_reverse(1000);
        rpp::heap_sort(reverse, [](const int& a, const int& b) { return a < b; });
        AssertEqual(first_unsorted_index(reverse.data(), reverse.size()), -1);
        AssertEqual(reverse.front(), 0);
        AssertEqual(reverse.back(), 999);
    }

    TestCase(heap_sort_string)
    {
        std::vector<std::string> array = array_random_str(1000);
        rpp::heap_sort(array, [](const std::string& a, const std::string& b) { return a < b; });
        AssertEqual(first_unsorted_index(array.data(), array.size()), -1);
    }

    TestCase(heap_sort_custom_sort_rule)
    {
        std::vector<int> array = array_random_int(500);
        rpp::heap_sort(array, [](const int& a, const int& b) { return a > b; });
        for (size_t i = 1; i < array.size(); ++i)
            AssertTrue(array[i - 1] >= array[i]);
    }

    // a qualified std::swap call misses the swap of the item type, and moves the item 3 times
    TestCase(heap_sort_calls_the_swap_of_the_item_type)
    {
        const auto less = [](const own_swap& a, const own_swap& b) { return a < b; };
        std::vector<own_swap> items = { { "d" }, { "b" }, { "c" }, { "a" } };
        own_swap::swaps = 0;
        rpp::heap_sort(items, less);
        AssertEqual(items.front().name, "a");
        AssertGreater(own_swap::swaps, 0);
    }

    TestCase(heap_sort_of_a_short_or_uniform_list)
    {
        const auto less = [](const int& a, const int& b) { return a < b; };
        std::vector<int> none;
        rpp::heap_sort(none, less);
        AssertTrue(none.empty());
        std::vector<int> one = { 7 };
        rpp::heap_sort(one, less);
        AssertThat(one, std::vector<int>{ 7 });
        std::vector<int> two = { 9, 3 };
        rpp::heap_sort(two, less);
        AssertThat(two, (std::vector<int>{ 3, 9 }));
        std::vector<int> same(100, 42);
        rpp::heap_sort(same, less);
        AssertThat(same, std::vector<int>(100, 42));
    }

    // every item type on both sides of the cutoff, so each sort which unstable_sort() picks runs on each type
    TestCase(unstable_sort_each_item_type_on_both_sides_of_the_cutoff)
    {
        check_sort_by_size<uint8_t>([](uint32_t r) { return uint8_t(r); });
        check_sort_by_size<int32_t>([](uint32_t r) { return int32_t(r); });
        check_sort_by_size<int64_t>([](uint32_t r) { return int64_t(r) * 7919; });
        check_sort_by_size<keyed>([](uint32_t r) { return keyed{ int64_t(r % 64), int64_t(r) }; });
        check_sort_by_size<std::string>([](uint32_t r) { return std::to_string(r % 1000); });
        check_sort_by_size<std::vector<int>>([](uint32_t r) { return std::vector<int>(1 + r % 4, int(r % 3)); });
    }

    // a reversed list costs insertion_sort() quadratic compares, and heap_sort() far fewer
    TestCase(unstable_sort_gives_a_list_above_the_cutoff_to_heap_sort)
    {
        size_t compares = 0;
        std::vector<int> below = array_reverse(int(TEST_CUTOFF));
        rpp::unstable_sort(below, counting_less{ &compares });
        AssertEqual(first_unsorted_index(below.data(), below.size()), -1);
        AssertEqual(compares, TEST_CUTOFF * (TEST_CUTOFF - 1) / 2);

        compares = 0;
        std::vector<int> above = array_reverse(int(TEST_CUTOFF + 64));
        rpp::unstable_sort(above, counting_less{ &compares });
        AssertEqual(first_unsorted_index(above.data(), above.size()), -1);
        if constexpr (TEST_CUTOFF == size_t(RPP_SORT_INSERTION_MAX))
            AssertLess(compares, above.size() * above.size() / 4);
    }

    TestCase(unstable_sort_of_a_std_array_below_and_above_the_cutoff)
    {
        std::array<int, 8> small = { 5, 3, 7, 1, 8, 2, 6, 4 };
        rpp::unstable_sort(small);
        AssertThat(small, (std::array<int, 8>{ 1, 2, 3, 4, 5, 6, 7, 8 }));

        std::array<int, TEST_CUTOFF + 64> large {};
        for (size_t i = 0; i < large.size(); ++i)
            large[i] = int(large.size() - i);
        size_t compares = 0;
        rpp::unstable_sort(large, counting_less{ &compares });
        AssertEqual(first_unsorted_index(large.data(), large.size()), -1);
        AssertEqual(large.front(), 1);
        if constexpr (TEST_CUTOFF == size_t(RPP_SORT_INSERTION_MAX))
            AssertLess(compares, large.size() * large.size() / 4);
    }
};
