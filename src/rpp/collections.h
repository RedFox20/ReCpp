#pragma once
/**
 * Basic Collections and Range extensions, Copyright (c) 2017-2018, Jorma Rebane
 * Distributed under MIT Software License
 */
#include <vector>
#include "sort.h" // rpp::contiguous_container
#include "type_traits.h" // has_contains_memb
#include <cstring> // memcmp, which RPP_BUILTIN_MEMCMP names where no builtin exists
#include <stdexcept>

namespace rpp
{
    ////////////////////////////////////////////////////////////////////////////////////

    template<class T> struct element_range
    {
        T* first;
        T* sentinel;
        element_range() noexcept : first{nullptr}, sentinel{nullptr} {}
        element_range(T* first, T* sentinel) noexcept : first{first}, sentinel{sentinel} {}
        element_range(T* ptr, int n)         noexcept : first{ptr},   sentinel{ptr+n}    {}
        element_range(T* ptr, size_t n)      noexcept : first{ptr},   sentinel{ptr+n}    {}

        element_range(std::vector<T>& v) noexcept : first{v.data()}, sentinel{v.data()+v.size()} {}

        template<class Container>
        element_range(Container& c) noexcept : first{&*c.begin()}, sentinel{&*c.end()} {}

        T* begin() noexcept { return first;    }
        T* end()   noexcept { return sentinel; }
        const T* begin() const noexcept { return first;    }
        const T* end()   const noexcept { return sentinel; }
        bool empty() const noexcept { return first == sentinel; }
        size_t size() const noexcept { return size_t(sentinel-first); }
              T& operator[](size_t index)       noexcept { return first[index]; }
        const T& operator[](size_t index) const noexcept { return first[index]; }
              T* data()       noexcept { return first; }
        const T* data() const noexcept { return first; }

        std::vector<T> to_vec() const noexcept { return {first, sentinel}; }
    };

    template<class T> struct element_range<const T>
    {
        const T* first;
        const T* sentinel;
        element_range() noexcept : first{nullptr}, sentinel{nullptr} {}
        element_range(const T* first, const T* sentinel) noexcept : first{first}, sentinel{sentinel} {}
        element_range(const T* ptr, int n)               noexcept : first{ptr},   sentinel{ptr+n}    {}
        element_range(const T* ptr, size_t n)            noexcept : first{ptr},   sentinel{ptr+n}    {}

        element_range(const std::vector<T>& v) noexcept : first{v.data()}, sentinel{v.data()+v.size()} {}

        template<class Container>
        element_range(const Container& c) noexcept : first{&*c.begin()}, sentinel{&*c.end()} {}

        const T* begin() const noexcept { return first;    }
        const T* end()   const noexcept { return sentinel; }
        bool empty() const noexcept { return first == sentinel; }
        size_t size() const noexcept { return size_t(sentinel-first); }
        const T& operator[](int index) const noexcept { return first[index]; }
        const T* data() const noexcept { return first; }

        std::vector<T> to_vec() const noexcept { return {first, sentinel}; }
    };

    template<class T>           element_range<T> range(T* data, T* end)      noexcept { return { data, end  }; }
    template<class T>           element_range<T> range(T* data, int size)    noexcept { return { data, size }; }
    template<class T>           element_range<T> range(T* data, size_t size) noexcept { return { data, size }; }
    template<class T, class A>  element_range<T> range(std::vector<T, A>& v) noexcept { return { v.data(), v.size() }; }
    template<class T, class A>  element_range<T> range(std::vector<T, A>& v, size_t n) noexcept { return { v.data(), n }; }

    template<class T>           element_range<const T> range(const T* data, const T* end)noexcept { return { data, end  }; }
    template<class T>           element_range<const T> range(const T* data, int size)    noexcept { return { data, size }; }
    template<class T>           element_range<const T> range(const T* data, size_t size) noexcept { return { data, size }; }
    template<class T, class A>  element_range<const T> range(const std::vector<T, A>& v) noexcept { return { v.data(), v.size() }; }
    template<class T, class A>  element_range<const T> range(const std::vector<T, A>& v, size_t n) noexcept { return { v.data(), n }; }

