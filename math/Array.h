#pragma once
#include <cstddef>

template <typename T, int N>
struct Array {
    // Default-initialized raw data sequence so brace init like `Array<X, 2> arr{};` works cleanly
    T m_Data[N]{};

    // Read/Write indexing
    T& operator[](int index) { return m_Data[index]; }
    const T& operator[](int index) const { return m_Data[index]; }

    // Pointer hooks for Vulkan
    T* data() { return m_Data; }
    const T* data() const { return m_Data; }

    // Iterators for range-based loops / STL compatibility
    T* begin() { return m_Data; }
    T* end() { return m_Data + N; }
    const T* begin() const { return m_Data; }
    const T* end() const { return m_Data + N; }

    // Hard count property
    constexpr int size() const { return N; }
};