# POV Recorder (working name)
Stage 1 scaffold for Beat Saber 1.40.8 on Quest. Only proves the build + hooking works.

1. Edit `mod.template.json`: replace `1.40.8_XXXX` with the exact version string MBF shows for your game.
2. Push to GitHub; Actions builds `povrec.qmod` (download from the run's Artifacts).
3. In MBF, add the .qmod, enable it, restart the game; the log line "main menu reached" proves it loaded.
