#include <httplib.h>
#include <nlohmann/json.hpp>
#include <cpp-llamalib.h>
#include <cpp-embedlib-httplib.h>
#include "WebAssets.h"
#include "webview/webview.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef __linux__
#include <limits.h>
#include <unistd.h>
#include <gtk/gtk.h>
#endif

#ifdef _WIN32
#include <windows.h>
#include <urlmon.h>
#pragma comment(lib, "urlmon.lib")
#endif

using json = nlohmann::json;

namespace {

constexpr const char *kJsonContentType = "application/json";
constexpr const char *kSseContentType = "text/event-stream";
constexpr size_t kMaxRequestBodyBytes = 1024 * 1024; // 1 MiB
constexpr size_t kMaxMessagesPerRequest = 128;
constexpr size_t kMaxMessageContentChars = 16000;

void set_common_security_headers(httplib::Response &res) {
  res.set_header("X-Content-Type-Options", "nosniff");
  res.set_header("Cache-Control", "no-store");
}

bool ensure_request_size_or_413(const httplib::Request &req,
                                httplib::Response &res) {
  if (req.body.size() <= kMaxRequestBodyBytes) {
    return true;
  }

  set_common_security_headers(res);
  res.status = 413;
  res.set_content(json{{"error", "Request body too large"}}.dump(),
                  kJsonContentType);
  return false;
}

bool parse_json_body_or_400(const httplib::Request &req,
                            httplib::Response &res,
                            json &out) {
  if (!ensure_request_size_or_413(req, res)) {
    return false;
  }

  out = json::parse(req.body, nullptr, false);
  if (!out.is_discarded()) {
    return true;
  }

  set_common_security_headers(res);
  res.status = 400;
  res.set_content(json{{"error", "Invalid JSON"}}.dump(), kJsonContentType);
  return false;
}

bool parse_messages_or_400(const json &input,
                           httplib::Response &res,
                           std::vector<llamalib::Message> &messages_out) {
  if (!input.contains("messages") || !input["messages"].is_array()) {
    set_common_security_headers(res);
    res.status = 400;
    res.set_content(json{{"error", "'messages' array is required"}}.dump(),
                    kJsonContentType);
    return false;
  }

  const auto &messages_json = input["messages"];
  if (messages_json.size() > kMaxMessagesPerRequest) {
    set_common_security_headers(res);
    res.status = 400;
    res.set_content(json{{"error", "Too many messages"}}.dump(),
                    kJsonContentType);
    return false;
  }

  messages_out.clear();
  messages_out.reserve(messages_json.size());

  for (const auto &m : messages_json) {
    if (!m.is_object() || !m.contains("content") || !m["content"].is_string()) {
      set_common_security_headers(res);
      res.status = 400;
      res.set_content(json{{"error", "Each message must include string 'content'"}}.dump(),
                      kJsonContentType);
      return false;
    }

    const auto role = m.value("role", "user");
    if (role != "system" && role != "user" && role != "assistant") {
      set_common_security_headers(res);
      res.status = 400;
      res.set_content(json{{"error", "Unsupported role value"}}.dump(),
                      kJsonContentType);
      return false;
    }

    const auto content = m["content"].get<std::string>();
    if (content.size() > kMaxMessageContentChars) {
      set_common_security_headers(res);
      res.status = 400;
      res.set_content(json{{"error", "Message too long"}}.dump(),
                      kJsonContentType);
      return false;
    }

    messages_out.push_back({role, content});
  }

  return true;
}

void write_sse_token(httplib::DataSink &sink, std::string_view token) {
  sink.os << "data: "
          << json(std::string(token)).dump(
               -1, ' ', false, json::error_handler_t::replace)
          << "\n\n";
}

void write_sse_done(httplib::DataSink &sink) {
  sink.os << "data: [DONE]\n\n";
}

void write_sse_error(httplib::DataSink &sink, const std::string &message) {
  sink.os << "data: " << json({{"error", message}}).dump() << "\n\n";
}

} // namespace

// -------------------------------------------------------------------------
// Model definitions
// -------------------------------------------------------------------------

struct ModelInfo {
  std::string name;
  std::string params;
  std::string size;
  std::string repo;
  std::string filename;
};

