#pragma once
/**
 * A minimal sort header for reduced template instantiations, Copyright (c) 2023, Jorma Rebane
 * Distributed under MIT Software License
 * 
 * @note This implementation is NOT faster than std::sort, it simply produces smaller binaries.
 */
#include "config.h"
#include <stddef.h> // size_t
#include <stdint.h> // SIZE_MAX
#include <concepts> // std::same_as
#include <type_traits> // std::is_nothrow_move_constructible_v, std::is_nothrow_swappable_v
#include <utility> // std::move, std::swap, std::tuple_size

#ifndef RPP_SORT_INSERTION_MAX
    /// The longest list which rpp::unstable_sort() gives to insertion_sort(). A longer list goes to heap_sort().
    /// 0 compiles only heap_sort(), and SIZE_MAX compiles only insertion_sort()
    #define RPP_SORT_INSERTION_MAX 128
#endif

namespace rpp
{
    /**
     * @brief Concept for a comparison function used in sorting,
     *        which should be a callable with signature: bool(const T& a, const T& b)
     *        where the result is true if a < b, and false if a >= b
     */
    template<typename T, typename Comparison>
    concept sort_comparison = requires(const Comparison& cmp, const T& a, const T& b) {
        { cmp(a, b) } -> std::same_as<bool>;
    };

    /**
     * @brief Concept for a container with contiguous storage and random access,
     *        so it can be sorted efficiently with rpp::insertion_sort.
     *        The container must have:
     *         - T* data() member function returning pointer to contiguous storage
     *         - size_t|int size() const member function returning the number of elements
     *         - operator[](size_t|int) const for random access to elements
     */
    template<typename Container>
    concept contiguous_container = requires(Container& c, size_t index) {
        *c.data(); // data() must be dereferenceable (pointer-like)
        c.size();
        c[index];
    };

    /** 
     * @brief Deduces the raw element type from a contiguous container's data() pointer.
     */
    template<contiguous_container Container>
    using container_element_t = std::decay_t<decltype(std::declval<Container&>().data()[0])>;

    /**
     * @brief A simple insertion sort algorithm, stable and fast for a short list
     * @param data The data to sort
     * @param count The number of elements in the data
     * @param comparison The comparison function with signature:
     * bool(T a, T b) where result is true if a < b, false if a >= b
     */
    template<typename T, typename Comparison>
    NOINLINE void insertion_sort(T* data, size_t count, const Comparison& comparison)
        noexcept(noexcept(comparison(data[0], data[0])) &&
                 std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_assignable_v<T>)
        requires sort_comparison<T, Comparison>
    {
        for (size_t i = 1; i < count; ++i)
        {
            if (!comparison(data[i], data[i - 1])) // an item in place never moves, so equal items keep their order
                continue;
            // one move per shift beats a swap per shift, also for std::string on arm64
            T value = std::move(data[i]);
            size_t hole = i;
            do
            {
                data[hole] = std::move(data[hole - 1]);
                --hole;
            } while (hole > 0 && comparison(value, data[hole - 1]));
            data[hole] = std::move(value);
        }
    }

    template<typename Container, typename Comparison>
    FINLINE void insertion_sort(Container& container, const Comparison& comparison)
        noexcept(noexcept(insertion_sort(container.data(), container.size(), comparison)))
        requires contiguous_container<Container> &&
                 sort_comparison<container_element_t<Container>, Comparison>
    {
        insertion_sort(container.data(), container.size(), comparison);
    }

    /**
     * @brief A heap sort in O(n log n) with no allocation. It is not stable, so equal items can change their order
     * @param data The data to sort
     * @param count The number of elements in the data
     * @param comparison bool(T a, T b), true when a < b
     */
    template<typename T, typename Comparison>
    NOINLINE void heap_sort(T* data, size_t count, const Comparison& comparison)
        noexcept(noexcept(comparison(data[0], data[0])) && std::is_nothrow_swappable_v<T>)
        requires sort_comparison<T, Comparison>
    {
        // a swap per level, because a move per level is no faster for POD and slower for std::vector items
        using std::swap; // ADL finds the std::string swap, which a std::swap call before <string> misses
        auto sift_down = [&](size_t root, size_t end)
        {
            for (size_t child = 2 * root + 1; child < end; child = 2 * root + 1)
            {
                if (child + 1 < end && comparison(data[child], data[child + 1]))
                    ++child;
                if (!comparison(data[root], data[child]))
                    break;
                swap(data[root], data[child]);
                root = child;
            }
        };
        for (size_t root = count / 2; root > 0; --root)
            sift_down(root - 1, count);
        for (size_t end = count; end > 1; --end)
        {
            swap(data[0], data[end - 1]);
            sift_down(0, end - 1);
        }
    }