    template<class Container>
    using element_type_with_const = std::remove_reference_t<decltype(*std::declval<Container>().begin())>;

    /** @brief A range over every element of a container with begin() and end(), such as std::array */
    template<class C>
    element_range<element_type_with_const<C>> range(C& container) noexcept
    {
        return { &*container.begin(), &*container.end() };
    }

    /** @brief A range over every element of a contiguous container, which never dereferences end() */
    template<contiguous_container C>
    auto range(C& container) noexcept -> element_range<std::remove_pointer_t<decltype(container.data())>>
    {
        return { container.data(), size_t(container.size()) };
    }

    /** @brief A range over the first `n` elements of a contiguous container, such as std::array */
    template<contiguous_container C>
    auto range(C& container, size_t n) noexcept -> element_range<std::remove_pointer_t<decltype(container.data())>>
    {
        return { container.data(), n };
    }

    /** @brief A read-only range over a contiguous container, which also binds a temporary for one full expression */
    template<contiguous_container C>
    auto range(const C& container RPP_LIFETIMEBOUND) noexcept -> element_range<std::remove_pointer_t<decltype(container.data())>>
    {
        return { container.data(), size_t(container.size()) };
    }

    /** @brief A read-only range over the first `n` elements of a contiguous container, also of a temporary */
    template<contiguous_container C>
    auto range(const C& container RPP_LIFETIMEBOUND, size_t n) noexcept -> element_range<std::remove_pointer_t<decltype(container.data())>>
    {
        return { container.data(), n };
    }

    /**
     * @brief Create a sub-range of the given container starting at the given index
     * @param start The starting index of the range
     */
    template<class C>
    element_range<element_type_with_const<C>> slice(C& container, size_t start) noexcept
    {
        using T = element_type_with_const<C>; // element type, such as `string` or `const string`
        auto data = container.data();
        auto begin = data + start;
        auto end = data + container.size();
        return begin < end ? element_range<T>{ begin, end } : element_range<T>{};
    }

    /**
     * @brief Create a sub-range of the given container starting at the given index and with a count limit
     *        If the count exceeds the container size, the range will be clamped to the container size.
     * @param start The starting index of the range
     * @param count The maximum number of elements in the range
     */
    template<class C>
    element_range<element_type_with_const<C>> slice(C& container, size_t start, size_t count) noexcept
    {
        using T = element_type_with_const<C>; // element type, such as `string` or `const string`
        auto data = container.data();
        auto begin = data + start;
        auto max_end = data + container.size();
        auto end = (begin + count) < max_end ? (begin + count) : max_end;
        return begin < end ? element_range<T>{ begin, end } : element_range<T>{};
    }

    ////////////////////////////////////////////////////////////////////////////////////


    struct index_range
    {
        int first;
        int sentinel;
        int step;

        // create an index range [0..count)
        explicit index_range(int count) noexcept : first{0}, sentinel{count}, step{1} {}

        // generic index range [first..sentinel) with step, the sentinel rounds up to a whole step so iteration stops
        index_range(int first, int sentinel, int step = 1) noexcept : first{first}, sentinel{sentinel}, step{step}
        {
            const int span = sentinel - first;
            if (step == 0 || (span > 0) != (step > 0)) this->sentinel = first; // a step away from the sentinel is empty
            else if (int rem = span % step) this->sentinel = sentinel - rem + step;
        }

        struct iter
        {
            int i;
            int step;
            int operator*() const noexcept { return i; }
            iter& operator++()    noexcept { i += step; return *this; } // preincrement
            iter& operator--()    noexcept { i -= step; return *this; } // predecrement
            iter operator++(int)  noexcept { iter it{i,step}; i += step; return it; } // postincrement
            iter operator--(int)  noexcept { iter it{i,step}; i -= step; return it; } // postdecrement
            iter& operator+=(int n) noexcept { i += n*step; return *this; }
            iter& operator-=(int n) noexcept { i -= n*step; return *this; }
            bool operator==(const iter& it) const noexcept { return i == it.i; }
            bool operator!=(const iter& it) const noexcept { return i != it.i; }
        };
        iter begin() const { return {first,step};    }
        iter end()   const { return {sentinel,step}; }
    };

