module;
#include <mthread/macros.hpp>

export module mthread.coro:strand;

import std;
import mthread.core;
import mthread.exec;
import :co_task;

namespace mthread::coro_detail {

struct strand_node {
    void (*invoke)(strand_node* self, bool dropped) noexcept {nullptr};
    strand_node* next{nullptr};
};

struct strand_state : std::enable_shared_from_this<strand_state> {
    std::mutex mtx;
    coro_scheduler sched{};
    priority prio{priority::normal};
    std::size_t budget{default_coop_budget};
    bool running{false};
    strand_node* head{nullptr};
    strand_node* tail{nullptr};
    // Shared keep-alive held by an in-flight drain thunk scheduled on `sched`.
    std::shared_ptr<strand_state> inflight_keepalive{};

    inline strand_state(coro_scheduler s, std::size_t b) noexcept
        : sched(s), budget(std::max<std::size_t>(1, b)) {}

    [[nodiscard]] inline strand_node* pop_front_locked() noexcept {
        if (head == nullptr) {
            return nullptr;
        }
        strand_node* n = head;
        head = n->next;
        if (head == nullptr) {
            tail = nullptr;
        }
        n->next = nullptr;
        return n;
    }

    static inline void drain_thunk(void* raw, bool dropped) noexcept {
        auto* self = static_cast<strand_state*>(raw);
        std::shared_ptr<strand_state> keepalive;
        {
            std::scoped_lock lk(self->mtx);
            keepalive = std::move(self->inflight_keepalive);
        }
        self->drain_loop(keepalive, dropped);
    }

    inline void drain_loop(std::shared_ptr<strand_state>& keepalive, bool dropped) noexcept {
        std::size_t limit = dropped ? std::numeric_limits<std::size_t>::max() : budget;
        for (;;) {
            std::size_t ran = 0;
            while (ran < limit) {
                strand_node* node = nullptr;
                {
                    std::scoped_lock lk(mtx);
                    node = pop_front_locked();
                    if (node == nullptr) {
                        running = false;
                        return;
                    }
                }
                // Invoke strictly OUTSIDE strand mutex.
                node->invoke(node, dropped);
                ++ran;
            }

            bool more = false;
            {
                std::scoped_lock lk(mtx);
                more = (head != nullptr);
                if (!more) {
                    running = false;
                    return;
                }
                inflight_keepalive = keepalive;
            }

            auto res = sched.post(prio, &drain_thunk, this);
            if (res.has_value()) {
                return;
            }

            // Re-post failed (errc::closed or errc::resource_exhausted):
            // clear keepalive and drain all remaining queued items iteratively inline
            // with NO lock held so close() never drops work and stop() releases frames.
            {
                std::scoped_lock lk(mtx);
                inflight_keepalive.reset();
            }
            limit = std::numeric_limits<std::size_t>::max();
        }
    }

