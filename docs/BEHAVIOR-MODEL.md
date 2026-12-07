# Design: individual and group behaviour model (draft, 2026-12-07)

Status: **proposal for review**. Nothing here is implemented. The current social model stays available
behind a setting (`SimParams::UseBehaviorModel`, off by default until balanced) so earlier results remain
reproducible.

## 1. Why

**Cost.** `RunSocialUpdate` runs every 10 sim-minutes and makes about ten full passes over every person on one
thread. The passes are places, group forming, allegiance, three membership rebuilds, sharing, betrayal and leader
choice, and two of them use large hash maps. At 1 M people a social step costs ~6 s, which averages to ~0.6 s per
60 s step. Almost nobody's social state changes between passes.

**Depth.** People have only age, sex, `Loyalty`, `HealthHP` and `EnergyCapacity`.
- Leaders are a label recomputed from scratch.
- There are no orders, challenges or rivalries.
- Experience doesn't change anyone.

**Goal.** Give each person a body, a personality and memories that change their behaviour. Give groups
leaders who task members and can be replaced. Pay only for people to whom something happened.

## 2. The individual

### 2.1 Physical profile (fixed at spawn, except as noted)
| Field | Source / range | Used for |
|---|---|---|
| Age, Sex | census block (as now) | everything below |
| HeightCm, WeightKg | normal by age and sex (CDC NHANES-like tables) | strength, carry, speed |
| Fitness 0..1 | by age, with spread; falls slowly with hunger and injury | speed, energy capacity, endurance |
| Strength 0..1 | from sex, age, weight and fitness | melee, theft, carrying, intimidation |
| Health 0..100 (`HealthHP`) | changes: injury, starvation, recovery | everything |
| Injuries | bitmask: leg (slow), arm (weak), torso | movement, fighting |
| Skills 0..1 | firearms, medical, mechanical, survival; rare and age-weighted | orders, leadership, outcomes |

`EnergyCapacity` (today) becomes derived from fitness, age and health.

### 2.2 Psychological profile
**Traits** are fixed. They are drawn at spawn, are correlated, and have a 0..1 mean of 0.5:
- Aggression
- Empathy
- Dominance (wants to lead)
- Conscientiousness (follows rules and orders)
- RiskTolerance
- Neuroticism (fear response)

`Loyalty` (today) becomes a function of conscientiousness and empathy.

**States** change with events and relax toward a baseline set by the traits:
- **Fear:** spikes with zombie sightings and attacks, decays in hours.
- **Stress:** builds from lack of sleep, hunger and losses; decays in days.
- **Morale:** helped by group success, food, a trusted leader; hurt by deaths and defeats.
- **GeneralTrust:** baseline trust in strangers. Drops when betrayed, rises with fair sharing.
- **Need pressure:** derived each time it's read from food, water and medical needs. Never stored.

**Relationships.** Each person has a small fixed array of 8 slots: {other person, trust −1..1, respect 0..1,
last contact day}. They are filled by notable interactions (saved me, stole from me, led me, family). Without
a slot, a person is judged by `GeneralTrust` and their group affiliation. A new memory replaces the weakest slot.

### 2.3 Experiences
Events (§4) update the states and the relationship slots. Examples:

| Event | Effect |
|---|---|
| Betrayed by X | trust(X) → −0.8; GeneralTrust −0.2 (−0.3 if violent); Fear +; stays until a later event repairs it |
| Family member died | Stress +0.3, Morale −0.3; Aggression toward the cause (temporary) |
| Rescued by X | trust(X) +0.5, respect(X) +0.3 |
| Went hungry a day | Stress +, and need pressure feeds the theft/violence decision |
| Order succeeded | respect(leader) +, Morale + |
| Ordered into danger, someone died | respect(leader) −, trust(leader) − |

## 3. Groups and leadership

### 3.1 Membership
**Joining.**
- A group forms around a person, its founder and first leader, rather than around a place.
- Unrelated people who stay within 100 m of a leader for 4 h become members.
- So do people who are invited, an event that needs mutual trust above a threshold.
- Families join and leave together, unless an adult member's trust in the leader is below the others'.

**Allegiance** to a group:
- **Rises** with time spent near the leader or the core (members within 100 m of the leader).
- **Falls** with distance. The decay half-life is longer for tenure and high conscientiousness.

Allegiance is worked out lazily from a stored (value, day, band) when an event or a query needs it. There is
no timer per person: within one proximity band the change is a closed-form exponential.