    inline index_range::iter operator+(const index_range::iter& it, int n) noexcept { return {it.i + it.step*n, it.step}; }
    inline index_range::iter operator+(int n, const index_range::iter& it) noexcept { return {it.i + it.step*n, it.step}; }
    inline index_range::iter operator-(const index_range::iter& it, int n) noexcept { return {it.i - it.step*n, it.step}; }
    inline index_range::iter operator-(int n, const index_range::iter& it) noexcept { return {it.i - it.step*n, it.step}; }

    inline void swap(index_range::iter& a, index_range::iter& b) noexcept {
        int i  = a.i;
        int s  = a.step;
        a.i    = b.i;
        a.step = b.step;
        b.i    = i;
        b.step = s;
    }

    // create an index range [0..count) with step=1
    inline index_range range(int count) noexcept { return index_range{ count }; }

    // generic index range [first..sentinel) with step
    inline index_range range(int first, int sentinel, int step = 1) noexcept { return index_range{ first, sentinel, step }; }


    /////////////////////////////////////////////////////////////////////////////////////

    template<class T> T pop_back(std::vector<T>& v)
    {
        if (v.empty()) throw std::runtime_error{"rpp::pop_back() failed: vector is empty"};
        T item = std::move(v.back());
        v.pop_back();
        return item;
    }

    /** @brief Removes and returns the first item of a container with pop_front(), such as std::deque */
    template<class C> typename C::value_type pop_front(C& container)
    {
        if (container.empty()) throw std::runtime_error{"rpp::pop_front() failed: container is empty"};
        typename C::value_type item = std::move(container.front());
        container.pop_front();
        return item;
    }

    /** @returns TRUE if item was pushed, FALSE if item already exists and was not pushed */
    template<class T> bool push_unique(std::vector<T>& v, const T& item)
    {
        for (const T& elem : v) if (elem == item) return false; // was not pushed
        v.push_back(item);
        return true; // item was pushed
    }

    // erases a SINGLE item
    template<class T, class U> bool erase_item(std::vector<T>& v, const U& item)
    {
        T* data = v.data();
        for (size_t i = 0, n = v.size(); i < n; ++i) {
            if (data[i] == item) {
                v.erase(v.begin() + i);
                return true; // item found and erased
            }
        }
        return false; // no item found that matches the predicate
    }

    template<class T, class Pred> bool erase_first_if(std::vector<T>& v, const Pred& pred)
    {
        T* data = v.data();
        for (size_t i = 0, n = v.size(); i < n; ++i) {
            if (pred(data[i])) {
                v.erase(v.begin() + i);
                return true; // item found and erased
            }
        }
        return false; // no item found that matches the predicate
    }

    // short-hand for the erase-remove-if idiom
    // erases ALL items that match the predicate
    template<class T, class Pred> bool erase_if(std::vector<T>& v, const Pred& pred)
    {
        T* first = v.data();
        T* end   = first + v.size();
        for (;; ++first) {
            if (first == end)
                return false; // nothing to erase
            if (pred(*first))
                break;
        }

        T* next = first;
        while (++first != end) {
            if (!pred(*first)) {
                *next = std::move(*first);
                ++next;
            }
        }

        v.erase(v.begin() + (next - v.data()), v.end());
        return true; // items were erased
    }

    // erases item at index i by moving the last item to [i]
    // and then popping the last element
    template<class T> void erase_back_swap(std::vector<T>& v, int i)
    {
        if (i != (int)v.size() - 1)
            v[i] = std::move(v.back());
        v.pop_back();
    }

    // erases a SINGLE item using ERASE-BACK-SWAP idiom
    template<class T, class U> void erase_item_back_swap(std::vector<T>& v, const U& item)
    {
        T* data = v.data();
        for (size_t i = 0, n = v.size(); i < n; ++i)
        {
            if (data[i] == item)
            {
                if (i != n-1)
                    data[i] = std::move(data[n-1]); // move last item to data[i]
                v.pop_back();
                return;
            }
        }
    }

    // erases a SINGLE item using ERASE-BACK-SWAP idiom
    template<class T, class Pred> bool erase_back_swap_first_if(std::vector<T>& v, const Pred& condition)
    {
        T* data = v.data();
        for (size_t i = 0, n = v.size(); i < n; ++i)
        {
            if (condition(data[i]))
            {
                if (i != n-1)
                    data[i] = std::move(data[n-1]); // move last item to data[i]
                v.pop_back();
                return true;
            }
        }
        return false;
    }