    /// Heap sorts a contiguous container with a comparison
    template<typename Container, typename Comparison>
    FINLINE void heap_sort(Container& container, const Comparison& comparison)
        noexcept(noexcept(heap_sort(container.data(), container.size(), comparison)))
        requires contiguous_container<Container> &&
                 sort_comparison<container_element_t<Container>, Comparison>
    {
        heap_sort(container.data(), container.size(), comparison);
    }

    /**
     * @brief Sorts with insertion_sort() up to RPP_SORT_INSERTION_MAX items, and with heap_sort() above.
     *        It is not stable above RPP_SORT_INSERTION_MAX items. rpp::sort() keeps the order of equal items
     * @param data The data to sort
     * @param count The number of elements in the data
     * @param comparison bool(T a, T b), true when a < b
     */
    template<typename T, typename Comparison>
    FINLINE void unstable_sort(T* data, size_t count, const Comparison& comparison)
        noexcept(noexcept(insertion_sort(data, count, comparison)) && noexcept(heap_sort(data, count, comparison)))
        requires sort_comparison<T, Comparison>
    {
        if constexpr (RPP_SORT_INSERTION_MAX == 0)
            heap_sort(data, count, comparison);
        else if constexpr (RPP_SORT_INSERTION_MAX == size_t(-1))
            insertion_sort(data, count, comparison);
        else if (count <= size_t(RPP_SORT_INSERTION_MAX))
            insertion_sort(data, count, comparison);
        else
            heap_sort(data, count, comparison);
    }

    /**
     * @brief Sorts a contiguous container with a custom comparison, and can change the order of equal items.
     *        A fixed size, such as of std::array, picks the sort at compile time
     * @param container Any container with data(), size() and operator[], such as std::vector
     * @param comparison bool(T a, T b), true when a < b
     */
    template<typename Container, typename Comparison>
    FINLINE void unstable_sort(Container&& container, const Comparison& comparison)
        requires contiguous_container<Container> &&
                 sort_comparison<container_element_t<Container>, Comparison>
    {
        using fixed = std::remove_cvref_t<Container>;
        if constexpr (requires { std::tuple_size<fixed>::value; })
        {
            if constexpr (RPP_SORT_INSERTION_MAX != 0 && std::tuple_size<fixed>::value <= size_t(RPP_SORT_INSERTION_MAX))
                insertion_sort(container.data(), container.size(), comparison);
            else
                heap_sort(container.data(), container.size(), comparison);
        }
        else
        {
            unstable_sort(container.data(), size_t(container.size()), comparison);
        }
    }

    /**
     * @brief Sorts a contiguous container in ascending order, and can change the order of equal items
     * @param container Any container with data(), size() and operator[], such as std::vector
     */
    template<typename Container>
    FINLINE void unstable_sort(Container&& container)
        requires contiguous_container<Container>
    {
        unstable_sort(container, [](const auto& a, const auto& b) { return a < b; });
    }

    /**
     * @brief Sorts a contiguous container in ascending order. It is stable, so equal items keep their order
     * @param container Any container with data(), size() and operator[], such as std::vector
     */
    template<typename Container>
    FINLINE void sort(Container&& container)
        requires contiguous_container<Container>
    {
        insertion_sort(container.data(), container.size(),
                       [](const auto& a, const auto& b) { return a < b; });
    }

    /**
     * @brief Sorts a contiguous container with a custom comparison. It is stable, so equal items keep their order
     * @param container Any container with data(), size() and operator[], such as std::vector
     * @param comparison bool(T a, T b), true when a < b
     */
    template<typename Container, typename Comparison>
    FINLINE void sort(Container&& container, const Comparison& comparison)
        requires contiguous_container<Container> &&
                 sort_comparison<container_element_t<Container>, Comparison>
    {
        insertion_sort(container.data(), container.size(), comparison);
    }
}
