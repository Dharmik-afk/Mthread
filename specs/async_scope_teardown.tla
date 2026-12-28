------------------------ MODULE async_scope_teardown ------------------------
EXTENDS Naturals, FiniteSets

CONSTANTS MaxScopes, MaxTasks

Scopes == 1..MaxScopes
Tasks == 1..MaxTasks

VARIABLES
    mgrPhase,         \* "open" | "closing" | "stopping" | "stopped"
    poolPhase,        \* "open" | "closing" | "closed"
    scopesAccepting,  \* BOOLEAN (single-mutex guard over scope registry)
    closeStop,        \* BOOLEAN
    rootStop,         \* BOOLEAN
    deferredStop,     \* BOOLEAN (worker-initiated stop deferred while coroutines live)
    scopeState,       \* [Scopes -> {"unused", "open", "closing", "cancelling", "joined", "destroyed"}]
    coroState,        \* [Tasks -> {"unused", "running", "suspended", "cancelling", "done", "destroyed"}]
    coroScope,        \* [Tasks -> 0..MaxScopes] (0 = direct manager::run(co_task))
    activeCount,      \* [Scopes -> 0..MaxTasks]
    coroRuns          \* 0..MaxTasks

vars == <<mgrPhase, poolPhase, scopesAccepting, closeStop, rootStop, deferredStop,
          scopeState, coroState, coroScope, activeCount, coroRuns>>

LiveCoroStates == {"running", "suspended", "cancelling"}

AnyLiveCoro == \E c \in Tasks : coroState[c] \in LiveCoroStates

ScopeActive(s) == Cardinality({c \in Tasks : coroScope[c] = s /\ coroState[c] \in LiveCoroStates \cup {"done"}})

DirectCoroActive == Cardinality({c \in Tasks : coroScope[c] = 0 /\ coroState[c] \in LiveCoroStates \cup {"done"}})

Init ==
    /\ mgrPhase = "open"
    /\ poolPhase = "open"
    /\ scopesAccepting = TRUE
    /\ closeStop = FALSE
    /\ rootStop = FALSE
    /\ deferredStop = FALSE
    /\ scopeState = [s \in Scopes |-> "unused"]
    /\ coroState = [c \in Tasks |-> "unused"]
    /\ coroScope = [c \in Tasks |-> 0]
    /\ activeCount = [s \in Scopes |-> 0]
    /\ coroRuns = 0

\* Atomic single-mutex check-and-register for manager::async_scope().
ManagerAsyncScope(s) ==
    /\ scopeState[s] = "unused"
    /\ IF scopesAccepting
       THEN scopeState' = [scopeState EXCEPT ![s] = "open"]
       ELSE scopeState' = [scopeState EXCEPT ![s] = "closing"]
    /\ UNCHANGED <<mgrPhase, poolPhase, scopesAccepting, closeStop, rootStop, deferredStop,
                   coroState, coroScope, activeCount, coroRuns>>

\* Direct manager::run(co_task<T>) submission.
ManagerRunCoro(c) ==
    /\ mgrPhase = "open"
    /\ poolPhase = "open"
    /\ coroState[c] = "unused"
    /\ coroState' = [coroState EXCEPT ![c] = "running"]
    /\ coroScope' = [coroScope EXCEPT ![c] = 0]
    /\ coroRuns' = coroRuns + 1
    /\ UNCHANGED <<mgrPhase, poolPhase, scopesAccepting, closeStop, rootStop, deferredStop,
                   scopeState, activeCount>>

\* Spawn a coroutine into an open scope.
SpawnCoro(s, c) ==
    /\ scopeState[s] = "open"
    /\ poolPhase = "open"
    /\ coroState[c] = "unused"
    /\ coroState' = [coroState EXCEPT ![c] = "running"]
    /\ coroScope' = [coroScope EXCEPT ![c] = s]
    /\ activeCount' = [activeCount EXCEPT ![s] = @ + 1]
    /\ UNCHANGED <<mgrPhase, poolPhase, scopesAccepting, closeStop, rootStop, deferredStop,
                   scopeState, coroRuns>>

SuspendCoro(c) ==
    /\ coroState[c] = "running"
    /\ coroState' = [coroState EXCEPT ![c] = "suspended"]
    /\ UNCHANGED <<mgrPhase, poolPhase, scopesAccepting, closeStop, rootStop, deferredStop,
                   scopeState, coroScope, activeCount, coroRuns>>

