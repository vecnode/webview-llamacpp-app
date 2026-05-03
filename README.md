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

```

