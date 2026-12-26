--------------------------- MODULE chase_lev_deque ---------------------------
EXTENDS Integers, Sequences, FiniteSets

\* Faithful abstract model of src/mthread/exec/detail_chase_lev.hpp
\* (Le et al., PPoPP 2013) with owner Push/Pop and Thief Steal.

CONSTANTS MaxItems, MaxThieves

VARIABLES
    top,          \* monotonic head index (thieves increment via CAS)
    bottom,       \* owner tail index
    buf,          \* mapping from index -> task id (0 = empty)
    nextId,       \* next task id to push
    taken,        \* set of task ids returned by Pop or Steal
    takenCount    \* map task id -> number of times returned

vars == <<top, bottom, buf, nextId, taken, takenCount>>

TypeOK ==
    /\ top \in 0..MaxItems
    /\ bottom \in -1..MaxItems
    /\ nextId \in 1..(MaxItems + 1)
    /\ taken \subseteq 1..MaxItems
    /\ DOMAIN takenCount = 1..MaxItems

Init ==
    /\ top = 0
    /\ bottom = 0
    /\ buf = [i \in 0..(MaxItems - 1) |-> 0]
    /\ nextId = 1
    /\ taken = {}
    /\ takenCount = [i \in 1..MaxItems |-> 0]

OwnerPush ==
    /\ nextId <= MaxItems
    /\ bottom >= 0
    /\ bottom < MaxItems
    /\ buf' = [buf EXCEPT ![bottom] = nextId]
    /\ bottom' = bottom + 1
    /\ nextId' = nextId + 1
    /\ UNCHANGED <<top, taken, takenCount>>

\* Abstract atomic linearization of owner Pop with seq_cst fence between
\* bottom decrement and top load.
OwnerPop ==
    /\ bottom > top
    /\ LET b == bottom - 1
           item == buf[b]
       IN IF top = b
          THEN /\ top' = top + 1
               /\ bottom' = b + 1
               /\ taken' = taken \cup {item}
               /\ takenCount' = [takenCount EXCEPT ![item] = @ + 1]
          ELSE /\ bottom' = b
               /\ UNCHANGED <<top>>
               /\ taken' = taken \cup {item}
               /\ takenCount' = [takenCount EXCEPT ![item] = @ + 1]
    /\ UNCHANGED <<buf, nextId>>

\* Abstract atomic linearization of Thief Steal CAS(top, top + 1).
ThiefSteal ==
    /\ top < bottom
    /\ LET item == buf[top]
       IN /\ top' = top + 1
          /\ taken' = taken \cup {item}
          /\ takenCount' = [takenCount EXCEPT ![item] = @ + 1]
    /\ UNCHANGED <<bottom, buf, nextId>>

Next ==
    \/ OwnerPush
    \/ OwnerPop
    \/ ThiefSteal

NoDoubleExecute ==
    \A id \in 1..MaxItems : takenCount[id] <= 1

NoLostTask ==
    \A id \in 1..(nextId - 1) :
        id \in taken \/ (\E idx \in top..(bottom - 1) : buf[idx] = id)

QueueOrderValid ==
    top <= bottom

Spec == Init /\ [][Next]_vars

=============================================================================
