# tools/coop/trigger-audit

Static audit of the room-script triggers for co-op (issue #139, M6c). It reads every
`nativePC/event/*.bes2` of a vanilla install (read only), walks each active trigger's reachable ops
and sorts the triggers into co-op classes:

* `PartnerOnly`: they only touch the AI partner (a character op on `0x30000`, `PlayerEventStart 0/2/6`,
  `EventProc 33/34/35`). While connected they run on neither PC, because the partner is the other player.
* `Local`: every PC runs its own copy. Two kinds: triggers that only touch this PC's presentation
  (`EventProc 19` thunder, `scene_disp_on`, `EventProc 39`), and partner-zone triggers that only set
  a room local flag, which isn't synced.

```sh
dotnet run --project tools/coop/trigger-audit -- "<Resident Evil 0 install folder>" audit  # one line per trigger
dotnet run --project tools/coop/trigger-audit -- "<Resident Evil 0 install folder>" dump   # reachable ops, with categories
dotnet run --project tools/coop/trigger-audit -- "<Resident Evil 0 install folder>" cpp    # rows for kBuiltInTriggerClasses
```

The `cpp` rows go into `kBuiltInTriggerClasses` in `src/loader/src/enhanced/coop/story_sync.h`. The op rule and
the results are on the wiki: [Co-op § M6c trigger audit](https://github.com/biorand/re0/wiki/Co-op#m6c-trigger-audit).
