#pragma once
// Structured logger. Writes to loathe.log next to the DLL (the previous run is kept
// as loathe.prev.log), keeps the last lines in memory for the dashboard, and can
// mirror to a console window.
#include <cstdint>
#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace loathe::log {

enum class Level { Debug, Info, Warn, Error };

struct Entry
{
    uint64_t seq = 0;
    std::string time;  // HH:MM:SS.mmm
    Level level = Level::Info;
    std::string tag;
    std::string text;
};

void init(const std::wstring& file, bool console);
void shutdown();
void set_level(Level level);
Level level();
const char* level_name(Level level);
Level level_from(std::string_view name, Level fallback = Level::Info);

void write(Level level, std::string_view tag, std::string_view text);

// Lines after seq, oldest first, at most max of them.
std::vector<Entry> recent(uint64_t after_seq = 0, size_t max = 500);

// Called for every new line (from the writing thread). One sink at a time.
void set_sink(std::function<void(const Entry&)> sink);

template <class... A> void debug(std::string_view tag, std::format_string<A...> f, A&&... a)
{
    if (level() <= Level::Debug) write(Level::Debug, tag, std::format(f, std::forward<A>(a)...));
}
template <class... A> void info(std::string_view tag, std::format_string<A...> f, A&&... a)
{
    write(Level::Info, tag, std::format(f, std::forward<A>(a)...));
}
template <class... A> void warn(std::string_view tag, std::format_string<A...> f, A&&... a)
{
    write(Level::Warn, tag, std::format(f, std::forward<A>(a)...));
}
template <class... A> void error(std::string_view tag, std::format_string<A...> f, A&&... a)
{
    write(Level::Error, tag, std::format(f, std::forward<A>(a)...));
}

}
