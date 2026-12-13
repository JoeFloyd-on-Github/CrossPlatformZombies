# Late-stage outbreak scenario: decisions needed

Status (2026-12-12): A, E1 and the generator (B, C, D, F) are built with the recommended answers, as described in
`BEHAVIOR.md` A.14, with three changes found in testing (marked under B, C and F). G-J are still open.

## The request, in short
1. **Scavenging rule.** People scavenge only when well rested, or when below 2 days of a critical resource.
2. **A scenario generator.** It starts the simulation long after the outbreak began:
   - Most people have turned, and the zombies are mostly from the first wave, worn down by decay.
   - The survivors are in groups. They are skilled at avoiding zombies and use silent weapons.
   - Supplies are concentrated in caches that groups guard, and groups may attack each other for them.
   - Most buildings are destroyed. Groups of more than 10 build and maintain barriers around the areas they hold.
   - Silent weapons are a priority to find and control. Guns are used mainly against other people.
   - The run should show that group dynamics and loyalty dominate, and that the zombie problem becomes one of
     physical barriers.

## What exists today (and what doesn't)

| Exists | Missing |
|---|---|
| Groups: allegiance, tenure, leaders, escorts, night shelters (max 40 members) | Territory: an area a group holds |
| Theft, desertion and violent betrayal *within* groups | Conflict *between* groups (raids) |
| Barricaded businesses; fortified shelters (up to 3× HP) | Barriers: walls or fences across open ground, with gates |
| Siege damage, destroyed buildings | A start with most buildings already destroyed; rubble |
| Zombie decay (slows to 25%, collapses at 100%, about 60 days at 20 °C) | Decay that weakens sight, bites and siege damage |
| Combat skill, fear of gunfire, bows, arrows, hand weapons, crafting | A zombie-avoidance skill; a starting kit for late survivors |
| Building stores; what a person carries (5 days max) | Group stockpiles (caches); `BEHAVIOR.md` B.4 proposes a household one |
| Start date and time; new world from a region pack | Starting a world partway through the outbreak |

---

## A. Scavenging rule (small; can be built first)

**Built 2026-12-12** with the recommended answers: A1 90%, A2 (b) with a top-up target of 4 days, A3 yes, A4 day
only. It is `UseScavengeTrigger` (`--no-scavenge-trigger`), described in `BEHAVIOR.md` A.3.

**A1. What does "well rested" mean?**
- Recommendation: energy of at least 90%. That is the point where resting people already get up
  (`REST_END_ENERGY`).
- Today's rule (from the last change) is 60% (`SCAVENGE_START_ENERGY`).

**A2. Does a well-rested person go out with plenty of food?** Today a trip starts only below 1 day of food (or
water, after the taps fail) and only when the home store is empty. With that trigger, "below 2 days" never
applies. Options:
- **(a)** Keep "below 1 day" as the trigger, and make "rested" the only extra condition.
- **(b) Recommended:**
  - **Critical:** below 2 days of food or water → go, rested or not (but not when exhausted, below 25%).
  - **Topping up:** at least 90% rested and below a target → go.
  - The target is a full load (5 days) until group stockpiles exist (E1). After that it is the base's supply target.
- **(c)** Critical only (below 2 days). Rest decides only *when*, not *whether*.

**A3. Does "remaining" include the home or group store?** Recommendation: yes. Count what they carry plus their
share of the base's store, so a well-stocked base keeps people in.

**A4. Night trips when critical?** Recommendation: day only in the normal scenario. Allow night trips in the
late-stage scenario, where everyone is short (D6).

---

## B. The scenario generator: how a late world is made

**Built 2026-12-12** with the recommendations. Changed: settling runs 6 hours, not a day (a late world always has
fighting somewhere, so its steps are slow, and zombies gather within about 3 hours); `--late-settle` sets it.

**B1. Simulate the months, or build the state directly?**
- **(a)** Run the normal simulation forward for months. This is far too slow, and today's model has no barriers
  or raids, so it wouldn't arrive at the requested state.
- **(b)** Build the state directly from parameters (population, zombies, decay, ruins, groups, caches, barriers).
- **(c) Recommended:** (b), then a short settling run (for example 1 sim day at 5-minute steps, not reported), so
  routes, sieges and shelters are in a natural state when the user starts.

**B2. The main input.** Recommendation:
- One number: **days since the outbreak began** (`--late DAYS`; for example 30, 90, 180, 365).
- It sets every default below, from simple curves.
- Each default can be overridden: survivor share, zombie count, destroyed share, supply level, group share.

**B3. The calendar.** Recommendation: the world's date is the start date plus the days. So the season is right,
which matters because decay depends on temperature (C3).