ResumeCoro(c) ==
    /\ coroState[c] = "suspended"
    /\ poolPhase # "closed"
    /\ LET s == coroScope[c]
           cancelled == rootStop \/ (s # 0 /\ scopeState[s] = "cancelling")
       IN coroState' = [coroState EXCEPT ![c] = IF cancelled THEN "cancelling" ELSE "running"]
    /\ UNCHANGED <<mgrPhase, poolPhase, scopesAccepting, closeStop, rootStop, deferredStop,
                   scopeState, coroScope, activeCount, coroRuns>>

ObserveCancel(c) ==
    /\ coroState[c] = "suspended"
    /\ poolPhase # "closed"
    /\ LET s == coroScope[c]
       IN rootStop \/ (s # 0 /\ scopeState[s] = "cancelling")
    /\ coroState' = [coroState EXCEPT ![c] = "cancelling"]
    /\ UNCHANGED <<mgrPhase, poolPhase, scopesAccepting, closeStop, rootStop, deferredStop,
                   scopeState, coroScope, activeCount, coroRuns>>

CompleteCoro(c) ==
    /\ coroState[c] \in {"running", "cancelling"}
    /\ coroState' = [coroState EXCEPT ![c] = "done"]
    /\ UNCHANGED <<mgrPhase, poolPhase, scopesAccepting, closeStop, rootStop, deferredStop,
                   scopeState, coroScope, activeCount, coroRuns>>

\* Destroy coroutine frame FIRST, then decrement activeCount / coroRuns (mirrors final_suspend).
DestroyCoroFrame(c) ==
    /\ coroState[c] = "done"
    /\ coroState' = [coroState EXCEPT ![c] = "destroyed"]
    /\ IF coroScope[c] = 0
       THEN /\ coroRuns' = coroRuns - 1
            /\ UNCHANGED activeCount
       ELSE /\ activeCount' = [activeCount EXCEPT ![coroScope[c]] = @ - 1]
            /\ UNCHANGED coroRuns
    /\ UNCHANGED <<mgrPhase, poolPhase, scopesAccepting, closeStop, rootStop, deferredStop,
                   scopeState, coroScope>>

ManagerCloseBegin ==
    /\ mgrPhase = "open"
    /\ mgrPhase' = "closing"
    /\ scopesAccepting' = FALSE
    /\ closeStop' = TRUE
    /\ scopeState' = [s \in Scopes |->
                        IF scopeState[s] = "open" THEN "closing" ELSE scopeState[s]]
    /\ UNCHANGED <<poolPhase, rootStop, deferredStop, coroState, coroScope, activeCount, coroRuns>>

ManagerCloseDrainScope(s) ==
    /\ mgrPhase = "closing"
    /\ scopeState[s] = "closing"
    /\ activeCount[s] = 0
    /\ scopeState' = [scopeState EXCEPT ![s] = "joined"]
    /\ UNCHANGED <<mgrPhase, poolPhase, scopesAccepting, closeStop, rootStop, deferredStop,
                   coroState, coroScope, activeCount, coroRuns>>

ManagerStopBegin ==
    /\ mgrPhase \in {"open", "closing", "stopping"}
    /\ mgrPhase' = "stopping"
    /\ scopesAccepting' = FALSE
    /\ closeStop' = TRUE
    /\ rootStop' = TRUE
    /\ deferredStop' = FALSE
    /\ scopeState' = [s \in Scopes |->
                        IF scopeState[s] \in {"open", "closing"} THEN "cancelling" ELSE scopeState[s]]
    /\ UNCHANGED <<poolPhase, coroState, coroScope, activeCount, coroRuns>>

\* Worker-initiated stop defers pool stop when any coroutine work is live.
ManagerStopFromWorker ==
    /\ mgrPhase \in {"open", "closing"}
    /\ mgrPhase' = "stopping"
    /\ scopesAccepting' = FALSE
    /\ closeStop' = TRUE
    /\ rootStop' = TRUE
    /\ scopeState' = [s \in Scopes |->
                        IF scopeState[s] \in {"open", "closing"} THEN "cancelling" ELSE scopeState[s]]
    /\ IF AnyLiveCoro \/ coroRuns > 0 \/ (\E s \in Scopes : activeCount[s] > 0)
       THEN deferredStop' = TRUE
       ELSE deferredStop' = FALSE
    /\ UNCHANGED <<poolPhase, coroState, coroScope, activeCount, coroRuns>>