    inline void enqueue(strand_node* node, bool allow_inline_start = true) noexcept {
        bool start_drain = false;
        std::shared_ptr<strand_state> keepalive;
        {
            std::scoped_lock lk(mtx);
            node->next = nullptr;
            if (tail != nullptr) {
                tail->next = node;
            } else {
                head = node;
            }
            tail = node;
            if (!running) {
                running = true;
                start_drain = true;
                keepalive = shared_from_this();
                inflight_keepalive = keepalive;
            }
        }
        if (!start_drain) {
            return;
        }
        if (sched.valid()) {
            auto res = sched.post(prio, &drain_thunk, this);
            if (res.has_value()) {
                return;
            }
        }
        {
            std::scoped_lock lk(mtx);
            inflight_keepalive.reset();
        }
        if (allow_inline_start) {
            drain_loop(keepalive, false);
        } else {
            drain_loop(keepalive, true);
        }
    }
};

template <typename Fn> struct strand_post_node final : strand_node {
    Fn fn;

    explicit inline strand_post_node(Fn&& f) : fn(std::move(f)) {
        invoke = [](strand_node* self, bool dropped) noexcept {
            auto* n = static_cast<strand_post_node*>(self);
            auto local_fn = std::move(n->fn);
            delete n;
            if (!dropped) {
                local_fn();
            }
        };
    }
};

template <typename T, typename Fn> struct strand_run_node final : strand_node {
    Fn fn;
    task_completer<T> completer;

    inline strand_run_node(Fn&& f, task_completer<T> c)
        : fn(std::move(f)), completer(std::move(c)) {
        invoke = [](strand_node* self, bool dropped) noexcept {
            auto* n = static_cast<strand_run_node*>(self);
            auto local_fn = std::move(n->fn);
            auto comp = std::move(n->completer);
            delete n;
            if (dropped || !comp.begin()) {
                comp.set_error(errc::cancelled);
                return;
            }
#if !MTHREAD_NO_EXCEPTIONS
            try {
#endif
                if constexpr (std::is_void_v<T>) {
                    if constexpr (std::invocable<Fn&, stop_token>) {
                        using raw_t = std::invoke_result_t<Fn&, stop_token>;
                        if constexpr (std::same_as<raw_t, result<void>>) {
                            comp.set_result(std::invoke(local_fn, comp.token()));
                        } else {
                            std::invoke(local_fn, comp.token());
                            comp.set_value();
                        }
                    } else {
                        using raw_t = std::invoke_result_t<Fn&>;
                        if constexpr (std::same_as<raw_t, result<void>>) {
                            comp.set_result(std::invoke(local_fn));
                        } else {
                            std::invoke(local_fn);
                            comp.set_value();
                        }
                    }
                } else {
                    if constexpr (std::invocable<Fn&, stop_token>) {
                        using raw_t = std::invoke_result_t<Fn&, stop_token>;
                        if constexpr (std::same_as<raw_t, result<T>>) {
                            comp.set_result(std::invoke(local_fn, comp.token()));
                        } else {
                            comp.set_value(std::invoke(local_fn, comp.token()));
                        }
                    } else {
                        using raw_t = std::invoke_result_t<Fn&>;
                        if constexpr (std::same_as<raw_t, result<T>>) {
                            comp.set_result(std::invoke(local_fn));
                        } else {
                            comp.set_value(std::invoke(local_fn));
                        }
                    }
                }
#if !MTHREAD_NO_EXCEPTIONS
            } catch (...) {
                comp.set_error(error_from_current_exception());
            }
#endif
        };
    }
};

template <typename T> struct strand_is_result : std::false_type {};
template <typename T> struct strand_is_result<result<T>> : std::true_type {};

template <typename T> struct strand_unwrap_result {
    using type = T;
};
template <typename T> struct strand_unwrap_result<result<T>> {
    using type = T;
};

template <typename Fn, typename... Args> struct strand_invoke_meta {
    static constexpr bool takes_stop =
        std::invocable<std::decay_t<Fn>, stop_token, std::decay_t<Args>...>;
    using raw_invoke =
        std::conditional_t<takes_stop,
                           std::invoke_result<std::decay_t<Fn>, stop_token, std::decay_t<Args>...>,
                           std::invoke_result<std::decay_t<Fn>, std::decay_t<Args>...>>;
    using raw_type = typename raw_invoke::type;
    using safe_raw = std::conditional_t<std::is_reference_v<raw_type>, void, raw_type>;
    using value_type = std::remove_cv_t<typename strand_unwrap_result<safe_raw>::type>;
};

} // namespace mthread::coro_detail

export namespace mthread {

// Move-only FIFO serialized execution strand over a worker_pool or coro_scheduler (Decision #6).
// Guarantees at most one item runs on the strand at a time with cooperative budgeting and
// iterative inline drain if re-posting fails (errc::closed or errc::resource_exhausted).
class strand {
    explicit inline strand(std::shared_ptr<coro_detail::strand_state> state) noexcept
        : state_(std::move(state)) {}

public:
    explicit inline strand(worker_pool& pool, std::size_t budget = default_coop_budget)
        : state_(std::make_shared<coro_detail::strand_state>(coro_scheduler::from_pool(pool),
                                                             budget)) {}

    explicit inline strand(coro_scheduler sched, std::size_t budget = default_coop_budget)
        : state_(std::make_shared<coro_detail::strand_state>(sched, budget)) {}

    inline ~strand() noexcept = default;

    strand(const strand&) = delete;
    strand& operator=(const strand&) = delete;

    inline strand(strand&&) noexcept = default;
    inline strand& operator=(strand&&) noexcept = default;

    [[nodiscard]] static inline result<strand> create(worker_pool& pool,
                                                      std::size_t budget = default_coop_budget) {
        if (budget == 0) {
            return fail(errc::invalid_argument);
        }
        return ok(strand{
            std::make_shared<coro_detail::strand_state>(coro_scheduler::from_pool(pool), budget)});
    }

    // Zero-allocation coroutine transfer onto this strand (intrusive node in awaiter frame).
    [[nodiscard]] inline auto schedule() noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        struct clean_awaiter {
            struct owner_node : coro_detail::strand_node {
                clean_awaiter* owner{nullptr};
            };

            std::shared_ptr<coro_detail::strand_state> state;
            owner_node node{};
            std::coroutine_handle<> caller{};

            static inline void resume_node(coro_detail::strand_node* self,
                                           bool /*dropped*/) noexcept {
                auto* n = static_cast<owner_node*>(self);
                auto h = n->owner->caller;
                if (h) {
                    h.resume();
                }
            }

            [[nodiscard]] inline bool await_ready() const noexcept { return false; }

            inline void await_suspend(std::coroutine_handle<> h) noexcept {
                caller = h;
                node.owner = this;
                node.invoke = &resume_node;
                state->enqueue(&node, true);
            }

            inline void await_resume() const noexcept {}
        };
        return clean_awaiter{.state = state_};
    }

