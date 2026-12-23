module;
#include <mthread/macros.hpp>

export module mthread.core:result;

import std;

export namespace mthread::core::detail {

MTHREAD_CORE_API void copy_system_error_message(std::int32_t code, char* buf,
                                                std::size_t buf_size) noexcept;

} // namespace mthread::core::detail

export namespace mthread {

// 32-bit domain matches 32-bit code_value so `error` is 8 bytes with zero padding.
enum class error_domain : std::uint32_t { // NOLINT(performance-enum-size)
    none = 0,
    generic = 1,
    system = 2,
    io = 3,
    sync = 4,
    exec = 5,
    coro = 6,
    dns = 7,
    sim = 8,
    user_base = 1000,
};

enum class errc : std::uint8_t {
    ok = 0,
    cancelled,
    timed_out,
    invalid_argument,
    not_supported,
    would_block,
    already_exists,
    not_found,
    permission_denied,
    resource_exhausted,
    out_of_memory,
    closed,
    broken_pipe,
    eof,
    connection_reset,
    connection_refused,
    address_in_use,
    invalid_state,
    rejected,
    fault_injected,
};

struct alignas(8) [[nodiscard]] error {
    error_domain domain_value{error_domain::none};
    std::int32_t code_value{0};

    constexpr inline error() noexcept = default;
    constexpr inline error(error_domain d, std::int32_t c) noexcept
        : domain_value(c == 0 ? error_domain::none : d), code_value(c) {}
    constexpr inline error(errc e) noexcept
        : domain_value(e == errc::ok ? error_domain::none : error_domain::generic),
          code_value(static_cast<std::int32_t>(e)) {}

    [[nodiscard]] static constexpr inline error from_errno(int err_no) noexcept {
        return err_no == 0 ? error{}
                           : error{error_domain::system, static_cast<std::int32_t>(err_no)};
    }

    [[nodiscard]] static constexpr inline error from_system(std::int32_t os_code) noexcept {
        return os_code == 0 ? error{} : error{error_domain::system, os_code};
    }

    [[nodiscard]] constexpr inline bool is_ok() const noexcept {
        return domain_value == error_domain::none && code_value == 0;
    }
    [[nodiscard]] constexpr inline bool is_error() const noexcept { return !is_ok(); }
    [[nodiscard]] constexpr inline error_domain domain() const noexcept { return domain_value; }
    [[nodiscard]] constexpr inline std::int32_t code() const noexcept { return code_value; }

    [[nodiscard]] constexpr inline std::optional<errc> to_errc() const noexcept {
        if (domain_value == error_domain::generic) {
            return static_cast<errc>(code_value);
        }
        if (is_ok()) {
            return errc::ok;
        }
        return std::nullopt;
    }

    [[nodiscard]] MTHREAD_CORE_API std::string_view domain_name() const noexcept;
    [[nodiscard]] MTHREAD_CORE_API std::string_view static_message() const noexcept;
    [[nodiscard]] MTHREAD_CORE_API std::string_view
    format_message(char* buf, std::size_t buf_size) const noexcept;
    [[nodiscard]] MTHREAD_CORE_API std::string message() const;

    friend constexpr bool operator==(error, error) noexcept = default;
    friend constexpr auto operator<=>(error, error) noexcept = default;
};

template <typename T = void> using result = std::expected<T, error>;

[[nodiscard]] constexpr inline result<void> ok() noexcept {
    return {};
}

template <typename T> [[nodiscard]] constexpr inline result<std::decay_t<T>> ok(T&& value) {
    return result<std::decay_t<T>>{std::in_place, std::forward<T>(value)};
}

[[nodiscard]] constexpr inline std::unexpected<error> fail(error err) noexcept {
    return std::unexpected{err};
}

[[nodiscard]] constexpr inline std::unexpected<error> fail(errc code) noexcept {
    return std::unexpected{error{code}};
}

[[nodiscard]] constexpr inline std::unexpected<error> fail(error_domain domain,
                                                           std::int32_t code) noexcept {
    return std::unexpected{error{domain, code}};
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
    char what_buf_[256]{};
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
