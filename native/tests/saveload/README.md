# Save / load round-trip test (`run.sh`)

Replay-based save games (`native/game/savegame.cpp`). The test plays harkonnen-01a with scripted
mouse input (`save1.in`: select a unit, move it, start a production, pause menu -> Save Game -> New
Save), loads the save, and compares the game's per-tick `--simworld` trace (`OPENRA_GAMETRACE`) of
the live run with the loaded run; then it plays on after the load with more input (`save2.in`), saves
again, loads the second save and compares again. Also checks the error paths (unknown format
version, missing mission pack, truncated file, hash mismatch warns and continues).

    native/tests/saveload/run.sh        # needs build/linux/openra_native and $D2K_DATA/d2k-out

Input script frames: the run is paced (50 frames/s, 25 ticks/s), so frame 200 is tick 100.
