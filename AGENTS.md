Record findings (formats, IDs, Jan 28 2025 build addresses) on the wiki (https://github.com/biorand/re0.wiki.git), work only on issues assigned to you, and close each with a comment linking the wiki page you updated.

## Testing in game (co-op and loader work)

Testing time is the bottleneck: make every cycle faster than the last.

- Drive the game by state, never by window focus or screenshots. Use `tools/re0-inspect.ps1` to read and write memory (reads, pointer chains, views, diff, watch; writes only to processes under F:\re0-coop). Use the loader's bot and debug actions for warps, cutscene skips, HP and hits. Simulated keys are only for the input under test.
- Use `tools/coop-test.ps1` (dot-source it): `Setup-Tr07` gets both instances into tr07 in about 13 s, `Join-Fast2` gets Billy joined in about 27 s, `Skip-Event` skips a cutscene directly, and `Wait-Log`/`Wait-Room` wait on conditions. Add every new helper there, not in scratch files.
- Co-op has no settings file. A session comes from the command line (`--host 127.0.0.1:27350 --name A` / `--join 127.0.0.1:27350 --name B`; `Start-Pair`, `Start-I` and `Rejoin-BLan` pass them), and players use Steam invites. Test switches (`net_delay`, `lobby=local`, `inventory_pause`, ...) go in the `[coop]` section of the instance's `enhanced-debug.ini`: write it with `Set-CoopDebug` (or `Set-SimIni`, `Set-InviteInis`, `Set-BIni`) and put the 36-byte bot-only file back with `Restore-DebugIni` / `Restore-Inis`.
- Never sit through a cutscene, a fade or a fixed sleep. Skip it, then wait on a memory or log condition with a tight timeout. Set up once and run several cases from one session.
- Time every step. Before each new cycle, remove or shorten the slowest step that is not the thing under test, and note it ("cycle N: X s -> Y s, removed Z").
- Never touch the user's game (the re0hd.exe in the Steam install folder): no input, memory access or killing it, and no changes to that folder. Only touch F:\re0-coop\A and F:\re0-coop\B. Never write an occupied save slot. Never use the bot's LoadSlot.
