# Consolidation, conflict and governance between groups: decisions needed

Status (2026-12-13): steps 1 and 2 (W1) built: slow decay (Y2-Y4) and every death rising (P4), described in
`BEHAVIOR.md` A.6 and A.15; zombie pressure, knowledge of other groups and standing (P1, P2, R3, T1), described in
A.16, measured but not yet acted on. The rest is a proposal. This continues `LATE-STAGE-DECISIONS.md` and replaces its
section H (conflict between groups). Its section G (barriers) is still needed and is referred to below.

Answers given on 2026-12-13 (recorded in P4, P5, U, Y and Z):
- Everyone carries the infection. **Anyone who dies with an intact nervous system becomes a zombie**, whatever
  the cause. A bite makes it take over quickly.
- Zombies aren't the only way a group fails: **groups can also destroy themselves from within**, through purely
  human behaviour.
- Late worlds should have **bands of zombies arriving from the north each spring**, as the weather thaws them.
  Zombies in the north decay much more slowly.
- **Decay is slowed overall.** The zombie population peaks within a few weeks and stays numerous for at least
  three years in warm regions, and for decades in the north.

## The request, in short
1. **Consolidation.** Over time people gather into fortified compounds, by choice or by force.
   - Small groups are either folded into larger groups, which build compounds against zombies and other people,
     or they are forced to keep moving.
   - The small group's leader weighs the two risks: stay small and keep moving, or join a larger group.
2. **Hostility between groups.** Once zombies stop being a daily threat, cooperation, betrayal and conflict
   take over.
3. **Causes of conflict:** resources, territory and political control.
4. **Leadership structures** vary. They aim at different outcomes: the leader's benefit, the group's benefit,
   or rebuilding society, for example a democratic system with laws.
5. **Zombies are still a way to fail.** A group that turns to internal or external conflict instead of the
   zombie threat can still be overrun. Groups can also destroy themselves from within, with no zombie involved.
6. **Every death makes a zombie** unless the nervous system is destroyed.
7. **Spring arrivals from the north,** and **much slower decay** overall.

## What exists today (and what doesn't)

| Exists | Missing |
|---|---|
| Groups form from shared places (4 h), up to 40 members (60 in late worlds); a person can be in 4 groups | Groups merging; one group absorbing another |
| Allegiance that grows together and decays apart; loyalty as a personality trait | Any view one group has of another (trust, hostility, memory) |
| A leader elected every 10 min by a fixed score (allegiance, tenure, armed, age, loyalty) | Kinds of leadership; what a leader wants; legitimacy, challenges, coups |
| Theft, desertion and rare violence *within* a group, never within a family | Conflict *between* groups; punishment; laws |
| One cache per group; night shelters; fortified and barricaded buildings | Territory; groups with no fixed home; barriers (late-stage G) |
| Escorts and travelling with a leader | A group moving camp as a whole |
| Late-stage generator: about 48 groups of about 10 at any T | Group sizes and compounds that grow with T |
| Bitten people turn at once; people dying of thirst or hunger turn | People killed by other people rising (they simply die today) |
| Decay: full in about 60 days at 20 °C (6 months in late worlds); wear over about 2,000 km | Decay over years; spring arrivals from the north |

The new logic is mostly **group-level**: a few hundred groups, decided at the 10-minute social update, so it is
cheap. The fights themselves reuse the existing per-person combat.

---

## P. When politics takes over

**P1. Measuring the zombie threat.** Recommendation: each group keeps a **zombie pressure** value: zombie
sightings, sieges and bites near its members per day, smoothed over about 3 days.
- High pressure: groups cooperate more, with less betrayal and no raids, unless they are desperate.
- As pressure falls, the political behaviours below switch on gradually rather than at a fixed day.
- So a normal outbreak stays a zombie story for its first weeks, and a late world (C3: decayed zombies) becomes
  a political one without a special switch.

