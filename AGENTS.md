Record findings (formats, IDs, Jan 28 2025 build addresses) on the wiki (https://github.com/biorand/re0.wiki.git), work only on issues assigned to you, and close each with a comment linking the wiki page you updated.

## Testing in game (co-op and loader work)

Testing time is the bottleneck: make every cycle faster than the last.

- Drive the game by state, never by window focus or screenshots. Use `tools/re0-inspect.ps1` to read and write memory (reads, pointer chains, views, diff, watch; writes only to processes under F:\re0-coop). Use the loader's bot and debug actions for warps, cutscene skips, HP and hits. Simulated keys are only for the input under test.
- Use `tools/coop-test.ps1` (dot-source it): `Setup-Tr07` gets both instances into tr07 in about 36 s, `Join-Fast2` gets Billy joined in about 20 s, `Skip-Event` skips a cutscene directly, and `Wait-Log`/`Wait-Room` wait on conditions. Add every new helper there, not in scratch files.
- Never sit through a cutscene, a fade or a fixed sleep. Skip it, then wait on a memory or log condition with a tight timeout. Set up once and run several cases from one session.
- Time every step. Before each new cycle, remove or shorten the slowest step that is not the thing under test, and note it ("cycle N: X s -> Y s, removed Z").
- Never touch the user's game (the re0hd.exe in the Steam install folder): no input, memory access or killing it, and no changes to that folder. Only touch F:\re0-coop\A and F:\re0-coop\B. Never write an occupied save slot. Never use the bot's LoadSlot.
