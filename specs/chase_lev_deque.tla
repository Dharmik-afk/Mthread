--------------------------- MODULE chase_lev_deque ---------------------------
EXTENDS Integers, Sequences, FiniteSets

\* Split-step model of src/mthread/exec/detail_chase_lev.hpp
\* (Le et al., PPoPP 2013) with explicit Owner Pop phases
\* (DecBottom -> ReadTop -> CAS/Restore) and per-thief Steal phases
\* (ReadTop -> ReadBottom -> CAS).

CONSTANTS MaxItems, MaxThieves

Thieves == 1..MaxThieves

VARIABLES
    top,          \* monotonic head index (thieves and last-element pop CAS)
    bottom,       \* owner tail index
    buf,          \* mapping from index -> task id (0 = empty)
    nextId,       \* next task id to push
    taken,        \* set of task ids returned by Pop or Steal
    takenCount,   \* map task id -> number of times returned
    popState,     \* "idle" | "dec" | "cas"
    popB,         \* owner's local b = bottom - 1
    popT,         \* owner's observed t
    popItem,      \* owner's tentatively loaded item
    thiefState,   \* [Thieves -> {"idle", "read_b", "cas"}]
    thiefT,       \* [Thieves -> Nat]
    thiefItem     \* [Thieves -> 0..MaxItems]

vars == <<top, bottom, buf, nextId, taken, takenCount,
          popState, popB, popT, popItem,
          thiefState, thiefT, thiefItem>>

TypeOK ==
    /\ top \in 0..MaxItems
    /\ bottom \in -1..MaxItems
    /\ nextId \in 1..(MaxItems + 1)
    /\ taken \subseteq 1..MaxItems
    /\ DOMAIN takenCount = 1..MaxItems
    /\ popState \in {"idle", "dec", "cas"}
    /\ popB \in -1..MaxItems
    /\ popT \in 0..MaxItems
    /\ popItem \in 0..MaxItems
    /\ DOMAIN thiefState = Thieves
    /\ \A th \in Thieves : thiefState[th] \in {"idle", "read_b", "cas"}

Init ==
    /\ top = 0
    /\ bottom = 0
    /\ buf = [i \in 0..(MaxItems - 1) |-> 0]
    /\ nextId = 1
    /\ taken = {}
    /\ takenCount = [i \in 1..MaxItems |-> 0]
    /\ popState = "idle"
    /\ popB = 0
    /\ popT = 0
    /\ popItem = 0
    /\ thiefState = [th \in Thieves |-> "idle"]
    /\ thiefT = [th \in Thieves |-> 0]
    /\ thiefItem = [th \in Thieves |-> 0]

OwnerPush ==
    /\ popState = "idle"
    /\ nextId <= MaxItems
    /\ bottom >= 0
    /\ bottom < MaxItems
    /\ buf' = [buf EXCEPT ![bottom] = nextId]
    /\ bottom' = bottom + 1
    /\ nextId' = nextId + 1
    /\ UNCHANGED <<top, taken, takenCount, popState, popB, popT, popItem,
                   thiefState, thiefT, thiefItem>>

OwnerPopDecBottom ==
    /\ popState = "idle"
    /\ LET b == bottom - 1
       IN /\ popB' = b
          /\ bottom' = b
          /\ popState' = "dec"
    /\ UNCHANGED <<top, buf, nextId, taken, takenCount, popT, popItem,
                   thiefState, thiefT, thiefItem>>

\* Represents seq_cst fence completed between bottom' store and top load.
OwnerPopReadTop ==
    /\ popState = "dec"
    /\ IF top <= popB
       THEN /\ popT' = top
            /\ popItem' = buf[popB]
            /\ IF top = popB
               THEN /\ popState' = "cas"
                    /\ UNCHANGED <<bottom, taken, takenCount>>
               ELSE /\ bottom' = bottom
                    /\ taken' = taken \cup {buf[popB]}
                    /\ takenCount' = [takenCount EXCEPT ![buf[popB]] = @ + 1]
                    /\ popState' = "idle"
       ELSE /\ bottom' = popB + 1
            /\ popState' = "idle"
            /\ UNCHANGED <<popT, popItem, taken, takenCount>>
    /\ UNCHANGED <<top, buf, nextId, thiefState, thiefT, thiefItem>>

OwnerPopCAS ==
    /\ popState = "cas"
    /\ IF top = popT
       THEN /\ top' = popT + 1
            /\ taken' = taken \cup {popItem}
            /\ takenCount' = [takenCount EXCEPT ![popItem] = @ + 1]
       ELSE UNCHANGED <<top, taken, takenCount>>
    /\ bottom' = popB + 1
    /\ popState' = "idle"
    /\ UNCHANGED <<buf, nextId, popB, popT, popItem, thiefState, thiefT, thiefItem>>

ThiefReadTop(th) ==
    /\ thiefState[th] = "idle"
    /\ thiefT' = [thiefT EXCEPT ![th] = top]
    /\ thiefState' = [thiefState EXCEPT ![th] = "read_b"]
    /\ UNCHANGED <<top, bottom, buf, nextId, taken, takenCount,
                   popState, popB, popT, popItem, thiefItem>>

ThiefReadBottom(th) ==
    /\ thiefState[th] = "read_b"
    /\ IF thiefT[th] < bottom
       THEN /\ thiefItem' = [thiefItem EXCEPT ![th] = buf[thiefT[th]]]
            /\ thiefState' = [thiefState EXCEPT ![th] = "cas"]
       ELSE /\ thiefState' = [thiefState EXCEPT ![th] = "idle"]
            /\ UNCHANGED thiefItem
    /\ UNCHANGED <<top, bottom, buf, nextId, taken, takenCount,
                   popState, popB, popT, popItem, thiefT>>

ThiefCAS(th) ==
    /\ thiefState[th] = "cas"
    /\ IF top = thiefT[th]
       THEN /\ top' = thiefT[th] + 1
            /\ taken' = taken \cup {thiefItem[th]}
            /\ takenCount' = [takenCount EXCEPT ![thiefItem[th]] = @ + 1]
       ELSE UNCHANGED <<top, taken, takenCount>>
    /\ thiefState' = [thiefState EXCEPT ![th] = "idle"]
    /\ UNCHANGED <<bottom, buf, nextId, popState, popB, popT, popItem,
                   thiefT, thiefItem>>

Next ==
    \/ OwnerPush
    \/ OwnerPopDecBottom
    \/ OwnerPopReadTop
    \/ OwnerPopCAS
    \/ \E th \in Thieves :
        \/ ThiefReadTop(th)
        \/ ThiefReadBottom(th)
        \/ ThiefCAS(th)

NoDoubleExecute ==
    \A id \in 1..MaxItems : takenCount[id] <= 1

NoLostTask ==
    (popState = "idle") =>
        \A id \in 1..(nextId - 1) :
            id \in taken \/ (\E idx \in top..(bottom - 1) : buf[idx] = id)

QueueOrderValid ==
    (popState = "idle") => (top <= bottom)

Spec == Init /\ [][Next]_vars

=============================================================================