**B4. Where it appears.**
- Recommendation: zsim (`--late DAYS` plus overrides), and the app's New World dialog (a "Late stage" section).
- A late world saves and loads like any other. A new save version holds the new state.

**B5. Settings.**
- Recommendation: all late-stage behaviour (barriers, raids, caches, fieldcraft) sits behind `SimParams` flags.
  They are on by default, and `--legacy` turns them off as usual.
- The barrier, raid and cache behaviours also work in a normal run once groups grow. Agree?

---

## C. Zombies

**Built 2026-12-12.** Changed: the killed share is 0.85 x (1 - e^(-T/15)), not 10-20%. With 10-20% the 3 km pack
had about 10,000 zombies for 560 survivors at day 90, and compounds fell within the day (crowds of 20 at a house
outdo the repairs). The model's survivors kill about half of 1,500 zombies in 12 hours, so the high share is
consistent with it. Also: no zombie starts within 100 m of a compound or 40 m of a loner's home.

**C1. How many people are left after N days?** You described fast conversion at first, then a sharp fall in new
zombies as people grow scarce.
- Recommended curve: survivors = s∞ + (1 − s∞)·e^(−t/τ), with τ = 3 days and s∞ = **3%** of the starting
  population.
- What survivor share do you have in mind at 30, 90 and 365 days?

**C2. What happened to the rest?**
- Not all of the dead become active zombies: some are eaten, shot or burned. Recommendation: 70% turn.
- **When each zombie turned:** drawn from the same curve, so most turn in the first week. A small trickle turns
  recently (from survivor deaths). Those recent ones are fresh.
- **Zombies killed since:** by survivors over time. Recommendation: 10–20% of the zombies, rising with days.

**C3. Decay rate.** With today's constants, a zombie decays fully in about 60 days at 20 °C, faster in summer,
and almost not at all below 0 °C.
- That means a 90-day scenario starting in summer has almost no zombies left, while one in winter has nearly all
  of them.
- Options:
  - **(a)** Keep today's rates. Seasons then matter a lot.
  - **(b) Recommended:** slow decay so a zombie lasts about 6 months at average temperate conditions
    (1/180 per day at 20 °C). This would apply only in the late-stage scenario, behind a setting, so normal
    runs keep their results.
  - **(c)** Set the decay of the first-wave zombies directly from the days, ignoring the weather.
- Each zombie's decay comes from its turn day (C2): today's model, run over the weather from then until now.

**C4. What decay weakens.** Today decay only slows zombies (down to 25%) and makes them collapse at 100%.
- Recommendation: also scale these by (1 − decay):
  - **sight and hearing range**, so decayed zombies notice less;
  - **bite success**;
  - **siege and barrier damage**.
- Keep collapse at 100%. Is collapse still wanted? `current_work.md` notes it was the MFC session's own choice.

**C5. Where the zombies are at the start.** Recommendation:
- Spread like the old population (homes, workplaces) and along roads, with some wandering.
- Denser round human compounds, drawn by noise.
- A few already besieging barriers.
- Collapsed zombies are left out (not drawn as bodies).

---

## D. Survivors

**Built 2026-12-12** as recommended.

**D1. In groups or alone?** Recommendation:
- 85% in groups and 15% alone or in a single family.
- Group sizes are skewed: many small groups (4–10) and a few large ones (20–40).
- Families stay together inside groups.
- **Raise `MAX_GROUP_SIZE` (40)?** A large compound may hold more. Recommendation: allow 60 in the late-stage
  scenario.

**D2. Group state at the start.** Recommendation:
- Founded about the outbreak's start.
- Allegiance 0.5–0.9, with long tenure.
- Leaders elected as usual.
- The loyalty trait keeps its normal spread. Disloyal members are where betrayal comes from, which is the
  dynamic you want to see.

**D3. Who survived.** Recommendation:
- Ages skewed toward able adults (16–60). Fewer young children and elderly, who died more often.
- Some injured (reduced HP).

**D4. Skills.**
- **Combat skill** (exists): 0.3–0.8 for adults, higher with days survived.
- **Fear of gunfire** (exists, 0–1): 0.7–0.9, so silent weapons are the default against zombies.
- **New "fieldcraft" skill (0–1)** for avoiding zombies.
  - Recommendation: it shrinks the distance at which zombies notice the person (up to −50%), makes them quieter
    on the move, and improves their choice of hiding places. It grows slowly with time spent outside.
  - Is a new skill acceptable, or should avoidance come only from rules (routes, timing)?

**D5. What they carry and own.** Recommendation:
- Adults: a hand weapon (90%), a bow with 6–24 arrows (40%), and a gun with 0–15 rounds (25%).
- Children: nothing.
- Food and water carried: 0.5–2 days.
- Most supplies are in the group cache (E1), not on people.

