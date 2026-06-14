#pragma once

#define NOMINMAX
#include <windows.h>
#include <string>
#include <format>
#include <utility>
#include <string_view>
#include <stdexcept>
#include <cstddef>

inline std::string wstring_to_utf8(const std::wstring& wstr)
{
    if (wstr.empty())
        return {};

    int size_needed = WideCharToMultiByte(
        CP_UTF8,
        0,
        wstr.data(),
        static_cast<int>(wstr.size()),
        nullptr,
        0,
        nullptr,
        nullptr
    );

    if (size_needed <= 0)
        return {};

    std::string result(size_needed, '\0');

    int converted = WideCharToMultiByte(
        CP_UTF8,
        0,
        wstr.data(),
        static_cast<int>(wstr.size()),
        result.data(),
        size_needed,
        nullptr,
        nullptr
    );

    if (converted <= 0)
        return {};

    return result;
}
inline std::wstring utf8_to_wstring(const std::string& str)
{
    if (str.empty())
        return {};

    int size_needed = MultiByteToWideChar(
        CP_UTF8,
        0,
        str.data(),
        static_cast<int>(str.size()),
        nullptr,
        0
    );

    if (size_needed <= 0)
        return {};

    std::wstring result(size_needed, L'\0');

    int converted = MultiByteToWideChar(
        CP_UTF8,
        0,
        str.data(),
        static_cast<int>(str.size()),
        result.data(),
        size_needed
    );

    if (converted <= 0)
        return {};

    return result;
}


template <typename... Args>
std::string formatstring(std::format_string<Args...> fmt, Args&&... args)
{
    return std::format(fmt, std::forward<Args>(args)...);
}


inline std::string utf16_to_utf8(std::wstring_view input)
{
    if (input.empty()) {
        return {};
    }

    int size_needed = WideCharToMultiByte(
        CP_UTF8,
        0,
        input.data(),
        static_cast<int>(input.size()),
        nullptr,
        0,
        nullptr,
        nullptr
    );

    if (size_needed <= 0) {
        return {};
    }

    std::string result;
    result.resize(static_cast<std::size_t>(size_needed));

    int written = WideCharToMultiByte(
        CP_UTF8,
        0,
        input.data(),
        static_cast<int>(input.size()),
        result.data(),
        size_needed,
        nullptr,
        nullptr
    );

    if (written <= 0) {
        return {};
    }

    return result;
}

inline std::string utf16_to_utf8(const std::wstring& input)
{
    return utf16_to_utf8(std::wstring_view(input));
}

inline std::string utf16_to_utf8(const wchar_t* input)
{
    if (!input) {
        return {};
    }

    return utf16_to_utf8(std::wstring_view(input));
}

template <std::size_t N>
inline std::string utf16_to_utf8(const wchar_t(&input)[N])
{
    std::size_t len = 0;
    while (len < N && input[len] != L'\0') {
        ++len;
    }

    return utf16_to_utf8(std::wstring_view(input, len));
}

inline std::wstring utf8_to_utf16(std::string_view input)
{
    if (input.empty()) {
        return {};
    }

    int size_needed = MultiByteToWideChar(
        CP_UTF8,
        0,
        input.data(),
        static_cast<int>(input.size()),
        nullptr,
        0
    );

    if (size_needed <= 0) {
        return {};
    }

    std::wstring result;
    result.resize(static_cast<std::size_t>(size_needed));

    int written = MultiByteToWideChar(
        CP_UTF8,
        0,
        input.data(),
        static_cast<int>(input.size()),
        result.data(),
        size_needed
    );

    if (written <= 0) {
        return {};
    }

    return result;
}

inline std::wstring utf8_to_utf16(const std::string& input)
{
    return utf8_to_utf16(std::string_view(input));
}

inline std::wstring utf8_to_utf16(const char* input)
{
    if (!input) {
        return {};
    }

    return utf8_to_utf16(std::string_view(input));
}

template <std::size_t N>
inline std::wstring utf8_to_utf16(const char(&input)[N])
{
    std::size_t len = 0;
    while (len < N && input[len] != '\0') {
        ++len;
    }

    return utf8_to_utf16(std::string_view(input, len));
}