**P2. Does a group also feel the general threat?** Recommendation: yes. A small world-wide term (zombies per
survivor) keeps groups wary even after a quiet week near their compound.

**P3. Attention: what the zombie threat costs.** This is how conflict lets zombies back in (request item 5).
Recommendation: each group divides its able members among roles at each social update:
- **watch** (guard against zombies), **defend** (against people), **work** (barriers, repairs, crafting),
  **scavenge**, **raid**, **rest**;
- the share given to each role follows the leader's aims (S2) and the group's state;
- people moved to defend or raid leave the zombie watch thin, so breaches go unseen longer;
- gunfire in a fight draws zombies (sound exists), and the wounded are slower and easy prey.

**P4. Every death makes a zombie.** Decided: anyone who dies with an intact nervous system rises. A fight inside
a compound creates zombies inside the walls, and every killing in a raid adds to the zombies outside. What is
left to decide:
- **How soon.** Bites stay as today: the bitten turn at once. Recommendation for other deaths: they rise after
  15-60 minutes, so there is time to deal with the body, and a chance to forget it.
- **What destroys the nervous system.** Recommendation:
  - a kill by a blow or shot to the head: about half of melee kills and a third of gun kills, more for skilled
    fighters;
  - **dealing with the body**: someone with a weapon who reaches it before it rises spends a minute on it;
  - fire and burial are left out of the first version.
- **Who deals with bodies.** Recommendation: it is a habit that depends on the group (S1): a law in councils, a
  custom in clans, done when convenient in strongman groups, and done by whoever is near in bands. People
  pulled away to fight (P3) neglect it, which is how conflict turns into zombies.
- **Deaths already handled.** Thirst and hunger deaths turn at once today; they move to the same delay.
- **Killers' victims in betrayals** (the existing violent betrayal) now rise too.

**P5. How groups fail.** Decided: zombies are not the only way. Recommendation: count every group's end by
cause, so the balance between them can be checked:
- **overrun** by zombies (members dead or scattered);
- **destroyed or absorbed** by another group (T2);
- **self-destruction**, with no zombie needed: low approval, unfair shares and betrayals lead to splits, coups,
  desertions and killings until too few are left (S4, S5). With P4, a group that kills its own also makes
  zombies among its own.

---

## Q. Consolidation by choice

**Q1. The small group's leader decides.** At each social update (or once a day, to keep it slow), the leader
of a group below a size threshold scores three options and picks the best, with some randomness:
- **Stay:** safety of the current shelter, its supplies, threat from nearby stronger groups.
- **Move:** the cost and risk of travelling, against the chance of a better, unclaimed place (R2).
- **Join** a known larger group: its safety and supplies, against what is given up (Q3).
- Recommendation: the score weighs survival first, then the leader's own aims (S2). An ambitious leader values
  keeping command, so they join only under real pressure.

**Q2. The size threshold.** Recommendation: below 10 able adults (the late-stage barrier threshold) a group
can't hold a compound, so the choice applies. Above it, groups may still merge as equals (Q5).

