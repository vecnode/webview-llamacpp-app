# webview-llamacpp-app

Desktop chat application with `webview` and `llama.cpp`

## Reproduce

```sh
# Windows:
cmake -B build

cmake --build build --target chat-app -j --config Debug
.\build\Debug\chat-app.exe

cmake --build build --target chat-app -j --config Release
.\build\Release\chat-app.exe

# Windows helper script:
.\build_and_run.bat

# Linux:
cmake -B build

cmake --build build --target chat-app -j --config Debug
./build/chat-app

cmake --build build --target chat-app -j --config Release
./build/chat-app

# Linux helper script (same flow):
./build_and_run.sh
```


## Dependencies

Build/runtime prerequisites:

- CMake 3.20+
- C++20 compiler
	- Windows: Visual Studio 2022 Build Tools (MSVC)
	- Linux: GCC or Clang with C++20 support
- Git (required because CMake `FetchContent` downloads several dependencies from Git repositories)
- Internet access during initial configure/build (to download dependencies and model files)
- Windows runtime:
	- Microsoft Edge WebView2 Runtime
- Linux runtime/build libs (webview GTK backend):
	- GTK 3 development files
	- WebKit2GTK development files

Downloaded automatically at configure/build time (`FetchContent`):

- `ggml-org/llama.cpp`
	- https://github.com/ggml-org/llama.cpp
- `yhirose/cpp-httplib`
	- https://github.com/yhirose/cpp-httplib
- `nlohmann/json` (release archive)
	- https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
- `yhirose/cpp-llamalib`
	- https://github.com/yhirose/cpp-llamalib
- `webview/webview`
	- https://github.com/webview/webview
- `yhirose/cpp-embedlib`
	- https://github.com/yhirose/cpp-embedlib

Notes:

- These dependencies are fetched into the CMake build tree (`build/_deps/`) and are not committed to this repository.
- Model files (`*.gguf`) are downloaded by the app itself into the local `models/` folder at runtime and automatically copied when building.