    // erases ALL matching items using ERASE-BACK-SWAP idiom
    template<class T, class Pred> bool erase_back_swap_all_if(std::vector<T>& v, const Pred& condition)
    {
        T* data = v.data();
        bool erased = false;
        for (size_t i = 0, n = v.size(); i < n; )
        {
            if (condition(data[i]))
            {
                if (i != n-1)
                    data[i] = std::move(data[n-1]); // move last item to data[i]
                v.pop_back();
                erased = true;
                --n;
            }
            else ++i;
        }
        return erased; // at least one item was erased
    }

    template<class T> bool contains(const std::vector<T>& v, const T& item)
    {
        for (const T& elem : v) if (elem == item) return true;
        return false;
    }

    template<class T, class U> bool contains(const std::vector<T>& v, const U& item)
    {
        for (const T& elem : v) if (elem == item) return true;
        return false;
    }

    template<class C, class T> bool contains(const C& container, const T& item)
    {
        if constexpr (has_contains_memb<C, T>) // strview::find() returns null, never end()
            return container.contains(item);
        else
            return container.find(item) != container.end();
    }

    template<class T> std::vector<T>& append(std::vector<T>& v, const std::vector<T>& other)
    {
        v.insert(v.end(), other.begin(), other.end());
        return v;
    }


    /////////////////////////////////////////////////////////////////////////////////////


    template<class T> T* find(std::vector<T>& v, const T& item) noexcept
    {
        for (T& elem : v) if (elem == item) return &elem;
        return nullptr;
    }

    template<class T> const T* find(const std::vector<T>& v, const T& item) noexcept
    {
        for (const T& elem : v) if (elem == item) return &elem;
        return nullptr;
    }

    /** @returns a pointer to the value of `key` in a map, such as std::unordered_map or std::map, or null */
    template<class Map, class K> requires requires(Map& map, const K& key) { typename Map::mapped_type; map.find(key)->second; }
    auto find(Map& map, const K& key) noexcept -> decltype(&map.find(key)->second)
    {
        auto it = map.find(key);
        return it != map.end() ? &it->second : nullptr;
    }

    /////////////////////////////////////////////////////////////////////////////////////

    template<class T> T* find(element_range<T> v, const T& item) noexcept
    {
        for (T& elem : v) if (elem == item) return &elem;
        return nullptr;
    }

    template<class T, class Pred> T* find_if(element_range<T> v, const Pred& predicate) noexcept
    {
        for (T& elem : v) if (predicate(elem)) return &elem;
        return nullptr;
    }

    template<class T, class Pred> const T* find_if(element_range<const T> v, const Pred& predicate) noexcept
    {
        for (const T& elem : v) if (predicate(elem)) return &elem;
        return nullptr;
    }

    /// Returns a pointer to the first element which matches the predicate, or null
    template<class T, class Pred> T* find_if(std::vector<T>& v, const Pred& predicate) noexcept
    {
        return find_if(range(v), predicate);
    }

    template<class T, class Pred> const T* find_if(const std::vector<T>& v, const Pred& predicate) noexcept
    {
        return find_if(range(v), predicate);
    }

    template<class T, class Pred> T* find_last_if(element_range<T> v, const Pred& predicate) noexcept
    {
        T* first = v.begin();
        T* last  = v.end();
        while (last != first) {
            --last;
            if (predicate(*last)) return last;
        }
        return nullptr;
    }

    /////////////////////////////////////////////////////////////////////////////////////

    template<class T, class Selector> T* find_smallest(element_range<T> v, const Selector& selector) noexcept
    {
        size_t count = v.size();
        if (!count)
            return nullptr;
        T* selected = &v[0];
        auto currentValue = selector(*selected);
        for (size_t i = 1; i < count; ++i) {
            auto value = selector(v[i]);
            if (value < currentValue) {
                currentValue = value;
                selected = &v[i];
            }
        }
        return selected;
    }

