// A very small test runner, so the native tests need no packages.
#pragma once

#include <windows.h>

#include <cstdio>
#include <cwchar>
#include <exception>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace check
{
    struct Case
    {
        const char* name;
        void (*run)();
    };

    inline std::vector<Case>& All()
    {
        static std::vector<Case> cases;
        return cases;
    }

    struct Add
    {
        Add(const char* name, void (*run)()) { All().push_back({name, run}); }
    };

    template <typename T>
    std::string Text(const T& value)
    {
        [[maybe_unused]] char buffer[64];
        if constexpr (std::is_same_v<T, bool>)
            return value ? "true" : "false";
        else if constexpr (std::is_enum_v<T>)
            return Text(static_cast<long long>(value));
        else if constexpr (std::is_pointer_v<T>)
            sprintf_s(buffer, "%p", static_cast<const void*>(value));
        else
            sprintf_s(buffer, "%lld (0x%llX)", static_cast<long long>(value), static_cast<unsigned long long>(value));
        return buffer;
    }

    [[noreturn]] inline void Fail(const char* file, int line, const std::string& what)
    {
        throw std::runtime_error(std::string(file) + "(" + std::to_string(line) + "): " + what);
    }

    template <typename E, typename A>
    void Equal(const E& expected, const A& actual, const char* text, const char* file, int line)
    {
        if (!(actual == static_cast<A>(expected)))
            Fail(file, line, std::string(text) + ": expected " + Text(static_cast<A>(expected)) + ", got " + Text(actual));
    }

    // Runs every case whose name contains one of `filters` (all when there are none). Returns the exit code.
    inline int Run(const std::vector<std::wstring>& filters)
    {
        int failed = 0, ran = 0;
        for (const Case& test : All())
        {
            std::wstring name;
            for (const char* c = test.name; *c; ++c)
                name.push_back(static_cast<wchar_t>(*c));
            bool wanted = filters.empty();
            for (const std::wstring& filter : filters)
                wanted = wanted || name.find(filter) != std::wstring::npos;
            if (!wanted)
                continue;

            ++ran;
            const ULONGLONG start = GetTickCount64();
            std::string error;
            try
            {
                test.run();
            }
            catch (const std::exception& e)
            {
                error = e.what();
            }
            const auto ms = static_cast<unsigned long long>(GetTickCount64() - start);
            if (error.empty())
                printf("[pass] %s (%llu ms)\n", test.name, ms);
            else
                printf("[FAIL] %s (%llu ms)\n       %s\n", test.name, ms, error.c_str());
            fflush(stdout);
            failed += error.empty() ? 0 : 1;
        }
        printf("%d run, %d passed, %d failed\n", ran, ran - failed, failed);
        fflush(stdout);
        return failed == 0 && ran > 0 ? 0 : 1;
    }
}

#define TEST(name)                                                                                                     \
    static void name();                                                                                                \
    static const check::Add add_##name{#name, name};                                                                   \
    static void name()

#define CHECK(condition)                                                                                               \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(condition))                                                                                              \
            check::Fail(__FILE__, __LINE__, #condition " is false");                                                   \
    } while (false)

#define CHECK_EQ(expected, actual) check::Equal((expected), (actual), #actual, __FILE__, __LINE__)
