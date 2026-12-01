#include <rpp/collections.h>
#include <rpp/stack_trace.h>
#include <rpp/strview.h>
#include <rpp/tests.h>
#include <array>
#include <deque>
#include <map>
#include <string> // std::string
#include <unordered_map>
using namespace rpp;
using namespace std::string_literals;
using std::unordered_map;

TestImpl(test_collections)
{
    TestInit(test_collections)
    {
    }

    TestCase(element_range)
    {
        std::vector<int> v = { 1, 1, 1, 1, 1 };

        int n = 0;
        for (auto& i : range(v)) n += i;
        AssertThat(n, 5);

        int m = 0;
        for (auto& i : range(v, 4)) m += i;
        AssertThat(m, 4);

        int k = 0;
        for (auto& i : range(v.data(), v.data()+5)) k += i;
        AssertThat(k, 5);
    }

    TestCase(const_element_range)
    {
        const std::vector<int> v = { 1, 1, 1, 1, 1 };

        int n = 0;
        for (const auto& i : range(v)) n += i;
        AssertThat(n, 5);

        int m = 0;
        for (const auto& i : range(v, 4)) m += i;
        AssertThat(m, 4);

        int k = 0;
        for (const auto& i : range(v.data(), v.data()+5)) k += i;
        AssertThat(k, 5);
    }

    TestCase(rvalue_element_range)
    {
        auto sumRange = [](element_range<const int> range) {
            int n = 0;
            for (const auto& i : range) n += i;
            return n;
        };
        int n = sumRange(range(std::vector<int>{ 1, 1, 1, 1, 1 }));
        AssertThat(n, 5);
    }

    struct StringCollection
    {
        std::vector<std::string> items;

        std::string* begin() { return items.data(); }
        std::string* end()   { return items.data() + items.size(); }
    };

    TestCase(implicit_range_from_iterable)
    {
        StringCollection collection { { "a", "b", "c", "d" } };
        element_range<std::string> stringRange = collection;

        AssertThat(stringRange.size(), (int)collection.items.size());
        AssertThat(stringRange[0], "a");
    }

    TestCase(explicit_range_from_iterable)
    {
        StringCollection collection { { "a", "b", "c", "d" } };
        element_range<std::string> stringRange = rpp::range(collection);

        AssertThat(stringRange.size(), (int)collection.items.size());
        AssertThat(stringRange[0], "a");
    }

    TestCase(index_range)
    {
        int n = 0;
        for (int i : range(6)) n += i;
        AssertThat(n, 15); // 0 + 1 + 2 + 3 + 4 + 5

        int m = 0;
        for (int i : range(1, 6)) m += i;
        AssertThat(m, 15); // 1 + 2 + 3 + 4 + 5

        int k = 0;
        for (int i : range(5, 0, -1)) k += i;
        AssertThat(k, 15); // 5 + 4 + 3 + 2 + 1

        // a step which does not divide the range must still stop, so the loops break out on a runaway
        int up = 0;
        int up_steps = 0;
        for (int i : range(0, 10, 3)) { up += i; if (++up_steps > 4) break; }
        AssertThat(up, 18); // 0 + 3 + 6 + 9
        int down = 0;
        int down_steps = 0;
        for (int i : range(10, 0, -3)) { down += i; if (++down_steps > 4) break; }
        AssertThat(down, 22); // 10 + 7 + 4 + 1
        int empty_steps = 0;
        for (int i : range(10, 0, 1)) { (void)i; if (++empty_steps > 4) break; }
        for (int i : range(0, 10, 0)) { (void)i; if (++empty_steps > 4) break; }
        AssertThat(empty_steps, 0);
    }

    TestCase(pop_back)
    {
        std::vector<std::string> v { "first"s, "second"s };
        AssertThat(pop_back(v), "second"s);
        AssertThat(pop_back(v), "first"s);
    }

    TestCase(pop_front_takes_the_first_item_of_a_deque)
    {
        std::deque<std::string> d { "first"s, "second"s };
        AssertThat(pop_front(d), "first"s);
        AssertThat(pop_front(d), "second"s);
        AssertThrows(pop_front(d), std::runtime_error);
    }

    TestCase(range_views_an_array_and_its_prefix)
    {
        std::array<int, 4> a { 1, 2, 3, 4 };
        const std::array<int, 4> ca { 5, 6, 7, 8 };
        AssertThat(range(a).size(), 4u);
        const auto prefix = range(ca, 2);
        AssertThat(prefix.size(), 2u);
        AssertThat(prefix[1], 6);
        range(a, 3)[2] = 30;
        AssertThat(a[2], 30);
        std::array<int, 0> empty {};
        AssertThat(range(empty).size(), 0u); // reads data() and size(), never begin() of an empty array
    }

    TestCase(range_reads_a_temporary_array_in_one_expression)
    {
        const auto make = [] { return std::array<int, 3> { 1, 2, 3 }; };
        const int found = *rpp::find_if(range(make()), [](int x) { return x == 2; }); // copies before the array dies
        AssertThat(found, 2);
        AssertThat(range(make(), 2).size(), 2u);
    }

    TestCase(push_unique)
    {
        std::vector<std::string> v { "1"s, "2"s, "3"s, "4"s, "5"s };

        push_unique(v, "5"s);
        AssertThat(v.size(), 5ul);

        push_unique(v, "6"s);
        AssertThat(v.size(), 6ul);
    }

    TestCase(erase_item)
    {
        std::vector<std::string> v { "1"s, "2"s, "3"s, "4"s, "5"s };

        erase_item(v, "nonexisting"s);
        AssertThat(v.size(), 5ul);

        erase_item(v, "5");
        AssertThat(v.size(), 4ul);

        erase_item(v, "3"s);
        AssertThat(v.size(), 3ul);

        erase_item(v, "1");
        AssertThat(v.size(), 2ul);
    }

    TestCase(erase_first_if)
    {
        std::vector<std::string> v { "1"s, "2"s, "2"s, "4"s, "5"s };

        erase_first_if(v, [](auto& s){ return s == "nonexisting"s; });
        AssertThat(v.size(), 5ul);

        erase_first_if(v, [](auto& s){ return s == "1"s; });
        AssertThat(v, std::vector<std::string>({"2", "2", "4", "5"}));

        erase_first_if(v, [](auto& s){ return s == "2"s; });
        AssertThat(v, std::vector<std::string>({"2", "4", "5"}));

        erase_first_if(v, [](auto& s){ return s == "5"s; });
        AssertThat(v, std::vector<std::string>({"2", "4"}));

        erase_first_if(v, [](auto& s){ return s == "2"s; });
        AssertThat(v, std::vector<std::string>({"4"s}));
    }

    TestCase(erase_if)
    {
        std::vector<std::string> v { "1"s, "2"s, "3"s, "2"s, "1"s, "2"s };

        erase_if(v, [](auto& s){ return s == "nonexisting"s; });
        AssertThat(v.size(), 6ul);

        erase_if(v, [](auto& s){ return s == "2"s; });
        AssertThat(v, std::vector<std::string>({"1", "3", "1"}));

        erase_if(v, [](auto& s){ return s == "3"s; });
        AssertThat(v, std::vector<std::string>({"1", "1"}));
        
        erase_if(v, [](auto& s){ return s == "1"s; });
        AssertThat(v, std::vector<std::string>());
    }

    TestCase(erase_back_swap)
    {
        std::vector<std::string> v { "1"s, "2"s, "3"s, "4"s, "5"s };

        erase_back_swap(v, 4);
        AssertThat(v.size(), 4ul);

        erase_back_swap(v, 2);
        AssertThat(v.size(), 3ul);

        erase_back_swap(v, 0);
        AssertThat(v.size(), 2ul);
    }

    TestCase(erase_item_back_swap)
    {
        std::vector<std::string> v { "1"s, "2"s, "3"s, "4"s, "5"s };

        erase_item_back_swap(v, "nonexisting"s);
        AssertThat(v.size(), 5ul);

        erase_item_back_swap(v, "5"s);
        AssertThat(v.size(), 4ul);

        erase_item_back_swap(v, "3"s);
        AssertThat(v.size(), 3ul);

        erase_item_back_swap(v, "1"s);
        AssertThat(v.size(), 2ul);
    }

    TestCase(erase_back_swap_first_if)
    {
        std::vector<std::string> v { "1"s, "2"s, "3"s, "4"s, "5"s };

        erase_back_swap_first_if(v, [](auto& s) { return s == "nonexisting"; });
        AssertThat(v.size(), 5ul);

        erase_back_swap_first_if(v, [](auto& s) { return s == "5"; });
        AssertThat(v.size(), 4ul);

        erase_back_swap_first_if(v, [](auto& s) { return s == "3"; });
        AssertThat(v.size(), 3ul);
        
        erase_back_swap_first_if(v, [](auto& s) { return s == "1"; });
        AssertThat(v.size(), 2ul);
    }
    
    TestCase(erase_back_swap_all_if)
    {
        std::vector<std::string> v { "1"s, "1"s, "2"s, "3"s, "3"s, "4"s, "5"s, "5"s };

        erase_back_swap_all_if(v, [](auto& s) { return s == "nonexisting"; });
        AssertThat(v.size(), 8ul);

        erase_back_swap_all_if(v, [](auto& s) { return s == "5"; });
        AssertThat(v.size(), 6ul);

        erase_back_swap_all_if(v, [](auto& s) { return s == "3"; });
        AssertThat(v.size(), 4ul);
        
        erase_back_swap_all_if(v, [](auto& s) { return s == "1"; });
        AssertThat(v.size(), 2ul);
    }

    TestCase(vector_contains)
    {
        std::vector<std::string> v { "1"s, "2"s, "3"s };

        AssertThat(contains(v, "1337"s), false);
        AssertThat(contains(v, ""s),     false);
        
        AssertThat(contains(v, "1337"), false);
        AssertThat(contains(v, ""),     false);

        AssertThat(contains(v, "1"s), true);
        AssertThat(contains(v, "2"s), true);
        AssertThat(contains(v, "3"s), true);
        
        AssertThat(contains(v, "1"), true);
        AssertThat(contains(v, "2"), true);
        AssertThat(contains(v, "3"), true);
    }

    TestCase(unordered_map_contains)
    {
        std::unordered_map<std::string,std::string> v { 
            {"1","x1"},
            {"2","x2"}, 
            {"3","x3"}
        };

        AssertThat(contains(v, "1337"s), false);
        AssertThat(contains(v, ""s),     false);
        
        AssertThat(contains(v, "1337"), false);
        AssertThat(contains(v, ""),     false);

        AssertThat(contains(v, "1"s), true);
        AssertThat(contains(v, "2"s), true);
        AssertThat(contains(v, "3"s), true);
        
        AssertThat(contains(v, "1"), true);
        AssertThat(contains(v, "2"), true);
        AssertThat(contains(v, "3"), true);
    }

    TestCase(strview_contains_finds_only_what_the_view_holds)
    {
        const rpp::strview sv = "abc";
        AssertThat(contains(sv, 'b'), true);
        AssertThat(contains(sv, 'x'), false);
        AssertThat(contains(sv, "bc"), true);
        AssertThat(contains(sv, "xyz"), false);
    }

    TestCase(vector_append)
    {
        std::vector<std::string> a { "1"s, "2"s };
        std::vector<std::string> b { "3"s, "4"s, "5"s };

        append(a, b);
        AssertThat(a, (std::vector<std::string>{ "1"s, "2"s, "3"s, "4"s, "5"s }));
    }

    TestCase(vector_find)
    {
        std::vector<std::string> v { "1"s, "2"s, "3"s };

        AssertThat(find(v, "1337"s), nullptr);
        AssertNotEqual(find(v, "1"s), nullptr);
        AssertNotEqual(find(v, "2"s), nullptr);
        AssertNotEqual(find(v, "3"s), nullptr);

        AssertEqual(*find(v, "1"s), "1"s);
        AssertEqual(*find(v, "2"s), "2"s);
        AssertEqual(*find(v, "3"s), "3"s);
    }

    TestCase(unordered_map_find)
    {
        std::unordered_map<std::string,std::string> v { 
            {"1","x1"},
            {"2","x2"}, 
            {"3","x3"}
        };

        AssertThat(find(v, "1337"s), nullptr);
        AssertNotEqual(find(v, "1"s), nullptr);
        AssertNotEqual(find(v, "2"s), nullptr);
        AssertNotEqual(find(v, "3"s), nullptr);

        AssertEqual(*find(v, "1"s), "x1"s);
        AssertEqual(*find(v, "2"s), "x2"s);
        AssertEqual(*find(v, "3"s), "x3"s);
    }

    TestCase(map_find_returns_the_value_or_null)
    {
        std::map<int, std::string> m { {1, "x1"}, {2, "x2"} };
        const std::map<int, std::string>& cm = m;
        AssertThat(find(m, 3), nullptr);
        *find(m, 1) = "y1";
        const std::string* value = find(cm, 1); // a const map gives a pointer to const
        AssertThat(*value, "y1"s);
    }

    TestCase(count_if_and_count_work_on_any_contiguous_container)
    {
        std::vector<int> v { 1, 2, 3, 2, 5 };
        std::array<int, 3> a { 2, 2, 7 };
        AssertThat(count_if(v, [](int x) { return x > 1; }), 4);
        AssertThat(count_if(std::vector<int>{}, [](int) { return true; }), 0);
        AssertThat(count(v, 2), 2);
        AssertThat(count(a, 2), 2);
        AssertThat(count(a, 9), 0);
    }

    TestCase(equal_compares_the_size_and_each_element_in_order)
    {
        std::vector<int> v { 1, 2, 3 };
        std::array<int, 3> same { 1, 2, 3 };
        std::array<int, 3> reordered { 3, 2, 1 };
        std::array<int, 2> shorter { 1, 2 };
        AssertTrue(equal(v, same));
        AssertFalse(equal(v, reordered));
        AssertFalse(equal(v, shorter));
        AssertTrue(equal(std::vector<int>{}, std::array<int, 0>{}));
        std::vector<std::string> words { "a"s, "b"s };
        AssertTrue(equal(words, std::array<std::string, 2>{ "a"s, "b"s })); // no memcmp for a class type
        AssertFalse(equal(words, std::array<std::string, 2>{ "a"s, "c"s }));
    }

    TestCase(erase_duplicates_keeps_the_first_of_each_item_in_order)
    {
        std::vector<std::string> v { "b"s, "a"s, "b"s, "c"s, "a"s, "b"s };
        AssertThat(erase_duplicates(v), 3);
        AssertThat(v, (std::vector<std::string>{ "b"s, "a"s, "c"s }));
        AssertThat(erase_duplicates(v), 0);
        std::vector<int> empty;
        AssertThat(erase_duplicates(empty), 0);
    }

    TestCase(lower_bound_finds_the_first_element_not_less_than_the_item)
    {
        std::vector<int> v { 1, 3, 3, 5, 8 };
        AssertThat(lower_bound(v, 3), 1);
        AssertThat(lower_bound(v, 4), 3);
        AssertThat(lower_bound(v, 0), 0);
        AssertThat(lower_bound(v, 9), 5);
        AssertThat(lower_bound(std::array<int, 0>{}, 1), 0);
    }

    TestCase(fill_sets_every_element)
    {
        std::array<int, 3> a { 1, 2, 3 };
        fill(a, 7);
        AssertThat(a[0], 7);
        AssertThat(a[2], 7);
        std::vector<std::string> v { "x"s, "y"s };
        fill(v, "z"s);
        AssertThat(v, (std::vector<std::string>{ "z"s, "z"s }));
    }

    TestCase(reverse_swaps_the_elements_in_place)
    {
        std::vector<int> odd { 1, 2, 3 };
        reverse(odd);
        AssertThat(odd, (std::vector<int>{ 3, 2, 1 }));
        std::array<int, 4> even { 1, 2, 3, 4 };
        reverse(even);
        AssertTrue(equal(even, std::vector<int>{ 4, 3, 2, 1 }));
        std::vector<int> empty;
        reverse(empty);
        AssertThat(empty.size(), 0u);
    }

    TestCase(is_sorted_checks_the_order_by_less_or_a_comparison)
    {
        AssertTrue(is_sorted(std::vector<int>{ 1, 2, 2, 5 }));
        AssertFalse(is_sorted(std::vector<int>{ 1, 3, 2 }));
        AssertTrue(is_sorted(std::vector<int>{}));
        auto descending = [](int a, int b) { return a > b; };
        AssertTrue(is_sorted(std::array<int, 3>{ 9, 4, 4 }, descending));
        AssertFalse(is_sorted(std::array<int, 3>{ 4, 9, 4 }, descending));
    }

    TestCase(vector_find_if)
    {
        std::vector<std::string> v { "1"s, "2"s, "1"s, "3"s, "2"s };

        AssertThat(find_if(range(v), [](const std::string& s) { return s == "x"s; }), nullptr);
        AssertThat(find_if(range(v), [](const std::string& s) { return s == "1"s; }), &v[0]  ); // NOLINT(readability-*)
        AssertThat(find_if(range(v), [](const std::string& s) { return s == "2"s; }), &v[1]  ); // NOLINT(readability-*)
        std::string* found = find_if(v, [](const std::string& s) { return s == "3"s; }); // a non-const vector gives T*
        AssertThat(found, &v[3]);
    }

    TestCase(vector_find_last_if)
    {
        std::vector<int> v { 1, 2, 3, 2, 4, 5 };
        element_range<int> r = range(v, 5); // the last vector element lies past the range, so a read of end() finds it
        auto eq = [](int want) { return [want](int x) { return x == want; }; };

        AssertThat(find_last_if(r, eq(1)), v.data());
        AssertThat(find_last_if(r, eq(4)), &v[4]);
        AssertThat(find_last_if(r, eq(2)), &v[3]);
        AssertThat(find_last_if(r, eq(5)), nullptr);
        AssertThat(find_last_if(element_range<int>{}, eq(1)), nullptr);
    }

    TestCase(vector_find_smallest)
    {
        std::vector<std::string> v { "100"s, "50"s, "25"s, "5"s, "2"s };
        AssertThat(find_smallest(v, [](const std::string& s) { return s.size(); }), &v[3]); // NOLINT(readability-*)
    }

    TestCase(vector_find_largest)
    {
        std::vector<std::string> v { "100"s, "50"s, "25"s, "5"s, "2"s };
        AssertThat(find_largest(v, [](const std::string& s) { return s.size(); }), &v[0]); // NOLINT(readability-*)
    }

    TestCase(any_of)
    {
        std::vector<std::string> empty;
        AssertThat(any_of(empty, [](auto& s){ (void)s; return true; }), false);

        std::vector<std::string> v { "a"s, "bb"s, "ccc"s, "dddd"s };
        AssertThat(any_of(v, [](auto& s){ return s == "xxx"s; }), false);
        AssertThat(any_of(v, [](auto& s){ return s == "ccc"s; }), true);
    }

    TestCase(sum_all)
    {
        std::vector<std::string> v { "a"s, "bb"s, "ccc"s, "dddd"s };

        AssertThat(sum_all(v), "abbcccdddd"s);

        // we cannot grab address of C++ stdlib methods, so we need a dummy wrapper
        struct custom : public std::string {
            using std::string::string;
            custom(std::string&& s) : std::string(std::move(s)) {}
            int len() const { return (int)this->length(); }
        };
        std::vector<custom> u { "a"s, "bb"s, "ccc"s, "dddd"s };
        AssertThat(sum_all(u, &custom::len), 10);
    }

    static int string_to_int(const std::string& s)
    {
        return std::stoi(s);
    }

    TestCase(transform)
    {
        std::vector<std::string> original { "1"s, "2"s, "3"s, "4"s, "5"s };
        std::vector<int>    expected { 1,2,3,4,5 };

        std::vector<int> transformed1 = rpp::transform(original, &string_to_int);
        AssertThat(transformed1, expected);

        std::vector<int> transformed2 = rpp::transform(original, [](const std::string& s) -> int
        {
            return std::stoi(s);
        });
        AssertThat(transformed2, expected);
    }

    //TestCase(reduce)
    //{
    //    vector<string> v { "1"s, "2"s, "3"s, "4"s, "5"s };
    //    int reduced = rpp::reduce(v, [](const string& a, const string& b)
    //    {
    //       return std::stoi(a) + std::stoi(b); 
    //    });
    //    AssertThat(reduced, 15);
    //}

};