    template<class T, class Selector> T* find_smallest(std::vector<T>& v, const Selector& selector) noexcept
    {
        return find_smallest(range(v), selector);
    }

    template<class T, class Selector> T* find_largest(element_range<T> v, const Selector& selector) noexcept
    {
        size_t count = v.size();
        if (!count)
            return nullptr;
        T* selected = &v[0];
        auto currentValue = selector(*selected);
        for (size_t i = 1; i < count; ++i) {
            auto value = selector(v[i]);
            if (value > currentValue) {
                currentValue = value;
                selected = &v[i];
            }
        }
        return selected;
    }

    template<class T, class Selector> T* find_largest(std::vector<T>& v, const Selector& selector) noexcept
    {
        return find_largest(range(v), selector);
    }

    /////////////////////////////////////////////////////////////////////////////////////

    template<class T> int index_of(const std::vector<T>& v, const T& item) noexcept
    {
        const T* first = v.data();
        const T* end = first + v.size();
        for (const T* it = first; it != end; ++it) {
            if (*it == item) return int(it - first);
        }
        return -1; // not found
    }

    /////////////////////////////////////////////////////////////////////////////////////

    /** @return TRUE if any predicate(element) yields true */
    template<class T, class Pred> bool any_of(const std::vector<T>& v, const Pred& predicate)
    {
        auto* it = v.data();
        for (auto* end = it + v.size(); it != end; ++it)
            if (predicate(*it)) return true;
        return false;
    }

    /** @return TRUE if ALL predicate(element) yield true */
    template<class T, class Pred> bool all_of(const std::vector<T>& v, const Pred& predicate)
    {
        auto* it = v.data();
        for (auto* end = it + v.size(); it != end; ++it)
            if (!predicate(*it)) return false;
        return true;
    }

    /** @return TRUE if NONE of predicate(element) yield true */
    template<class T, class Pred> bool none_of(const std::vector<T>& v, const Pred& predicate)
    {
        auto* it = v.data();
        for (auto* end = it + v.size(); it != end; ++it)
            if (predicate(*it)) return false;
        return true;
    }

    /////////////////////////////////////////////////////////////////////////////////////

    /** @returns the number of elements for which predicate(element) is true, in any contiguous container */
    template<contiguous_container C, class Pred> int count_if(const C& container, const Pred& predicate)
    {
        int count = 0;
        const auto* it = container.data();
        for (const auto* end = it + container.size(); it != end; ++it)
        {
            if (predicate(*it))
                ++count;
        }
        return count;
    }

    /** @returns the number of elements equal to `item`, in any contiguous container */
    template<contiguous_container C, class T> int count(const C& container, const T& item)
    {
        return count_if(container, [&item](const auto& elem) { return elem == item; });
    }

    /** @returns true when both contiguous containers hold equal elements in the same order */
    template<contiguous_container A, contiguous_container B> bool equal(const A& a, const B& b)
    {
        const size_t size = size_t(a.size());
        if (size != size_t(b.size())) return false;
        const auto* x = a.data();
        const auto* y = b.data();
        using X = std::remove_cvref_t<decltype(*x)>;
        if constexpr (std::is_same_v<X, std::remove_cvref_t<decltype(*y)>> && std::is_integral_v<X>)
            return size == 0 || RPP_BUILTIN_MEMCMP(x, y, size * sizeof(X)) == 0;
        for (size_t i = 0; i < size; ++i)
        {
            if (!(x[i] == y[i]))
                return false;
        }
        return true;
    }

    /**
     * @brief Erases each item which equals an earlier item, and keeps the order of the rest.
     *        Each item compares with every kept item, so the cost grows with the square of the size.
     * @returns the number of erased items
     */
    template<class T> int erase_duplicates(std::vector<T>& v)
    {
        T* data = v.data();
        size_t kept = 0;
        for (size_t i = 0, n = v.size(); i < n; ++i)
        {
            const bool repeated = rpp::find(rpp::range(data, kept), data[i]) != nullptr;
            if (!repeated)
            {
                if (i != kept)
                    data[kept] = std::move(data[i]);
                ++kept;
            }
        }
        const int erased = int(v.size() - kept);
        v.erase(v.begin() + ptrdiff_t(kept), v.end());
        return erased;
    }

