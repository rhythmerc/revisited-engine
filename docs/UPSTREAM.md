# Taking GT3 Revisited's changes

This engine was cut from GT3 Revisited at the commit in `.upstream-base`, with `git filter-repo`: only the
general-purpose files, with their history and their paths. Changes made there since can be taken file by file.

```bash
git remote add upstream https://github.com/matt-pulsipher/GT3-revisited.git   # once
python3 -I tools/upstream.py              # GT3 Revisited's commits since the base that touch our files
python3 -I tools/upstream.py apply <sha>  # one of them, only its changes to our files (git am -3)
python3 -I tools/upstream.py done <sha>   # the new base, once everything up to <sha> is taken or passed over
```

## Rules that keep this working

- Keep the paths and the `gt3r` namespace of files that came from GT3 Revisited. Our own new files may live anywhere and
  be named anything.
- Prefer new files to large edits of upstream ones; keep an edit to an upstream file small and in one place.
- A commit that takes an upstream change says so in its message (its upstream hash).
- The build files (`CMakeLists.txt`, `cmake/Dependencies.cmake`) are our own: take their upstream changes by hand.

## What was left out

GT3's game: its disc reading, data formats, races, simulation, menus, movies, saves and sound engine; the PS2 float
emulation (`base/ee_*`, `ps2_float`), GT3's random numbers (`base/game_random`), the recent discs list (its path helpers
are `platform/app_paths`), the prize view (`render/prize_view`), the online lobby and race protocol (`net/protocol`,
`rendezvous`, `relay_server`, `session`, `update_check`), the app's screens and its Android and iOS packaging.