    template <typename Fn, typename... Args>
        requires std::constructible_from<std::decay_t<Fn>, Fn> &&
                 (std::constructible_from<std::decay_t<Args>, Args> && ...) &&
                 std::invocable<std::decay_t<Fn>, std::decay_t<Args>...>
    [[nodiscard]] result<void> post(Fn&& fn, Args&&... args) {
        MTHREAD_REQUIRE(state_ != nullptr);
        using raw_t = std::invoke_result_t<std::decay_t<Fn>, std::decay_t<Args>...>;
        static_assert(std::is_void_v<raw_t>, "strand::post requires a callable returning void");

        auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
        auto bound_args = std::make_tuple(std::forward<Args>(args)...);
        auto closure = [f = std::move(bound_fn), a = std::move(bound_args)]() mutable noexcept {
#if !MTHREAD_NO_EXCEPTIONS
            try {
                std::apply([&](auto&... xs) { std::invoke(std::move(f), std::move(xs)...); }, a);
                // NOLINTNEXTLINE(bugprone-empty-catch) -- fire-and-forget post() must stay noexcept
            } catch (...) {
                // Keep fire-and-forget post() noexcept without terminating the worker.
            }
#else
            std::apply([&](auto&... xs) { std::invoke(std::move(f), std::move(xs)...); }, a);
#endif
        };
        auto* node =
            new (std::nothrow) coro_detail::strand_post_node<decltype(closure)>{std::move(closure)};
        if (node == nullptr) {
            return fail(errc::resource_exhausted);
        }
        state_->enqueue(node, true);
        return ok();
    }

    template <typename Fn, typename... Args>
        requires std::constructible_from<std::decay_t<Fn>, Fn> &&
                 (std::constructible_from<std::decay_t<Args>, Args> && ...) &&
                 (std::invocable<std::decay_t<Fn>, stop_token, std::decay_t<Args>...> ||
                  std::invocable<std::decay_t<Fn>, std::decay_t<Args>...>)
    [[nodiscard]] auto run(Fn&& fn, Args&&... args)
        -> task<typename coro_detail::strand_invoke_meta<Fn, Args...>::value_type> {
        static_assert(
            !std::is_reference_v<typename coro_detail::strand_invoke_meta<Fn, Args...>::raw_type>,
            "strand::run callable cannot return a reference; return by value");
        MTHREAD_REQUIRE(state_ != nullptr);
        using R = typename coro_detail::strand_invoke_meta<Fn, Args...>::value_type;
        auto [tsk, comp] = make_task_pair<R>();

        auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
        auto bound_args = std::make_tuple(std::forward<Args>(args)...);
        constexpr bool takes_stop = coro_detail::strand_invoke_meta<Fn, Args...>::takes_stop;

        if constexpr (takes_stop) {
            auto closure = [f = std::move(bound_fn),
                            a = std::move(bound_args)](stop_token tok) mutable {
                return std::apply(
                    [&](auto&... xs) { return std::invoke(std::move(f), tok, std::move(xs)...); },
                    a);
            };
            auto* node = new (std::nothrow) coro_detail::strand_run_node<R, decltype(closure)>{
                std::move(closure), std::move(comp)};
            if (node == nullptr) {
                return task<R>::failed(errc::resource_exhausted);
            }
            state_->enqueue(node, true);
        } else {
            auto closure = [f = std::move(bound_fn), a = std::move(bound_args)]() mutable {
                return std::apply(
                    [&](auto&... xs) { return std::invoke(std::move(f), std::move(xs)...); }, a);
            };
            auto* node = new (std::nothrow) coro_detail::strand_run_node<R, decltype(closure)>{
                std::move(closure), std::move(comp)};
            if (node == nullptr) {
                return task<R>::failed(errc::resource_exhausted);
            }
            state_->enqueue(node, true);
        }
        return std::move(tsk);
    }

    // Internal helper used by transfer(task, strand) and manager::strand().
    [[nodiscard]] inline coro_scheduler scheduler() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->sched;
    }

private:
    friend inline const std::shared_ptr<coro_detail::strand_state>&
    strand_state_of(const strand& s) noexcept {
        return s.state_;
    }

    std::shared_ptr<coro_detail::strand_state> state_;
};

} // namespace mthread