    /**
     * @brief Binary search in a contiguous container which is sorted in ascending order
     * @returns the index of the first element which is not less than `item`, or size() when every element is less
     */
    template<contiguous_container C, class T> int lower_bound(const C& container, const T& item)
    {
        const auto* data = container.data();
        int first = 0;
        int count = int(container.size());
        while (count > 0)
        {
            const int half = count / 2;
            if (data[first + half] < item)
            {
                first += half + 1;
                count -= half + 1;
            }
            else
            {
                count = half;
            }
        }
        return first;
    }

    /** @brief Assigns `value` to every element of a contiguous container */
    template<contiguous_container C, class T> void fill(C& container, const T& value)
    {
        auto* it = container.data();
        for (auto* end = it + container.size(); it != end; ++it)
            *it = value;
    }

    /** @brief Reverses the order of the elements of a contiguous container, in place */
    template<contiguous_container C> void reverse(C& container)
    {
        auto* data = container.data();
        const size_t size = size_t(container.size());
        for (size_t i = 0; i < size / 2; ++i)
            std::swap(data[i], data[size - 1 - i]);
    }

    /** @returns true when no element of a contiguous container is less than the one before it, by `less` */
    template<contiguous_container C, class Less> bool is_sorted(const C& container, const Less& less)
    {
        const auto* data = container.data();
        for (size_t i = 1, n = size_t(container.size()); i < n; ++i)
        {
            if (less(data[i], data[i - 1]))
                return false;
        }
        return true;
    }

    /** @returns true when the elements of a contiguous container are in ascending order */
    template<contiguous_container C> bool is_sorted(const C& container)
    {
        return is_sorted(container, [](const auto& a, const auto& b) { return a < b; });
    }

    /////////////////////////////////////////////////////////////////////////////////////

    template<class T> T sum_all(const std::vector<T>& v)
    {
        T sum {};
        for (auto& item : v) sum += item;
        return sum;
    }

    template<class T, class Aggregate> Aggregate sum_all(
        const std::vector<T>& v, Aggregate (T::*selector)() const)
    {
        Aggregate sum {};
        for (auto& item : v)
            sum += (item.*selector)();
        return sum;
    }

    /////////////////////////////////////////////////////////////////////////////////////

    template<class T, class S> auto transform(const std::vector<T>& v, S (*transform)(const T&))
    {
        std::vector<S> t {};
        t.reserve(v.size());
        for (auto& item : v)
            t.emplace_back(transform(item));
        return t;
    }

    template<class T, class Transform> auto transform(const std::vector<T>& v, Transform transform)
    {
        std::vector<decltype(transform( T{} ))> t {};
        t.reserve(v.size());
        for (auto& item : v)
            t.emplace_back(transform(item));
        return t;
    }

    /////////////////////////////////////////////////////////////////////////////////////

    // rpp::sort moved to sort.h, so `import rpp.numeric;` alone reaches it. These two keep the
    // shapes only this header could offer: `sort<T>(v)`, and a const view over mutable elements

    /**
     * @brief Sorts a vector in ascending order
     * @param v The vector to sort, whose element type an explicit `rpp::sort<T>(v)` may name
     */
    template<class T, class A> FINLINE void sort(std::vector<T, A>& v)
    {
        rpp::insertion_sort(v.data(), v.size(), [](const T& a, const T& b) { return a < b; });
    }

    /**
     * @brief Sorts the elements an element_range views, with a custom comparison
     * @param v The range, taken by value, so a const range still sorts its mutable elements
     * @param comparison bool(T a, T b), true when a < b
     */
    template<typename T, typename Comparison>
    FINLINE void sort(element_range<T> v, const Comparison& comparison)
    {
        rpp::insertion_sort(v.data(), v.size(), comparison);
    }

    /////////////////////////////////////////////////////////////////////////////////////

    // can be removed in C++20
    template<class T, class A>
    inline bool operator==(const std::vector<T, A>& a, const std::vector<T, A>& b) noexcept
    {
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin());
    }

    template<class T, class A>
    inline bool operator!=(const std::vector<T, A>& a, const std::vector<T, A>& b) noexcept
    {
        return !(a == b);
    }

    /////////////////////////////////////////////////////////////////////////////////////
}
