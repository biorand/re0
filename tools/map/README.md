# tools/map

Generates the randomizer's room graph, `src/BioRand.RE0/data/map.json`. Don't edit `map.json` by hand. Edit
`overrides.jsonc` and run the generator again.

```sh
# from the repository root (.NET 10 SDK)
dotnet run tools/map/generate-map.cs -- --game <Resident Evil 0 install folder>
```

| Option | Default |
|--------|---------|
| `--game` | (required) The game folder. The tool only reads `nativePC/arc/arrange/loctbl.arc` and never writes to it. |
| `--draft` | `data/map.draft.json` |
| `--overrides` | `tools/map/overrides.jsonc` |
| `--out` | `src/BioRand.RE0/data/map.json` |

## Inputs

* **`data/map.draft.json`**: rooms, room names and door targets, extracted from the rooms' `.bes2` scripts.
  The generator uses only the rooms and the door targets. It ignores the draft's lock annotations.
* **`arrange\loctbl0100`** (Normal) in `loctbl.arc`: every item pickup (entity type `0x71`). It is read with
  `ArrangeFile` from `lib/biohazard-utils` (see the wiki page [Item Placement Format](https://github.com/biorand/re0/wiki/Item-Placement-Format)).
  A location's `id` is the pickup's entry index in its room record. Each location gets the vanilla item and amount.
* **`overrides.jsonc`**: everything that needs research or judgement. This covers locks and keys, one-way and
  no-return doors, character-only actions, puzzle and switch flags, splits, extra graph nodes for rooms that are
  split internally, script pickups, the item definitions, and the door randomizer's tags. The comments in that
  file give the reason for each entry.

## Door randomizer tags

The door randomizer reads these from `map.json` (see the Graph Design wiki page, Door randomization):

* A door with `"randomize": false` and a `"reason"` keeps its vanilla target. Set it on a door override.
* `doorRando.startRooms` in `overrides.jsonc` becomes a `door-start` tag on each room a seed may start in.
* `doorRando.disabledStages` and `doorRando.disabledRooms` become `"doorRandoDisabled": "<reason>"` on every
  node of those rooms. A room left out keeps its vanilla doors and is never in a door randomized seed.
* The room tagged `end` (`pl18`) ends the door randomizer's segment.

## Output

The output passes `MapValidator`. The generator stops with an error in these cases:

* An override refers to a room, door or item that doesn't exist.
* The two sides of a door disagree. Plain doors need the same `requires` on both sides, `unlock` pairs with
  `locked`, and `oneway`/`noreturn` doors need a blocked way back.
* A conditional pickup has a spawn flag but no override.
* A placeholder pickup (far above or below the room, like `bt02/5`) isn't optional.
* A pickup's item isn't defined.

The tests in `test/BioRand.RE0.Tests/RealMapTests.cs` check the output:

* The map is valid.
* All 220 Normal pickups are present.
* Vanilla is completable.
* 1000 seeds are completable with the independent playthrough checker.
* `generate` logs every location.

`RealMapAuditTests.cs` has a regression test for each map softlock found by auditing the map against the game
data (issues #52 to #56).

## Conventions

* Script pickups (items given by a room script rather than `loctbl`) use location id `100 + trigger index` and are
  always `fixed`.
* `fixed` locations keep their vanilla item. The generator fixes these automatically: maps and files, the bonus
  unlockables (spawn flags 160–162), and pickups that a script also grants (`param3 = 1`).
* The map is conservative. An extra requirement only makes the route finder place keys later, but a missing
  requirement could make a seed unbeatable. So uncertain key sources stay fixed, and locations in areas whose
  routing isn't confirmed are `optional`, which means they never hold keys.
* `fixed` and `optional` together keep the vanilla item but leave the location out of the route, for a pickup that
  only appears after the route needs it (the second Output Reg. Coil, `ch05/15`).
* `allowedKeys` limits the keys that can be placed at a location, for example to the train service lift's allowlist
  in the `tr11` pantry. Other items are not affected.
* `itemDefaults` takes `requires`, `optional`, `node` and `allowedKeys` for every pickup in the room.