**Q3. What joining costs the small group.**
- Its supplies go into the host's cache.
- Its leader loses command, becoming a lieutenant (with a better chance of leading later) or an ordinary member.
- It accepts the host's rules and leadership type (S1); a harsh regime is less attractive, a fair one more.
- Recommendation: members who object (low allegiance to the joining group, or who dislike the host's type) may
  leave and stay on their own; families always go together.

**Q4. When a larger group accepts.** Depends on its type (S1). Recommendation:
- It needs room: compound capacity, or spare cache days.
- It values what newcomers bring: able fighters, skills, weapons, supplies. Children and the elderly cost.
- Council groups accept most people. Strongman groups want the able-bodied and their supplies. Clan groups
  are picky and trust slowly.
- It refuses groups it is hostile to (R3).

**Q5. Mergers of equals.** Two mid-sized groups that trust each other and share a threat may merge.
Recommendation: yes, but rarely, and the new leader comes from a contest (election in a council, a struggle
otherwise; S4).

**Q6. Newcomers' loyalty.** Recommendation: newcomers start at low allegiance (0.2-0.4) and the usual growth
applies. Those absorbed by force (T2) start lower and resent the takeover, which raises betrayal and desertion.

---

## R. Small groups on the move; territory

**R1. Territory.** Recommendation:
- A group's territory is its compound (late-stage G2) plus a claimed zone round it, of a radius that grows with
  the group's strength: about 200 m for a small compound, up to 1 km for a large one.
- Claims can overlap. Where they do, members of the two groups meet more often, which drives R3.
- Scavenging inside another group's zone is **trespass**.

**R2. Forced to keep moving.** A group with no compound, or whose shelter lies inside a stronger group's zone:
- is warned off at first (hostility rises), then expelled by force (T1);
- moves camp as a whole: picks a new shelter outside known territories, carries what it can, and leaves the
  rest;
- pays for it: travel exposure to zombies, no fortification, a cache limited to what members carry, and no
  time for allegiance to settle;
- gains from it: it isn't a fixed target, and it can scavenge areas that compounds have stripped bare.
- Recommendation: the move-camp option needs a rule for where to go. Proposal: the nearest place outside
  known claims with intact buildings and unsearched stores, scored by distance and risk.

**R3. Knowledge of other groups.** The late-stage H2 rule stands: groups learn of each other only when members
see another group's members, compound or cache. Each group remembers what it has seen and when. Without it,
every group would know the whole map.

---

## S. Leadership and governance

**S1. Kinds of group.** Recommendation: four, from the request:

| Type | Serves | Leader chosen by | Typical behaviour |
|---|---|---|---|
| **Band** | survival | whoever is ablest (today's rule) | small, informal, mobile; no rules beyond family |
| **Strongman** | the leader | force or succession | takes a larger share; absorbs by force; raids for gain; harsh punishment; fear keeps order until the leader looks weak |
| **Clan** | the group (families first) | elders or the founding family | defensive; slow to trust outsiders; strong loyalty inside |
| **Council** | rebuilding society | election, with terms | laws, trials and fair shares; takes in refugees; trades and allies; slower to decide in a crisis |

Do you want more types, for example a religious or ideological group, or a military remnant with ranks?

**S2. Leaders' aims.** Recommendation: each adult gets two new traits next to Loyalty:
- **Ambition** (wants command and a bigger share);
- **Civic** (wants rules and fair treatment for everyone).
A leader's aim follows from them: high ambition and low civic is self-serving; high civic is society-building;
in between is the group. An elected leader can still be self-serving: an ambitious council leader may try to
end elections (S4).

**S3. How a group's type arises and changes.** Recommendation:
- New groups start as bands.
- A band growing past 10 able adults takes a type from its leader's aim and the members' preferences.
- Crises (raids, hunger, sieges) push groups toward strongman rule; long stability and size push toward
  council.
- Absorbing a group of another type does not change the host's type, but the newcomers' preferences count from
  then on.

**S4. Legitimacy and challenges.** Recommendation: each member has an **approval** of the leader, from:
- safety (deaths and wounds lately), supplies (cache days), fairness of shares, and whether the type matches
  their own preference.
Low approval leads to a change of leader, depending on the type:
- council: an election; the leader may lose;
- clan: elders replace the leader;
- strongman: an ambitious lieutenant challenges; this can be violent, and a failed coup means exile or death;
- any type: a faction may split off with its own leader and become a new (often small) group.

**S5. Laws and justice.** Recommendation, for council groups first:
- Laws: no theft, no violence, fair shares from the cache, help in defence.
- Breaking a law is noticed with a probability (witnesses), then judged: restitution, a lowered share, or exile.
- Deterrence lowers the existing betrayal rate.
- Strongman groups punish harshly, which deters theft but lowers approval and raises the coup risk.
- Clans settle matters within families; bands have no rules beyond the leader's word.

**S6. Shares.** Recommendation: the leader's type sets how the cache is shared: equal (council), by family
(clan), favouring the leader and fighters (strongman), by need (band). Unequal shares lower approval among
those who get less.

---

## T. Conflict between groups

**T1. Relations.** Recommendation: each group keeps a **standing** with every group it knows, from -1 (hostile)
to +1 (allied), changed by:
- trespass, theft, raids and killings: down, a lot for killings;
- help against zombies, trade, shared dangers: up;
- slow drift back toward neutral over weeks.
Below a threshold the groups are hostile: they fight on sight and may raid. Above another they cooperate:
shared watch, and later trade and alliances (T6).

**T2. Kinds of conflict.** Recommendation, one decision per kind:
- **Resources: raids.** The late-stage H1 and H3 rules, with H1's question answered: yes, a strong group may
  raid a weak one with no need, if its leader is self-serving.
- **Territory: expulsion.** A strong group drives a weaker one out of its claimed zone (R2). Few deaths; most
  of the time the weaker one moves.
- **Political control: subjugation.** A strong group forces a weaker one to:
  - pay **tribute** (a share of its scavenging each week), or
  - be **absorbed**: members join at low allegiance; the old leader is exiled, killed or made a lieutenant,
    depending on the winner's type.
  Mostly strongman groups; councils absorb only those who ask (Q4).
- **Internal: coups and splits** (S4), alongside the existing theft, desertion and violence.

**T3. Choosing to fight.** Recommendation: a leader starts a conflict when, weighed by their aim:
- the gain (supplies, territory, people) is worth it;
- their group is clearly stronger: armed members, skill and numbers seen, against what is known of the target;
- zombie pressure is low enough to spare people (P1, P3);
- or they are desperate (under 3 days per member in the cache), which overrides most of this.

**T4. The fight.** Recommendation: the late-stage H3 and H4 rules stand (a raiding party; guns against people;
cover behind barriers and buildings; break off at half the fighters lost; take what can be carried). Added:
- defenders call in members from other roles, thinning the zombie watch (P3);
- gunfire draws zombies to the fight;
- with P4 (c), the dead rise in the middle of it if no one deals with the bodies.

**T5. Surrender and prisoners.** Recommendation: a losing side can surrender; the winner's type decides what
happens: councils let them leave or take them in, clans let them leave, strongmen take their supplies and absorb
the able-bodied.

**T6. Trade and alliances.** The late-stage doc left these out. Recommendation: leave trade out of the first
version, but include a simple alliance: allied groups share sightings and come to each other's defence. It is
what lets council groups survive against strongman groups.

---

## U. The late-stage generator

The generator today makes about 48 groups of about 10 at any T (shown in testing at days 90 and 365), all of
one kind. Recommendation, building on the earlier proposal:
- **Size grows with T.** Fewer, larger groups as T grows: by day 365, most survivors in a handful of compounds
  of 20-60, plus some small bands on the move and a few loners.
- **Types.** Assign types by size and leader traits: big groups split between strongman, clan and council;
  small ones are bands.
- **Compounds are marked as held:** the compound buildings get barricaded by their group, not just fortified.
- **Relations.** Neighbouring groups start with standings drawn from their types (strongmen hostile to most,
  councils allied with some), and some past raids already reflected.
- **Zombies by T.** Today, at day 365, nearly every zombie has collapsed (2,003 collapsed and 18 left in
  testing). Decided: decay is slowed (Y), so a year-old world still has most of its zombies. The generator also
  adds the springs' arrivals from the north (Z) and a trickle of zombies from people who died since (P4).
- **Recalibration.** With slow decay, zombies at day 90 are barely weakened (decay about 0.05 instead of 0.2).
  The killed share (`LATE_KILLED_MAX`) was set against today's decay, and testing showed that compounds fall
  with about 6,000 or more zombies nearby. So the zombie count and the compounds' defences must be checked
  again; barriers (late-stage G) probably become necessary sooner.

---

## Y. Slower decay

**Y1. Targets** (decided): the zombie population peaks within a few weeks, stays numerous for at least three
years in warm regions, and for decades in the north.
- The peak is already a few weeks: most people turn in the first week (`LATE_CONVERSION_DAYS` = 3).
- "Numerous" means most zombies are still walking, though weakened, so full decay must take longer than three
  years in the warmest places.

**Y2. The rate.** Recommendation: full decay in **8 years at a constant 20 °C** when dry (today: 60 days, and 6
months in late worlds). One rate for every world: `LATE_DECAY_SCALE` goes, and `ZombieDecayScale` stays only as
a setting. Keeping the temperature rule (doubling per 10 °C, nearly stopped at or below 0 °C, up to twice as
fast when wet), full decay takes about:

| Climate | Full decay |
|---|---|
| Hot and humid, mean 25 °C, often wet | about 4-4.5 years |
| Constant 20 °C, dry | 8 years |
| Fairfax, mean about 13 °C, sometimes wet | about 8-10 years |
| Subarctic: frozen 7 months, cool summers | about 30 years |

So a zombie in Florida is spent after about four years, one in Virginia after eight to ten, and one in
northern Canada lasts for decades. Do these figures match what you have in mind?

**Y3. Wear.** Wear from walking (today full after about 2,000 km, so a zombie wandering 2 km a day is worn out
in under three years on its own) would dominate the new rate. Recommendation: full wear after 20,000 km.

**Y4. The north.** Recommendation: freezing slows decay more, from 5% of the 20 °C rate to 1%, so that frozen
months count for almost nothing.

**Y5. What decay still does.** Unchanged: it slows zombies, dulls their senses, weakens bites and siege damage,
and they collapse at 1. They now do so over years.

**Y6. Normal worlds.** A normal run lasts days, so the change is too small to notice there.

---

## Z. Spring arrivals from the north

**Z1. Where they come from.** Recommendation: a **northern reservoir** that isn't simulated person by person.
Bands enter at the map's north edge, spread along it.

**Z2. When.** Recommendation:
- Each spring, from the first spring after the outbreak began.
- Bands start arriving when the local daily mean temperature first stays above 10 °C for a week (mid-April in
  Fairfax), and keep arriving over about 6 weeks.
- This stands for "thawed in the north and walked south", without modelling the north's weather.

**Z3. How many.** Recommendation: a setting, zombies per km of north edge per spring (for example 50), falling
over the years as the northern reservoir decays (the subarctic rate in Y2). Bands of 20-200.

**Z4. Their state.** Their decay comes from a northern climate since the outbreak, so it is low: about 0.1 after
three years. That makes them sharper and stronger than the local zombies: spring is the dangerous season.

**Z5. How a band moves.** This needs a new behaviour: today zombies act alone. Recommendation:
- a band has a shared heading, roughly south, and keeps together;
- it follows roads and open ground, and turns toward sound and people, as single zombies do;
- members that start hunting drop out of the band and become local zombies;
- a band that reaches the south edge leaves the map, so some bands pass through.

**Z6. Freezing.** You described the zombies as unfreezing. Recommendation: zombies anywhere freeze solid and stop
moving after 3 days with the daily mean below -5 °C, and thaw after 2 days above 0 °C. Fairfax rarely gets
that cold, so it matters mostly for frozen zombies being easy to deal with in a hard winter. Do you want local
freezing as well, or only the northern bands?

**Z7. In the generator.** A late world at day T includes the bands from every spring since the outbreak, with
their northern decay, most of them already mixed with the local zombies.

**Z8. Flag.** `UseSpringArrivals` (`--no-spring-arrivals`), off under `--legacy`, with a setting for the
arrival rate.

---

## V. Measuring it

**V1. New stats** (stats pane and zsim CSV):
- groups by type; mean and largest group size; bands on the move; people on their own;
- joins by choice, absorptions by force, mergers, splits;
- raids, expulsions, subjugations, tributes paid; coups, elections, exiles;
- standing between groups: share of known pairs hostile or allied;
- deaths by cause: zombie, human, thirst, hunger; zombies risen from killings (P4); bodies dealt with;
- groups ended, by cause (P5): overrun, destroyed or absorbed, self-destruction;
- groups lost to zombies while in a conflict (within a few days of one);
- spring arrivals: bands and zombies this year, and those still in bands.

**V2. What counts as success?** Proposed checks over 60 days from `--late 180`:
- Group count falls and mean size rises: consolidation happens.
- Some small groups survive by moving; others are absorbed or destroyed.
- More survivor deaths are caused by people than by zombies.
- Groups in conflict lose more people to zombies than groups at peace: request item 5 shows in the numbers.
- Council groups survive longer when allied; strongman groups grow faster but split more.

Do these match what you want to see?

---

## W. Scope, order and cost

**W1. Recommended order.** Each step is usable and measured before the next:
1. **Zombies:** slower decay (Y) and every death rising (P4). Small, and they change the balance of everything
   after them, so they come first, with the late-stage zombie count rechecked (U).
2. **Knowledge and standing** between groups (R3, T1) and the zombie pressure measure (P1). Nothing acts on them
   yet, but they show in stats, so we can check they are sensible.
3. **Consolidation by choice**: the leader's choice to stay, move or join; acceptance; moving camp (Q, R2).
4. **Territory and force**: claimed zones, trespass, expulsion, raids, subjugation (R1, T2-T5).
5. **Leadership types, approval, challenges, laws and shares** (S), and group ends by cause (P5).
6. **Roles and attention** (P3), and who deals with bodies (P4).
7. **Spring arrivals** (Z): bands, their movement, and freezing.
8. **Generator scaling with T** (U), once the rules exist for it to set up.
9. **Barriers** (late-stage G) can come at any point after 4, sooner if slow decay makes compounds fall; until
   then compounds use fortified and barricaded buildings.

**W2. Flags.** One `SimParams::Use*` flag per step (for example `UseSlowDecay`, `UseDeadRise`, `UseGroupStanding`, `UseConsolidation`,
`UseTerritory`, `UseGovernance`, `UseRoles`, `UseSpringArrivals`), all off under `--legacy`.

**W3. Save format.** A new version adds the human traits (Ambition, Civic, approval), each group's type, territory,
standings and memory, and tribute arrangements. Older saves start everyone as bands with neutral standing.

**W4. Performance.** Group decisions run at the social update over a few hundred groups and are cheap. The
costs to watch are knowledge updates (who sees whom), which reuse the existing sight checks, and fights, which
reuse the existing combat.

**W5. Display.** Territory outlines coloured by group, a group's type and leader in its label, and conflict
markers (raids, expulsions) on the map.

---

## Summary: the decisions that most change the design
Decided: every death rises (P4), groups can destroy themselves (P5), decay is slowed (Y), spring arrivals (Z).
Still open:
1. **P4:** how soon the dead rise (recommended 15-60 minutes, bites at once), and what destroys the nervous
   system (head kills, dealing with the body).
2. **Y2:** full decay in 8 years at 20 °C, giving about 4 years in hot climates, 8-10 in Fairfax and 30 in the
   subarctic.
3. **Z2-Z3:** spring arrivals from mid-April over 6 weeks, about 50 zombies per km of north edge, falling over
   the years.
4. **Z6:** local freezing as well, or only the northern bands?
5. **S1:** the four kinds of group (band, strongman, clan, council), or others as well?
6. **S2:** new traits, Ambition and Civic, that set what a leader wants.
7. **T2:** subjugation includes tribute and forced absorption.
8. **T6:** a simple alliance in the first version, but no trade.
9. **W1:** the order of work, starting with slower decay and every death rising.