const std::vector<ModelInfo> MODELS = {
  {
    "gemma-2-2b-it",
    "2B",
    "1.6 GB",
    "bartowski/gemma-2-2b-it-GGUF",
    "gemma-2-2b-it-Q4_K_M.gguf",
  },
  {
    "gemma-2-9b-it",
    "9B",
    "5.8 GB",
    "bartowski/gemma-2-9b-it-GGUF",
    "gemma-2-9b-it-Q4_K_M.gguf",
  },
  {
    "Llama-3.1-8B-Instruct",
    "8B",
    "4.9 GB",
    "bartowski/Meta-Llama-3.1-8B-Instruct-GGUF",
    "Meta-Llama-3.1-8B-Instruct-Q4_K_M.gguf",
  },
};

// -------------------------------------------------------------------------
// Model storage directory
// -------------------------------------------------------------------------

std::filesystem::path get_models_dir() {
#ifdef __linux__
  // Prefer models next to the executable when available (Linux runtime layout).
  char exe_path[PATH_MAX]{};
  auto len = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
  if (len > 0) {
    exe_path[len] = '\0';
    auto models_near_exe = std::filesystem::path(exe_path).parent_path() / "models";
    if (std::filesystem::exists(models_near_exe)) {
      return models_near_exe;
    }
  }
#endif

  // Store models in a local project/runtime folder so it's easy to inspect,
  // keep under version-control rules, and package with builds when needed.
  return std::filesystem::current_path() / "models";
}

#ifdef _WIN32
std::filesystem::path get_executable_dir() {
  wchar_t path[MAX_PATH]{};
  auto len = GetModuleFileNameW(nullptr, path, MAX_PATH);
  if (len == 0 || len >= MAX_PATH) {
    return std::filesystem::current_path();
  }
  return std::filesystem::path(path).parent_path();
}

void apply_windows_icons(webview::webview &w) {
  auto window_result = w.window();
  if (!window_result.ok()) {
    return;
  }

  auto hwnd = static_cast<HWND>(window_result.value());
  if (!hwnd) {
    return;
  }

  const auto icon_dir = get_executable_dir() / "icons";
  const auto small_icon_path = (icon_dir / "app_icon_small.ico").wstring();
  const auto large_icon_path = (icon_dir / "app_icon.ico").wstring();

  auto small_icon = static_cast<HICON>(LoadImageW(
      nullptr, small_icon_path.c_str(), IMAGE_ICON,
      GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
      LR_LOADFROMFILE));

  auto large_icon = static_cast<HICON>(LoadImageW(
      nullptr, large_icon_path.c_str(), IMAGE_ICON,
      GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON),
      LR_LOADFROMFILE));

  if (small_icon) {
    SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(small_icon));
    SetClassLongPtrW(hwnd, GCLP_HICONSM, reinterpret_cast<LONG_PTR>(small_icon));
  }

  if (large_icon) {
    SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(large_icon));
    SetClassLongPtrW(hwnd, GCLP_HICON, reinterpret_cast<LONG_PTR>(large_icon));
  }
}
#endif

#ifdef __linux__
std::filesystem::path get_executable_dir() {
  char path[PATH_MAX]{};
  auto len = readlink("/proc/self/exe", path, sizeof(path) - 1);
  if (len <= 0) {
    return std::filesystem::current_path();
  }

  path[len] = '\0';
  return std::filesystem::path(path).parent_path();
}

void apply_linux_icon(webview::webview &w) {
  auto window_result = w.window();
  if (!window_result.ok()) {
    return;
  }

  auto gtk_window = GTK_WINDOW(window_result.value());
  if (!gtk_window) {
    return;
  }

  const auto exe_dir = get_executable_dir();
  const std::vector<std::filesystem::path> candidates = {
      exe_dir / "icons" / "app_icon.ico",
      exe_dir / "icons" / "app_icon_small.ico",
      exe_dir.parent_path() / "icons" / "app_icon.ico",
      exe_dir.parent_path() / "icons" / "app_icon_small.ico",
      std::filesystem::current_path() / "icons" / "app_icon.ico",
      std::filesystem::current_path() / "icons" / "app_icon_small.ico"};

  for (const auto &icon_path : candidates) {
    if (!std::filesystem::exists(icon_path)) {
      continue;
    }

    GError *error = nullptr;
    if (gtk_window_set_icon_from_file(
            gtk_window, icon_path.string().c_str(), &error)) {
      if (error) {
        g_error_free(error);
      }
      return;
    }

    if (error) {
      g_error_free(error);
    }
  }
}
#endif

// -------------------------------------------------------------------------
// Model download
// -------------------------------------------------------------------------

