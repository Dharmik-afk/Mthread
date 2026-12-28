module;
#include <mthread/macros.hpp>

export module mthread.core:result;

import std;

export namespace mthread {

enum class errc : std::uint8_t {
    ok = 0,
    timed_out,
    cancelled,
    closed,
    invalid_argument,
    misuse,
    resource_exhausted,
    would_block,
};

class [[nodiscard]] error {
public:
    constexpr inline error() noexcept = default;
    constexpr inline error(errc c) noexcept : code_(c) {}

    [[nodiscard]] constexpr inline errc code() const noexcept { return code_; }
    [[nodiscard]] constexpr inline bool is_ok() const noexcept { return code_ == errc::ok; }
    [[nodiscard]] constexpr inline bool is_error() const noexcept { return code_ != errc::ok; }

    [[nodiscard]] constexpr inline std::string_view message() const noexcept {
        switch (code_) {
        case errc::ok:
            return "ok";
        case errc::timed_out:
            return "timed out";
        case errc::cancelled:
            return "cancelled";
        case errc::closed:
            return "closed";
        case errc::invalid_argument:
            return "invalid argument";
        case errc::misuse:
            return "misuse";
        case errc::resource_exhausted:
            return "resource exhausted";
        case errc::would_block:
            return "would block";
        }
        return "unknown error";
    }

    friend constexpr bool operator==(error, error) noexcept = default;
    friend constexpr auto operator<=>(error, error) noexcept = default;
    friend constexpr bool operator==(error lhs, errc rhs) noexcept { return lhs.code_ == rhs; }

private:
    errc code_{errc::ok};
};

template <typename T = void> using result = std::expected<T, error>;

[[nodiscard]] constexpr inline result<void> ok() noexcept {
    return {};
}

template <typename T> [[nodiscard]] constexpr inline result<std::decay_t<T>> ok(T&& value) {
    return result<std::decay_t<T>>{std::in_place, std::forward<T>(value)};
}

[[nodiscard]] constexpr inline std::unexpected<error> fail(error err) noexcept {
    if !consteval {
        MTHREAD_REQUIRE(err.is_error());
    }
    return std::unexpected{err};
}

[[nodiscard]] constexpr inline std::unexpected<error> fail(errc code) noexcept {
    if !consteval {
        MTHREAD_REQUIRE(code != errc::ok);
    }
    return std::unexpected{error{code}};
}

#if !MTHREAD_NO_EXCEPTIONS
class MTHREAD_CORE_API error_exception final : public std::exception {
public:
    explicit error_exception(error err) noexcept;
    ~error_exception() noexcept override;

    error_exception(const error_exception&) noexcept = default;
    error_exception& operator=(const error_exception&) noexcept = default;
    error_exception(error_exception&&) noexcept = default;
    error_exception& operator=(error_exception&&) noexcept = default;

    [[nodiscard]] const char* what() const noexcept override;
    [[nodiscard]] inline error value() const noexcept { return err_; }

private:
    error err_;
};

template <typename T> [[nodiscard]] inline T value_or_throw(result<T> res) {
    if (!res) {
        throw error_exception{res.error()};
    }
    if constexpr (!std::is_void_v<T>) {
        return std::move(*res);
    }
}

[[nodiscard]] MTHREAD_CORE_API error error_from_current_exception() noexcept;
#endif

} // namespace mthread

export namespace std {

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

} // namespace std
