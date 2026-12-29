# Releasing

The steps are the same in every port and are in the shared guide, `port-common/docs/RELEASING.md`
([on GitHub](https://github.com/thypirate/psx-port-common/blob/main/docs/RELEASING.md)).
Read it first. This file has only what is different here.

The guide's sections: "Versions", "Test build after every push", "1. Prepare", "2. Playtest" (the zip, the kit, the
setup launcher), "3. Publish", "Releasing fixes without what came after them (release branch)".

## This port's values

The names the guide writes as `<PRODUCT>`, `<ENV_PREFIX>` and so on are in `packaging/port.env`.

| | |
|---|---|
| Disc | one: Circuit Breakers (USA), SLUS-00697, nine tracks: one data track and eight music tracks |
| Setup launcher | `CircuitBreakers.exe`, built with `-DCB_SETUP_HOST=ON` |
| Game | `CircuitBreakers_Recompiled.exe` |
| Developer build folder | `build-win` (`CLAUDE.md`, "Windows build") |

## No playtest zip

This port has no `scripts/release_zip.sh`, no `scripts/test_build.sh` and no `.githooks/`: skip those parts of the guide.
Check the working build first instead (it needs the disc and a BIOS, so it runs on the developer's machine only):

```bash
python scripts/smoke_boot.py                 # boots build-win without a window, muted, until the menu runs
python -I port-common/tools/audit_exe.py build-win/CircuitBreakers_Recompiled.exe \
  --disc "disc/Circuit Breakers (USA) (Track 1).bin" --against bios/SCPH1001.BIN
```

`audit_exe.py` compares every 32-byte run of the exe with the disc's data track and the BIOS. The exe is compiled from
translated code, so any shared run means disc or BIOS bytes were copied into it. It needs numpy.

## Kit test

Each build of the kit must boot to the menus and start a race.
