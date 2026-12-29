# Test runs

An environment variable overrides a launcher option for one run. The saved settings do not change. In Git Bash, from
the project folder:

```bash
CB_60FPS=0 build-win/CircuitBreakers_Recompiled.exe
```

| Variable | Values | What it overrides |
|---|---|---|
| `CB_60FPS` | `1`, `0` | Smooth 60 fps |
| `CB_WIDESCREEN` | `16:9`, `21:9`, `4:3`, `fit` | Aspect ratio |
| `CB_SIDE_FILL` | `black`, `mirror`, `stretch`, `repeat` | Side bars of 4:3 pictures |
| `CB_CONTROLS` | `0`, `1`, `2` | Analog controls: original, on, on with a small dead zone |
| `CB_CAR_DETAIL` | `1`, `0` | Full car detail |
| `CB_VIEW` | `0` to `800` | Added view distance; `0` is the original |
| `PSX_GEOMETRY_CORRECTION` | `0` | Exact point positions: off |
| `PSX_PERSPECTIVE_TEXTURING` | `0` | Straight textures: off |
