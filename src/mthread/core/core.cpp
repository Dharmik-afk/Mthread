module;
#include <mthread/macros.hpp>
#include <string.h> // NOLINT(modernize-deprecated-headers) — POSIX strerror_r lives in <string.h>

module mthread.core;

import std;

namespace {

[[maybe_unused]] [[nodiscard]] inline const char*
extract_strerror_r_result(int rc, const char* buf) noexcept {
    return rc == 0 ? buf : "unknown system error";
}

[[maybe_unused]] [[nodiscard]] inline const char*
extract_strerror_r_result(char* msg, const char* /*unused*/) noexcept {
    return msg != nullptr ? msg : "unknown system error";
}

void copy_c_str(char* dst, std::size_t dst_size, const char* src) noexcept {
    if (dst == nullptr || dst_size == 0) {
        return;
    }
    if (src == nullptr) {
        dst[0] = '\0';
        return;
    }
    const std::size_t len = std::min(std::strlen(src), dst_size - 1);
    if (len > 0) {
        std::memcpy(dst, src, len);
    }
    dst[len] = '\0';
}

class steady_clock_source final : public mthread::clock_source_base<steady_clock_source, false> {
public:
    [[nodiscard]] time_point now() const noexcept {
        return time_point{std::chrono::steady_clock::now().time_since_epoch()};
    }
};

} // namespace

namespace mthread::core::detail {

void on_assert_fail(const char* file, int line, const char* func, const char* expr) noexcept {
    std::cerr << "Mthread assertion failed: (" << (expr ? expr : "<unknown>") << ") at "
              << (file ? file : "<unknown>") << ':' << line << " in " << (func ? func : "<unknown>")
              << '\n';
    std::cerr.flush();
    std::abort();
}

void copy_system_error_message(std::int32_t code, char* buf, std::size_t buf_size) noexcept {
    if (buf == nullptr || buf_size == 0) {
        return;
    }
    buf[0] = '\0';
#if defined(_WIN32)
    if (::strerror_s(buf, buf_size, static_cast<int>(code)) != 0) {
        copy_c_str(buf, buf_size, "unknown system error");
    }
#else
    const char* msg =
        extract_strerror_r_result(::strerror_r(static_cast<int>(code), buf, buf_size), buf);
    if (msg != buf) {
        copy_c_str(buf, buf_size, msg);
    }
#endif
}

} // namespace mthread::core::detail

namespace mthread {

std::string_view error::domain_name() const noexcept {
    switch (domain_value) {
    case error_domain::none:
        return "none";
    case error_domain::generic:
        return "generic";
    case error_domain::system:
        return "system";
    case error_domain::io:
        return "io";
    case error_domain::sync:
        return "sync";
    case error_domain::exec:
        return "exec";
    case error_domain::coro:
        return "coro";
    case error_domain::dns:
        return "dns";
    case error_domain::sim:
        return "sim";
    case error_domain::user_base:
        return "user";
    }
    if (static_cast<std::uint32_t>(domain_value) >
        static_cast<std::uint32_t>(error_domain::user_base)) {
        return "user";
    }
    return "custom";
}

std::string_view error::static_message() const noexcept {
    if (is_ok()) {
        return "ok";
    }
    if (domain_value == error_domain::generic) {
        switch (static_cast<errc>(code_value)) {
        case errc::ok:
            return "ok";
        case errc::cancelled:
            return "operation cancelled";
        case errc::timed_out:
            return "operation timed out";
        case errc::invalid_argument:
            return "invalid argument";
        case errc::not_supported:
            return "operation not supported";
        case errc::would_block:
            return "operation would block";
        case errc::already_exists:
            return "already exists";
        case errc::not_found:
            return "not found";
        case errc::permission_denied:
            return "permission denied";
        case errc::resource_exhausted:
            return "resource exhausted";
        case errc::out_of_memory:
            return "out of memory";
        case errc::closed:
            return "closed";
        case errc::broken_pipe:
            return "broken pipe";
        case errc::eof:
            return "end of file";
        case errc::connection_reset:
            return "connection reset";
        case errc::connection_refused:
            return "connection refused";
        case errc::address_in_use:
            return "address in use";
        case errc::invalid_state:
            return "invalid state";
        case errc::rejected:
            return "task rejected";
        case errc::fault_injected:
            return "fault injected";
        }
    }
    if (domain_value == error_domain::system) {
        return "system error";
    }
    return "domain error";
}

std::string_view error::format_message(char* buf, std::size_t buf_size) const noexcept {
    if (domain_value == error_domain::system && buf != nullptr && buf_size > 0) {
        core::detail::copy_system_error_message(code_value, buf, buf_size);
        return std::string_view{buf};
    }
    return static_message();
}

std::string error::message() const {
    if (domain_value == error_domain::system) {
        char buf[256]{};
        core::detail::copy_system_error_message(code_value, buf, sizeof(buf));
        return std::string{buf};
    }
    return std::string{static_message()};
}

#if !MTHREAD_NO_EXCEPTIONS
error_exception::error_exception(error err) noexcept : err_(err) {
    if (err_.domain() == error_domain::system) {
        core::detail::copy_system_error_message(err_.code(), what_buf_, sizeof(what_buf_));
    } else {
        const auto msg = err_.static_message();
        const std::size_t n = std::min(msg.size(), sizeof(what_buf_) - 1);
        if (n > 0) {
            std::memcpy(what_buf_, msg.data(), n);
        }
        what_buf_[n] = '\0';
    }
}

error_exception::~error_exception() noexcept = default;

const char* error_exception::what() const noexcept {
    return what_buf_;
}

error error_from_current_exception() noexcept {
    const auto eptr = std::current_exception();
    if (!eptr) {
        return {};
    }
    try {
        std::rethrow_exception(eptr);
    } catch (const error_exception& ex) {
        return ex.value();
    } catch (const std::system_error& ex) {
        return error::from_system(ex.code().value());
    } catch (const std::bad_alloc&) {
        return error{errc::out_of_memory};
    } catch (...) {
        return error{errc::invalid_state};
    }
}
#endif

clock_source& steady_clock() noexcept {
    static steady_clock_source instance;
    return instance;
}

} // namespace mthread
