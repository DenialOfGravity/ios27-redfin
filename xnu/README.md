# xnu/src: the ios27-redfin kernel source

`xnu/src/` is seeded directly from Apple's open-source **`xnu-12377.121.6`** (macOS 26 / Darwin 25–26,
APSL-2.0), tagged at `xnu-12377.121.6-base`.

All port changes live as regular git commits in `xnu/src/` (no `.patch` series). To inspect the entire
kernel delta against stock Apple XNU:

```sh
git diff --stat xnu-12377.121.6-base -- xnu/src/
```