**D6. Scavenging under pressure.** Recommendation:
- In the late stage, trips go out with zombies about. They are teams of 2–4 (the escort logic exists), led by
  the most skilled member.
- Teams choose routes that avoid known zombie clusters, and fight with silent weapons.
- When critical, trips go at night and farther (B.4's "desperate" rules).

---

## E. Caches and resources

**E1 built 2026-12-12** for food and water: one cache per group (a member's home), deposits, draws, rationing,
trips that end at the cache, and a 10-day stocking target. It is `UseGroupCaches` (`--no-group-caches`),
described in `BEHAVIOR.md` A.8. Not yet: weapons and ammunition in the cache, issued by role (with decision I).

**E1. Group stockpiles (caches).** These need the store proposed in `BEHAVIOR.md` B.4. Recommendation:
- Each group's base building holds a stockpile of food, water, ammunition, guns, bows, arrows and hand weapons.
- Scavengers bring loot home into it. Members draw from it as they need.
- The leader rations it when it is low.
- Silent weapons and ammunition are issued to guards and scavenging teams ("control").
- **Can a cache be spread over several buildings?** Recommendation: one main cache per group, for simplicity.

**E2. Supplies outside caches.** Recommendation:
- Intact buildings outside compounds keep only 5–10% of their original stores.
- Ruined buildings keep some under the rubble, slow to search (F2).
- Ground items are sparse.
- How much is in caches at the start? Recommendation: 5–20 days per member, varying by group, so some groups
  start desperate. That drives raids.

**E3. Water after the taps fail.** Late stage means everyone relies on stored water. Options:
- **(a)** Stored water only. Everyone dies of thirst within weeks; not plausible.
- **(b) Recommended:** rain collection at compounds, scaled by roof area and the weather model's rainfall. Also
  streams and ponds from the land-cover data as water sources: an outing, possibly risky.
- **(c)** Treat water as unlimited in the late stage, so the game is about food and weapons.

**E4. Food production** (gardens in compounds, hunting)? Recommendation: leave it out of the first version, and
note it as a known gap.

---

## F. Ruins

**Built 2026-12-12** as recommended. Also: standing buildings outside compounds start with half their doors broken.

**F1. How many buildings are destroyed?** Recommendation:
- 75% at 90 days and later, fewer earlier.
- Homes are destroyed most. Tall and commercial buildings survive more often.
- Buildings inside compounds are intact and fortified.

**F2. What a ruin is in the simulation.** Today a destroyed building just stops being a shelter. Recommendation:
- **Rubble:** no walls, so it can be crossed, but slowly (3× walking effort).
- **Sight:** it doesn't block sight, or only partly.
- **Supplies:** what's left of its stores can be searched, at 3× the time.

**F3. Drawing ruins.** Recommendation: low, dark, broken outlines, so ruined areas read at a glance.

---

## G. Barriers

**G1. What a barrier is.**
- Recommendation: a chain of wall segments (fence or wall) with gates. It ties into the solid-walls system,
  so nobody walks through it: people inside go out through gates, and zombies can't.
- Segments have HP. Zombies besiege them as they do buildings, scaled by decay (C4).
- **Fence or wall?** Fences are quick to build and see-through; walls take more work and block sight. Do you want
  both? Recommendation: both, with walls blocking sight so that zombies outside are drawn in less.

**G2. Where the barrier goes.** Recommendation:
- **Territory:** the group's base building and nearby intact buildings, up to a size in proportion to the group.
  The perimeter is a hull round them, pushed out about 10 m.
- **The line:** building walls form part of it where they lie on it. Segments close the gaps between them.
- **Gates:** where the line crosses roads.
- Should groups claim whole city blocks (bounded by roads) instead? That looks more natural, but needs block
  polygons from the road graph.

**G3. Building and materials.** Recommendation for the first version:
- Labour only: metres built per person-hour, with walls slower than fences.
- Materials (salvage from ruins) can come later.
- Do you want materials from the start?

**G4. Priority and work.** Recommendation:
- Barrier work starts when a group has more than 10 members (your threshold).
- Order of priority:
  1. repairing a breach;
  2. guarding gates;
  3. building;
  4. scavenging;
  5. resting.
- Able adults work by day. A share of members stand guard at all times.

**G5. Breaches.** Recommendation:
- A breach (segment at 0 HP) alarms the group.
- Armed members fight at the breach with silent weapons, and builders repair it.
- Zombies that get in are hunted down.

**G6. The starting state.** Recommendation:
- Groups of more than 10 start with a partly finished barrier: more complete the longer it has been and the
  bigger the group, with some gaps and damage, so maintenance shows at once.
- Smaller groups rely on barricaded buildings (this exists).

---

## H. Conflict between groups

Replaced by `GROUP-POLITICS-DECISIONS.md` (2026-12-13), which extends it with consolidation, territory and
leadership types. The rules below are still referred to there.

**H1. When does a group raid another?** Recommended trigger, checked at each social update:
- its cache is under 3 days per member;
- it knows where another group's cache is (H2);
- it is strong enough: armed members and skill, compared with the defenders it has seen;
- its leader is willing: low loyalty and boldness make a raid more likely.

Desperation can override strength. Do you want raids also from greed (a strong group taking from a weak one with
no need)?

**H2. How groups learn about each other.** Recommendation: members on trips who see another group's members,
barrier or cache building remember where it is (group memory). There is no general map knowledge.

**H3. The fight.** Recommendation:
- Raiders travel as a party.
- Guns are used, which is loud and draws zombies.
- Defenders shoot from behind barriers and buildings (cover reduces hits).
- People are wounded (HP exists) or killed.
- A side breaks off when it has lost half its fighters.
- If the raid succeeds, raiders take what they can carry from the cache.
- Should some defenders surrender and join the winners? Recommendation: a small chance, at low loyalty.

**H4. Gun rules.** Recommendation:
- Against zombies: silent weapons first. Guns only when cornered or when a breach is overrun.
- Against people: guns first.
- This reuses the existing weapon choice, with the person or zombie as the target.

**H5. Inside groups.** The existing betrayal (theft, desertion, violence) stays.
- Recommended additions:
  - **Theft from the cache.**
  - **Defection:** joining a stronger group, which needs that group to accept them.
  - **Exile:** of caught thieves.
- Should leaders be challenged or replaced by force?

**H6. Alliances and trade between groups?** Recommendation: not in the first version.

---

## I. Silent weapons

**I1. Finding and controlling them.** Recommendation:
- Scavenging teams rank bows, arrows and good hand weapons above food once the cache holds 5 or more days.
- Compounds craft arrows and spears (crafting exists).
- Weapons go into the cache and are issued by role (E1).

**I2. Ammunition** is kept in the cache for defence and raids, not spent on zombies.

---

## J. Measuring it (what "dominate" should look like)

**J1. New stats** (stats pane and zsim CSV):
- compounds, and barrier metres built, intact and breached;
- cache days per member (mean and lowest group);
- raids and their outcomes;
- deaths by cause: zombie, human, thirst, hunger;
- defections, exiles and cache thefts;
- people killed by humans compared with zombies.

**J2. What counts as success?** Proposed checks over 30 days at `--late 180`:
- More survivor deaths caused by humans (raids, betrayal) than by zombies.
- Zombie deaths inside intact barriers close to zero; breaches account for most zombie deaths.
- Group survival tied to cache size and to members' loyalty: groups with low mean loyalty split or lose more.

Do these match what you want to see, or should they say something different?

---

## K. Scope, order and cost

**K1. Recommended order.** Each step is usable and measured before the next:
1. Scavenging rule (A).
2. Group caches and the supply target (E1 and B.4).
3. The scenario generator: population, zombies, decay, ruins, groups, skills, equipment (B, C, D, F).
4. Barriers: territory, building, sieges, breaches, drawing (G).
5. Raids and defection (H).
6. Silent-weapon priority (I), stats and tuning (J).

**K2. Save format.** A new version (`ZOMBIESIM_V10`) adds:
- caches;
- territories and barrier segments;
- fieldcraft;
- per-zombie turn day;
- group memory of other groups.

Older saves still load.

**K3. Performance.** A late world has few people (about 3% of the census) but many zombies, mostly far
from anyone. Barrier segments add wall checks near compounds only. I don't expect a problem, but I'll measure it.

**K4. Rendering.** Ruins, barriers (fence or wall, damaged, breached), gates and compound outlines need drawing.
Rendering is about a third of the work in steps 3 and 4.

---

## Summary: the decisions that most change the design
1. **A2:** what triggers a scavenging trip (recommended: critical below 2 days, or rested and below target).
2. **B1:** generate the late world directly, then settle (recommended), rather than simulate months.
3. **C1, C3:** the survivor curve, and whether decay is slowed for the late stage (recommended: about 6 months).
4. **D4:** a new fieldcraft skill for avoiding zombies.
5. **E3:** where water comes from after the taps fail.
6. **G1–G3:** what barriers are (fences and walls, with gates), where they go (hull or city blocks), and whether
   they need materials.
7. **H1:** what makes a group raid another (need, knowledge, strength, and greed or not).
8. **J2:** what the results must show for the feature to be judged right.
