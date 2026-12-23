module;
#include <mthread/macros.hpp>

export module mthread.diag:formatters;

import std;
import mthread.core;

export namespace std {

template <> struct formatter<mthread::version_info, char> {
    constexpr auto parse(format_parse_context& ctx) { return ctx.begin(); }

    template <typename FormatContext>
    auto format(const mthread::version_info& ver, FormatContext& ctx) const {
        return format_to(ctx.out(), "{}", ver.string);
    }
};

template <> struct formatter<mthread::error_domain, char> {
    constexpr auto parse(format_parse_context& ctx) { return ctx.begin(); }

    template <typename FormatContext>
    auto format(mthread::error_domain domain, FormatContext& ctx) const {
        return format_to(ctx.out(), "{}", mthread::error{domain, 1}.domain_name());
    }
};

template <> struct formatter<mthread::errc, char> {
    constexpr auto parse(format_parse_context& ctx) { return ctx.begin(); }

    template <typename FormatContext> auto format(mthread::errc code, FormatContext& ctx) const {
        return format_to(ctx.out(), "{}", mthread::error{code}.static_message());
    }
};

template <> struct formatter<mthread::error, char> {
    constexpr auto parse(format_parse_context& ctx) { return ctx.begin(); }

    template <typename FormatContext>
    auto format(const mthread::error& err, FormatContext& ctx) const {
        if (err.is_ok()) {
            return format_to(ctx.out(), "ok");
        }
        char buf[256]{};
        const auto msg = err.format_message(buf, sizeof(buf));
        return format_to(ctx.out(), "{}:{} ({})", err.domain_name(), err.code(), msg);
    }
};

template <> struct formatter<mthread::clock_source::time_point, char> {
    constexpr auto parse(format_parse_context& ctx) { return ctx.begin(); }

    template <typename FormatContext>
    auto format(const mthread::clock_source::time_point& tp, FormatContext& ctx) const {
        return format_to(ctx.out(), "{}ns", tp.time_since_epoch().count());
    }
};

template <> struct formatter<mthread::inplace_stop_token, char> {
    constexpr auto parse(format_parse_context& ctx) { return ctx.begin(); }

    template <typename FormatContext>
    auto format(const mthread::inplace_stop_token& tok, FormatContext& ctx) const {
        return format_to(ctx.out(), "stop_token(possible={}, requested={})", tok.stop_possible(),
                         tok.stop_requested());
    }
};

template <> struct formatter<mthread::task_context, char> {
    constexpr auto parse(format_parse_context& ctx) { return ctx.begin(); }

    template <typename FormatContext>
    auto format(const mthread::task_context& tctx, FormatContext& ctx) const {
        if (tctx.deadline()) {
            return format_to(ctx.out(), "task_context(trace={}, span={}, deadline={}, shielded={})",
                             tctx.trace().value, tctx.span().value, *tctx.deadline(),
                             tctx.is_shielded());
        }
        return format_to(ctx.out(), "task_context(trace={}, span={}, deadline=none, shielded={})",
                         tctx.trace().value, tctx.span().value, tctx.is_shielded());
    }
};

} // namespace std
