# tools/coop/trigger-audit

Static audit of the room-script triggers for co-op (issue #139, M6c). It reads every
`nativePC/event/*.bes2` of a vanilla install (read only), walks each active trigger's reachable ops
and prints which triggers only touch the AI partner. Those get the co-op trigger class `PartnerOnly`
(they run on neither PC while connected, because the partner is the other player).

```sh
dotnet run --project tools/coop/trigger-audit -- "<Resident Evil 0 install folder>" audit  # one line per trigger
dotnet run --project tools/coop/trigger-audit -- "<Resident Evil 0 install folder>" dump   # reachable ops, with categories
dotnet run --project tools/coop/trigger-audit -- "<Resident Evil 0 install folder>" cpp    # rows for kBuiltInTriggerClasses
```

The `cpp` rows go into `kBuiltInTriggerClasses` in `src/loader/src/coop/story_sync.h`. The op rule and
the results are on the wiki: [Co-op § M6c trigger audit](https://github.com/biorand/re0/wiki/Co-op#m6c-trigger-audit).
