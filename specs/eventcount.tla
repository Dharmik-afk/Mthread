----------------------------- MODULE eventcount -----------------------------
EXTENDS Integers

\* Faithful abstract model of src/mthread/exec/detail_eventcount.hpp
\* verifying that the seq_cst prepare_wait / notify handshake never loses a wakeup.

VARIABLES
    workReady,    \* boolean predicate produced by producer
    waiters,      \* number of waiters between prepare_wait and cancel/finish
    epoch,        \* monotonically increasing notification epoch
    wState,       \* "idle" | "prepared" | "sleeping" | "done"
    seenEpoch     \* epoch captured during prepare_wait

vars == <<workReady, waiters, epoch, wState, seenEpoch>>

TypeOK ==
    /\ workReady \in BOOLEAN
    /\ waiters \in 0..1
    /\ epoch \in Nat
    /\ wState \in {"idle", "prepared", "sleeping", "done"}
    /\ seenEpoch \in Nat

Init ==
    /\ workReady = FALSE
    /\ waiters = 0
    /\ epoch = 0
    /\ wState = "idle"
    /\ seenEpoch = 0

PrepareWait ==
    /\ wState = "idle"
    /\ waiters' = waiters + 1
    /\ seenEpoch' = epoch
    /\ wState' = "prepared"
    /\ UNCHANGED <<workReady, epoch>>

CheckAndAbortOrSleep ==
    /\ wState = "prepared"
    /\ IF workReady
       THEN /\ waiters' = waiters - 1
            /\ wState' = "done"
       ELSE /\ wState' = "sleeping"
            /\ UNCHANGED waiters
    /\ UNCHANGED <<workReady, epoch, seenEpoch>>

WakeFromSleep ==
    /\ wState = "sleeping"
    /\ epoch /= seenEpoch
    /\ waiters' = waiters - 1
    /\ wState' = "done"
    /\ UNCHANGED <<workReady, epoch, seenEpoch>>

ProducerPublishAndNotify ==
    /\ workReady = FALSE
    /\ workReady' = TRUE
    /\ IF waiters > 0
       THEN epoch' = epoch + 1
       ELSE UNCHANGED epoch
    /\ UNCHANGED <<waiters, wState, seenEpoch>>

Next ==
    \/ PrepareWait
    \/ CheckAndAbortOrSleep
    \/ WakeFromSleep
    \/ ProducerPublishAndNotify

\* No permanent lost wakeup: if work was published while waiter is sleeping,
\* epoch has already advanced beyond seenEpoch so WakeFromSleep is enabled.
NoLostWakeup ==
    (wState = "sleeping" /\ workReady) => (epoch /= seenEpoch)

Spec == Init /\ [][Next]_vars

=============================================================================