Up to `MAX_GROUPS_PER_HUMAN` (4) memberships are kept, as today.

### 3.2 Leader choice and replacement
**Leadership score**, for adults:
- dominance;
- strength;
- skills relevant to the group's current needs;
- being armed;
- average respect from members;
- average trust from members;
- minus fear and injury.

**Replacement happens only on these events. The leader is never re-chosen on a timer.**
- **Leader dies, is infected or disappears:** the member with the highest score takes over. Morale falls with
  the old leader's respect.
- **Challenge:** posted when a member's score has exceeded the leader's by a margin for a day, or when morale is
  low and a dominant member disagrees with an order. It resolves as:
  - a contest (respect vote, weighted by allegiance), or
  - a fight (strength, weapons, aggression; may injure or kill).

  The loser may leave with followers, which splits the group.
- **Lost a fight between groups over resources:** the leader's respect drops sharply, and that may trigger a
  challenge.

### 3.3 Orders
The leader reviews the group when an event asks for it: low supplies, nightfall, a threat seen, a member
returning, or a new member joining. The leader then issues orders from a small set:
- `SCAVENGE(target, items)`
- `FETCH_WATER(source)`
- `GUARD(shelter)`
- `SCOUT(area)`
- `ESCORT(member)`
- `RAID(group/shelter)`
- `MOVE_GROUP(shelter)`
- `STAY`

Who gets which order is decided by fitness, skills and arms, and how much the leader trusts them.

**Accept or refuse.** A member weighs utility:
```
U(obey)   = expected gain (share of loot, safety, standing)  − risk × (1 − RiskTolerance) − effort (fitness, energy)
U(refuse) = − (punishment chance × severity) − respect loss + avoided risk
obey  if U(obey) − U(refuse) + Conscientiousness × w_c + trust(leader) × w_t > threshold
```
The member then obeys, delays ("later", which can be re-asked) or refuses, and the result posts an event
(§4). Failed or refused orders change respect both ways. Members who refuse repeatedly may be punished:
- rations withheld;
- expelled;
- if the leader is aggressive and armed, violence.

### 3.4 Conflict over resources
**Theft and violence between individuals.** The question is whether a person in need takes, and how. It is
asked only when a `NEED_CRITICAL` event fires and a possible target is nearby:
- **Begs or trades** if empathy is high.
- **Steals** if the chance of not being caught is high.
- **Robs with force** if aggression and strength or arms exceed the target's.

Each option is costed against risk, trust in the target, and Conscientiousness. The result posts events to
both people and to witnesses.

**Between groups.** A raid order or an encounter of two groups at the same resource starts an inter-group
contest. Its outcome depends on numbers, arms, ammunition, fitness and leadership. It resolves into one of:
- resources change hands;
- injuries and deaths;
- the losing group's morale and leader respect fall;
- possibly a merger: the losers join the winners if their trust in their own leader is low.

## 4. Events instead of passes

### 4.1 Event queue
```cpp
struct BehaviorEvent { int Kind; int Subject; int Other; int GroupID; float Value; double Time; };
```
- Each worker slice appends to its own vector during the movement phase. There is no lock, and this keeps the
  "slices only write their own entity" rule.
- After the movement and combat phases, the vectors are merged and sorted by subject. Each subject with events
  is then evaluated once, in parallel by subject.
- Cross-entity effects are applied at merge time, single-threaded or bucketed by target. Examples: theft moves
  items, a challenge changes the leader, an order is assigned.
- Effects on other people go back into the queue for the **next** step, so the order of evaluation can't
  change results.

### 4.2 Triggers (cheap checks each tick, or posted by other code)
| Kind | Raised by |
|---|---|
| `LEADER_BAND` | distance to own group's leader crosses 25 / 100 / 500 m (band stored as 1 byte) |
| `NEED_LOW`, `NEED_CRITICAL` | food/water/health crosses a threshold (hysteresis) |
| `THREAT_SEEN`, `ATTACKED`, `INJURED` | detection and combat code |
| `FAMILY_DIED`, `FAMILY_INFECTED`, `MEMBER_DIED`, `LEADER_DIED` | death and infection code, posted to the relatives' and members' lists |
| `ORDER_GIVEN`, `ORDER_DONE`, `ORDER_FAILED`, `ORDER_REFUSED` | leader logic and order execution |
| `THEFT`, `BETRAYAL`, `ROBBED`, `RESCUED` | conflict code, to the victim, the actor and witnesses within sight |
| `CHALLENGE`, `GROUP_CONTEST` | leadership and raid logic |
| `NIGHTFALL`, `DAWN` | clock: one event per **group** (to its leader), not per person |
| `CO_LOCATED` | a person has been near a leader for the join time (timestamp kept when the band is entered) |

