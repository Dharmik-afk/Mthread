module;
#include <mthread/macros.hpp>

export module mthread.diag:formatters;

import std;
import mthread.core;
import mthread.exec;

namespace mthread::diag::detail {

[[nodiscard]] constexpr inline std::string_view task_state_name(task_state s) noexcept {
    switch (s) {
    case task_state::scheduled:
        return "scheduled";
    case task_state::queued:
        return "queued";
    case task_state::running:
        return "running";
    case task_state::done:
        return "done";
    case task_state::failed:
        return "failed";
    case task_state::cancelled:
        return "cancelled";
    }
    return "unknown";
}

[[nodiscard]] constexpr inline std::string_view pool_state_name(pool_state s) noexcept {
    switch (s) {
    case pool_state::open:
        return "open";
    case pool_state::closing:
        return "closing";
    case pool_state::closed:
        return "closed";
    }
    return "unknown";
}

[[nodiscard]] constexpr inline std::string_view priority_name(priority p) noexcept {
    switch (p) {
    case priority::low:
        return "low";
    case priority::normal:
        return "normal";
    case priority::high:
        return "high";
    }
    return "unknown";
}

} // namespace mthread::diag::detail

export namespace std {

template <> struct formatter<mthread::version_info, char> {
    constexpr auto parse(format_parse_context& ctx) { return ctx.begin(); }

    template <typename FormatContext>
    auto format(const mthread::version_info& ver, FormatContext& ctx) const {
        return format_to(ctx.out(), "{}", ver.string);
    }
};

template <> struct formatter<mthread::errc, char> {
    constexpr auto parse(format_parse_context& ctx) { return ctx.begin(); }

    template <typename FormatContext> auto format(mthread::errc code, FormatContext& ctx) const {
        return format_to(ctx.out(), "{}", mthread::error{code}.message());
    }
};

template <> struct formatter<mthread::error, char> {
    constexpr auto parse(format_parse_context& ctx) { return ctx.begin(); }

    template <typename FormatContext>
    auto format(const mthread::error& err, FormatContext& ctx) const {
        return format_to(ctx.out(), "{}", err.message());
    }
};

template <> struct formatter<mthread::time_point, char> {
    constexpr auto parse(format_parse_context& ctx) { return ctx.begin(); }

    template <typename FormatContext>
    auto format(const mthread::time_point& tp, FormatContext& ctx) const {
        return format_to(ctx.out(), "{}ns", tp.time_since_epoch().count());
    }
};

template <> struct formatter<mthread::stop_token, char> {
    constexpr auto parse(format_parse_context& ctx) { return ctx.begin(); }

    template <typename FormatContext>
    auto format(const mthread::stop_token& tok, FormatContext& ctx) const {
        return format_to(ctx.out(), "stop_token(valid={}, requested={})", tok.valid(),
                         tok.requested());
    }
};

template <> struct formatter<mthread::task_state, char> {
    constexpr auto parse(format_parse_context& ctx) { return ctx.begin(); }

    template <typename FormatContext>
    auto format(mthread::task_state state, FormatContext& ctx) const {
        return format_to(ctx.out(), "{}", mthread::diag::detail::task_state_name(state));
    }
};

template <> struct formatter<mthread::pool_state, char> {
    constexpr auto parse(format_parse_context& ctx) { return ctx.begin(); }

    template <typename FormatContext>
    auto format(mthread::pool_state state, FormatContext& ctx) const {
        return format_to(ctx.out(), "{}", mthread::diag::detail::pool_state_name(state));
    }
};

template <> struct formatter<mthread::priority, char> {
    constexpr auto parse(format_parse_context& ctx) { return ctx.begin(); }

    template <typename FormatContext>
    auto format(mthread::priority prio, FormatContext& ctx) const {
        return format_to(ctx.out(), "{}", mthread::diag::detail::priority_name(prio));
    }
};

} // namespace std