ManagerStopJoinScope(s) ==
    /\ mgrPhase = "stopping"
    /\ scopeState[s] = "cancelling"
    /\ activeCount[s] = 0
    /\ scopeState' = [scopeState EXCEPT ![s] = "joined"]
    /\ UNCHANGED <<mgrPhase, poolPhase, scopesAccepting, closeStop, rootStop, deferredStop,
                   coroState, coroScope, activeCount, coroRuns>>

\* Join-Before-Stop: pool may only close/stop once all scopes are drained/joined and coroRuns = 0.
PoolClose ==
    /\ mgrPhase = "closing"
    /\ poolPhase = "open"
    /\ coroRuns = 0
    /\ \A s \in Scopes : scopeState[s] \in {"unused", "joined", "destroyed"}
    /\ poolPhase' = "closed"
    /\ mgrPhase' = "stopped"
    /\ UNCHANGED <<scopesAccepting, closeStop, rootStop, deferredStop,
                   scopeState, coroState, coroScope, activeCount, coroRuns>>

PoolStop ==
    /\ mgrPhase = "stopping"
    /\ ~deferredStop
    /\ poolPhase # "closed"
    /\ coroRuns = 0
    /\ \A s \in Scopes : scopeState[s] \in {"unused", "joined", "destroyed"}
    /\ poolPhase' = "closed"
    /\ mgrPhase' = "stopped"
    /\ UNCHANGED <<scopesAccepting, closeStop, rootStop, deferredStop,
                   scopeState, coroState, coroScope, activeCount, coroRuns>>

ScopeDestroy(s) ==
    /\ scopeState[s] = "joined"
    /\ activeCount[s] = 0
    /\ scopeState' = [scopeState EXCEPT ![s] = "destroyed"]
    /\ UNCHANGED <<mgrPhase, poolPhase, scopesAccepting, closeStop, rootStop, deferredStop,
                   coroState, coroScope, activeCount, coroRuns>>

Next ==
    \/ \E s \in Scopes : ManagerAsyncScope(s)
    \/ \E c \in Tasks : ManagerRunCoro(c)
    \/ \E s \in Scopes, c \in Tasks : SpawnCoro(s, c)
    \/ \E c \in Tasks : SuspendCoro(c)
    \/ \E c \in Tasks : ResumeCoro(c)
    \/ \E c \in Tasks : ObserveCancel(c)
    \/ \E c \in Tasks : CompleteCoro(c)
    \/ \E c \in Tasks : DestroyCoroFrame(c)
    \/ ManagerCloseBegin
    \/ \E s \in Scopes : ManagerCloseDrainScope(s)
    \/ ManagerStopBegin
    \/ ManagerStopFromWorker
    \/ \E s \in Scopes : ManagerStopJoinScope(s)
    \/ PoolClose
    \/ PoolStop
    \/ \E s \in Scopes : ScopeDestroy(s)

Spec == Init /\ [][Next]_vars

TypeOK ==
    /\ mgrPhase \in {"open", "closing", "stopping", "stopped"}
    /\ poolPhase \in {"open", "closing", "closed"}
    /\ scopesAccepting \in BOOLEAN
    /\ closeStop \in BOOLEAN
    /\ rootStop \in BOOLEAN
    /\ deferredStop \in BOOLEAN
    /\ scopeState \in [Scopes -> {"unused", "open", "closing", "cancelling", "joined", "destroyed"}]
    /\ coroState \in [Tasks -> {"unused", "running", "suspended", "cancelling", "done", "destroyed"}]
    /\ coroScope \in [Tasks -> 0..MaxScopes]
    /\ activeCount \in [Scopes -> 0..MaxTasks]
    /\ coroRuns \in 0..MaxTasks

ActiveCountExact ==
    /\ coroRuns = DirectCoroActive
    /\ \A s \in Scopes : activeCount[s] = ScopeActive(s)

NoLeakedFrames ==
    /\ \A s \in Scopes :
         scopeState[s] \in {"joined", "destroyed"} =>
             \A c \in Tasks : coroScope[c] = s => coroState[c] = "destroyed"
    /\ mgrPhase = "stopped" =>
         \A c \in Tasks : coroState[c] \in {"unused", "destroyed"}

NoUseAfterDestroy ==
    poolPhase = "closed" =>
        \A c \in Tasks : coroState[c] \notin LiveCoroStates

CancelPropagates ==
    mgrPhase = "stopped" =>
        \A c \in Tasks : coroState[c] # "suspended"

=============================================================================