Proximity to a leader needs the leader's position. Reading it is safe (shared read), and only a band change
costs anything.

### 4.3 What stays periodic
- Night shelter assignment, at dusk, per group: done by the leader on `NIGHTFALL`.
- Social stats for the CSV, every 10 min: a single cheap pass of counters, or counters kept by the events.

### 4.4 Expected cost
- **Per step:**
  - one band comparison and two threshold comparisons per person;
  - queue merge and sort over events only.
- **Busy step** (a battle, nightfall): a few thousand subjects.
- **Quiet step:** a few hundred.
- **Social passes:** none.

Target: **< 50 ms per step at 1 M people**, against ~600 ms average and a 6 s spike today. To be measured in
zsim (`social_ms` column) at 100k, 300k and 1M.

## 5. Memory per person (added)
| Part | Bytes |
|---|---|
| Physical (height, weight, fitness, strength, injuries, 4 skills as bytes) | ~16 |
| Traits (6 × byte) + states (5 × float) | ~26 |
| Relationships 8 × {int id, int8 trust, int8 respect, uint16 day} | 64 |
| Membership extras (band, band-entered time, last-evaluated day) | ~16 per membership, 64 |
| Current order (kind, target, issued day) | 16 |
| **Total** | **~190 B** (~0.2 GB at 1 M), against ~5 KB per person today |

## 6. Settings, saves, outputs
- **Settings:**
  - `SimParams::UseBehaviorModel` (zsim `--behavior`).
  - `--legacy` turns it off.
  - All weights and thresholds are named constants in `SimConstants.h`, in a new `// --- BEHAVIOUR MODEL ---` section.
- **Save format** `ZOMBIESIM_V8`:
  - an appended section with the profiles, relationships, memberships, orders and the pending event queue;
  - V7 saves load with profiles generated at load time from a fixed seed per person.
- **zsim CSV:** new columns `orders`, `orders_refused`, `challenges`, `leader_changes`, `group_contests`,
  `robberies`, `events`, `behavior_ms`.
- **UI:** the person panel shows the body, traits, states and top relationships. The group panel shows the
  leader, members, current orders, and respect and trust averages.

## 7. Reproducibility
Each person's traits come from a per-person RNG seeded by (run seed, person index). That fixes the
"time-seeded RNG" item in ISSUES.md for this model, and lets balance runs be repeated.

## 8. Plan
1. **Profiles:** physical and psychological profiles at spawn; derive `EnergyCapacity` and `Loyalty`. No behaviour
   change yet. Check memory at 1M.
2. **Event queue and triggers:** queue, per-slice buffers, merge. Port the existing social logic to events
   (proximity bands replace the allegiance passes, deaths post events). Check that the social stats match the old
   model within run-to-run noise, and that `social_ms` drops.
3. **Leaders:**
   - leadership score, challenges, and succession on death;
   - group membership around the leader rather than the place.
4. **Orders:** orders and the obey/refuse decision; scavenging, water and guard orders drive existing goals.
5. **Conflict:** theft and robbery decisions, raids between groups, and the experiences these leave.
6. **Finish:**
   - saves (V8), UI panels, CSV columns;
   - balance runs (two or more per variant, 100k and 1M);
   - documentation.

## 9. Decisions (answered 2026-12-07)
- **Body norms:** US norms by age and sex (NHANES-like distributions with random spread).
- **Children:** any age may receive orders, chosen by capability (fitness, skills). Leaders with low empathy may
  give risky tasks to young children; the child's own decision still weighs risk and trust.
- **Leader violence:** driven by traits and rare. Only aggressive, armed, low-empathy leaders under pressure use
  force. Most punishment is withheld rations or expulsion, about the same scale as today's 10% betrayal violence share.
- **Groups and loners:**
  - Groups may merge peacefully when they share a shelter or area and their leaders trust each other. The
    higher-scoring leader leads.
  - Loners use the same decisions (theft, cooperation, risk) without the leader and order terms.
  - A dominant loner can found a group by attracting followers.