// If progress_cb returns false, the download is aborted
bool download_model(const ModelInfo &model,
                    std::function<bool(int)> progress_cb) {
  auto url = "https://huggingface.co/" + model.repo + "/resolve/main/" + model.filename;
  auto path = get_models_dir() / model.filename;
  auto tmp_path = std::filesystem::path(path).concat(".tmp");

#ifdef _WIN32
  // Use Windows URLDownloadToFile — works with HTTPS out of the box, no OpenSSL needed
  struct Callback : IBindStatusCallback {
    std::function<bool(int)> cb;
    bool aborted = false;
    Callback(std::function<bool(int)> c) : cb(std::move(c)) {}
    HRESULT STDMETHODCALLTYPE OnProgress(ULONG ul, ULONG total, ULONG, LPCWSTR) override {
      int pct = (total > 0) ? (int)((ULONGLONG)ul * 100 / total) : 0;
      if (!cb(pct)) { aborted = true; return E_ABORT; }
      return S_OK;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **) override { return E_NOINTERFACE; }
    ULONG   STDMETHODCALLTYPE AddRef()  override { return 1; }
    ULONG   STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE OnStartBinding(DWORD, IBinding *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetPriority(LONG *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE OnLowResource(DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE OnStopBinding(HRESULT, LPCWSTR) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetBindInfo(DWORD *, BINDINFO *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE OnDataAvailable(DWORD, DWORD, FORMATETC *, STGMEDIUM *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE OnObjectAvailable(REFIID, IUnknown *) override { return E_NOTIMPL; }
  } cb(progress_cb);

  std::wstring wurl(url.begin(), url.end());
  std::wstring wtmp(tmp_path.wstring());
  HRESULT hr = URLDownloadToFileW(nullptr, wurl.c_str(), wtmp.c_str(), 0, &cb);
  if (FAILED(hr) || cb.aborted) {
    std::filesystem::remove(tmp_path);
    return false;
  }
#else
  // On non-Windows platforms, cpp-httplib handles the HTTPS download stream.
  httplib::Client cli("https://huggingface.co");
  cli.set_follow_location(true);
  cli.set_read_timeout(std::chrono::hours(1));

  std::ofstream ofs(tmp_path, std::ios::binary);
  if (!ofs) { return false; }

  auto res = cli.Get(url,
    [&](const char *data, size_t len) {
      ofs.write(data, len);
      return ofs.good();
    },
    [&, last_pct = -1](size_t current, size_t total) mutable {
      int pct = total ? (int)(current * 100 / total) : 0;
      if (pct == last_pct) return true;
      last_pct = pct;
      return progress_cb(pct);
    });

  ofs.close();

  if (!res || res->status != 200) {
    std::filesystem::remove(tmp_path);
    return false;
  }
#endif

  std::filesystem::rename(tmp_path, path);
  return true;
}

// -------------------------------------------------------------------------
// Server
// -------------------------------------------------------------------------

httplib::Server svr;

int main() {
  // Create the model storage directory
  auto models_dir = get_models_dir();
  std::filesystem::create_directories(models_dir);

  // Automatically download the default model if not yet present
  std::string selected_model = MODELS[0].filename;
  auto path = models_dir / selected_model;
  if (!std::filesystem::exists(path)) {
    std::cout << "Downloading " << selected_model << "..." << std::endl;
    if (!download_model(MODELS[0], [](int pct) {
          std::cout << "\r" << pct << "%" << std::flush;
          return true;
        })) {
      std::cerr << "\nFailed to download model." << std::endl;
      return 1;
    }
    std::cout << std::endl;
  }
  auto llm = llamalib::Llama{path.string()};
  std::mutex llm_mutex; // Serialize access because model swaps and inference share the same instance.

  // Set a long timeout since LLM inference takes time (default is 5 seconds)
  svr.set_read_timeout(300);
  svr.set_write_timeout(300);

  svr.set_logger([](const auto &req, const auto &res) {
    std::cout << req.method << " " << req.path << " -> " << res.status
              << std::endl;
  });

  svr.Get("/health", [](const httplib::Request &, httplib::Response &res) {
    set_common_security_headers(res);
    res.set_content(json{{"status", "ok"}}.dump(), kJsonContentType);
  });

  // --- Chat streaming endpoint ---------------------------------------------

  svr.Post("/chat/stream",
           [&](const httplib::Request &req, httplib::Response &res) {
    json input;
    if (!parse_json_body_or_400(req, res, input)) {
      return;
    }

    std::vector<llamalib::Message> messages;
    if (!parse_messages_or_400(input, res, messages)) {
      return;
    }

    set_common_security_headers(res);
    res.set_chunked_content_provider(
        kSseContentType,
        [&, messages](size_t, httplib::DataSink &sink) {
          std::lock_guard<std::mutex> lock(llm_mutex);
          try {
            // Keep a consistent SSE wire format so frontend parsing stays simple.
            llm.chat(messages, [&](std::string_view token) {
              write_sse_token(sink, token);
              return sink.os.good();
            });
            write_sse_done(sink);
          } catch (const std::exception &e) {
            std::cerr << "chat stream error: " << e.what() << std::endl;
            write_sse_error(sink, "Internal server error");
          }
          sink.done();
          return true;
        });
  });

  // --- Model list (Chapter 4) ----------------------------------------------

  svr.Get("/models",
          [&](const httplib::Request &, httplib::Response &res) {
    auto models_dir = get_models_dir();
    auto arr = json::array();
    for (const auto &m : MODELS) {
      auto path = models_dir / m.filename;
      arr.push_back({
        {"name",       m.name},
        {"params",     m.params},
        {"size",       m.size},
        {"downloaded", std::filesystem::exists(path)},
        {"selected",   m.filename == selected_model},
      });
    }
    set_common_security_headers(res);
    res.set_content(json{{"models", arr}}.dump(), kJsonContentType);
  });

  // --- Model selection (Chapter 4) -----------------------------------------

  svr.Post("/models/select",
           [&](const httplib::Request &req, httplib::Response &res) {
    json input;
    if (!parse_json_body_or_400(req, res, input) || !input.contains("model") ||
        !input["model"].is_string()) {
      set_common_security_headers(res);
      res.status = 400;
      res.set_content(json{{"error", "'model' is required"}}.dump(), kJsonContentType);
      return;
    }

    auto name = input["model"].get<std::string>();

    auto it = std::find_if(MODELS.begin(), MODELS.end(),
      [&](const ModelInfo &m) { return m.name == name; });

    if (it == MODELS.end()) {
      set_common_security_headers(res);
      res.status = 404;
      res.set_content(json{{"error", "Unknown model"}}.dump(),
                      kJsonContentType);
      return;
    }

    const auto &model = *it;

    // Always respond with SSE (same format whether already downloaded or not)
    set_common_security_headers(res);
    res.set_chunked_content_provider(
      kSseContentType,
        [&, model](size_t, httplib::DataSink &sink) {
          // SSE event sending helper
          auto send = [&](const json &event) {
            sink.os << "data: " << event.dump() << "\n\n";
          };

          // Download if not yet present (report progress via SSE)
          auto path = get_models_dir() / model.filename;
          if (!std::filesystem::exists(path)) {
            bool ok = download_model(model, [&](int pct) {
              send({{"status", "downloading"}, {"progress", pct}});
              return sink.os.good(); // Abort download on client disconnect
            });
            if (!ok) {
              send({{"status", "error"}, {"message", "Download failed"}});
              sink.done();
              return true;
            }
          }

          // Load and switch to the model
          send({{"status", "loading"}});
          {
            std::lock_guard<std::mutex> lock(llm_mutex);
            llm = llamalib::Llama{path.string()};
            selected_model = model.filename;
          }

          send({{"status", "ready"}});
          sink.done();
          return true;
        });
  });

  // Serve embedded static files (HTML/CSS/JS baked into the binary)
  httplib::mount(svr, Web::FS);

  // Bind to a random available port (avoids conflicts if launched multiple times)
  auto port = svr.bind_to_any_port("127.0.0.1");
  // Keep the HTTP server off the UI thread so the native webview stays responsive.
  std::thread server_thread([&]() { svr.listen_after_bind(); });

  std::cout << "Listening on http://127.0.0.1:" << port << std::endl;

  // Open a native desktop window via webview
  webview::webview w(false, nullptr);
  w.set_title("webview-llamacpp-app");
  w.set_size(1024, 768, WEBVIEW_HINT_NONE);
#ifdef _WIN32
  apply_windows_icons(w);
#endif
#ifdef __linux__
  apply_linux_icon(w);
#endif
  w.navigate("http://127.0.0.1:" + std::to_string(port));
  w.run(); // Blocks until the window is closed

  // Clean shutdown
  svr.stop();
  server_thread.join();
}
