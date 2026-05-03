# models

Local model cache directory for GGUF files.

How it works:
- The app now resolves models from `./models` (current working directory).
- When running from the repo root (for example via `build_and_run.bat`), models are read/written here.
- During Windows builds, this folder is copied to each output folder (`build/Debug/models` and `build/Release/models`) so packaged folders can be distributed independently.

Version control:
- Keep this README in git.
- Do not commit model binaries (`*.gguf`, etc.); `.gitignore` already excludes them.

Optional:
- You can pre-download a model file here, or let the app download it on first run.

