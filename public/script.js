const inputText = document.getElementById("input-text");
const sendBtn = document.getElementById("send-btn");
const inputForm = document.getElementById("input-form");
const messagesEl = document.getElementById("messages");
const modelSelect = document.getElementById("model-select");
const modelApplyBtn = document.getElementById("model-apply-btn");
const dialog = document.getElementById("download-dialog");
const progressBar = document.getElementById("download-progress");
const downloadStatus = document.getElementById("download-status");
const downloadCancel = document.getElementById("download-cancel");

// Conversation state is kept client-side and sent back on each turn.
const history = [];

let chatAbortController = null;
let modelAbortController = null;

function addBubble(role, text) {
  const bubble = document.createElement("div");
  bubble.className = `bubble ${role}`;
  bubble.textContent = text;
  messagesEl.appendChild(bubble);
  messagesEl.scrollTop = messagesEl.scrollHeight;
  return bubble;
}

function setComposerBusy(isBusy) {
  sendBtn.disabled = isBusy;
  inputText.disabled = isBusy;
}

function setModelBusy(isBusy) {
  modelApplyBtn.disabled = isBusy;
  modelSelect.disabled = isBusy;
}

// Load model metadata once so the selector reflects what is already downloaded.
async function loadModels() {
  const response = await fetch("/models");
  if (!response.ok) {
    throw new Error(`Failed to load models: HTTP ${response.status}`);
  }

  const { models } = await response.json();
  modelSelect.innerHTML = "";

  for (const model of models) {
    const option = document.createElement("option");
    option.value = model.name;
    option.textContent = model.downloaded
      ? `${model.name} (${model.params})`
      : `${model.name} (${model.params}) ⬇`;
    option.selected = model.selected;
    modelSelect.appendChild(option);
  }
}

async function bootstrapModels() {
  try {
    await loadModels();
  } catch (error) {
    addBubble("assistant", `Error: ${error.message}`);
  }
}

// Submit the full chat history and stream the assistant reply token by token.
async function sendMessage() {
  const text = inputText.value.trim();
  if (!text || sendBtn.disabled) {
    return;
  }

  inputText.value = "";
  inputText.style.height = "auto";

  history.push({ role: "user", content: text });
  addBubble("user", text);

  const assistantBubble = addBubble("assistant", "");
  assistantBubble.classList.add("streaming");
  setComposerBusy(true);

  if (chatAbortController) {
    chatAbortController.abort();
  }

  chatAbortController = new AbortController();
  const { signal } = chatAbortController;
  let reply = "";

  try {
    const response = await fetch("/chat/stream", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ messages: history }),
      signal,
    });

    if (!response.ok) {
      const errorBody = await response.json();
      throw new Error(errorBody.error || `HTTP ${response.status}`);
    }

    const reader = response.body.getReader();
    const decoder = new TextDecoder();
    let buffer = "";

    while (true) {
      const { done, value } = await reader.read();
      if (done) {
        break;
      }

      buffer += decoder.decode(value, { stream: true });
      const lines = buffer.split("\n");
      buffer = lines.pop() || "";

      // SSE events can be split across chunks, so parse only completed lines.
      for (const line of lines) {
        if (!line.startsWith("data: ")) {
          continue;
        }

        const data = line.slice(6);
        if (data === "[DONE]") {
          history.push({ role: "assistant", content: reply });
          return;
        }

        const parsed = JSON.parse(data);
        if (parsed && parsed.error) {
          throw new Error(parsed.error);
        }

        reply += parsed;
        assistantBubble.textContent = reply;
        messagesEl.scrollTop = messagesEl.scrollHeight;
      }
    }

    history.push({ role: "assistant", content: reply });
  } catch (error) {
    if (error.name === "AbortError") {
      assistantBubble.remove();
      return;
    }

    assistantBubble.textContent = `Error: ${error.message}`;
  } finally {
    assistantBubble.classList.remove("streaming");
    setComposerBusy(false);
    inputText.focus();
  }
}

// Model selection uses the same SSE pattern so downloads and loads can report progress.
async function applySelectedModel() {
  const name = modelSelect.value;
  if (!name) {
    return;
  }

  setComposerBusy(true);
  setModelBusy(true);

  if (modelAbortController) {
    modelAbortController.abort();
  }

  modelAbortController = new AbortController();
  const { signal } = modelAbortController;

  try {
    const response = await fetch("/models/select", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ model: name }),
      signal,
    });

    if (!response.ok) {
      const errorBody = await response.json();
      throw new Error(errorBody.error || `HTTP ${response.status}`);
    }

    const reader = response.body.getReader();
    const decoder = new TextDecoder();
    let buffer = "";

    while (true) {
      const { done, value } = await reader.read();
      if (done) {
        break;
      }

      buffer += decoder.decode(value, { stream: true });
      const lines = buffer.split("\n");
      buffer = lines.pop() || "";

      for (const line of lines) {
        if (!line.startsWith("data: ")) {
          continue;
        }

        const event = JSON.parse(line.slice(6));
        switch (event.status) {
          case "downloading":
            if (!dialog.open) {
              dialog.showModal();
            }
            progressBar.value = event.progress;
            downloadStatus.textContent = `${event.progress}%`;
            break;
          case "loading":
            progressBar.removeAttribute("value");
            downloadStatus.textContent = "Loading model...";
            break;
          case "ready":
            if (dialog.open) {
              dialog.close();
            }
            history.length = 0;
            messagesEl.innerHTML = "";
            break;
          case "error":
            throw new Error(event.message || "Model selection failed");
        }
      }
    }

    await loadModels();
  } catch (error) {
    if (error.name === "AbortError") {
      await loadModels();
    } else {
      if (dialog.open) {
        dialog.close();
      }
      addBubble("assistant", `Error: ${error.message}`);
    }
  } finally {
    if (dialog.open) {
      dialog.close();
    }
    setComposerBusy(false);
    setModelBusy(false);
    modelAbortController = null;
  }
}

inputForm.addEventListener("submit", (event) => {
  event.preventDefault();
  sendMessage();
});

inputText.addEventListener("keydown", (event) => {
  if (event.key === "Enter" && !event.shiftKey) {
    event.preventDefault();
    sendMessage();
  }
});

// Keep the composer compact until content requires a taller input box.
inputText.addEventListener("input", () => {
  inputText.style.height = "auto";
  inputText.style.height = `${inputText.scrollHeight}px`;
});

downloadCancel.addEventListener("click", () => {
  if (modelAbortController) {
    modelAbortController.abort();
  }
});

modelApplyBtn.addEventListener("click", applySelectedModel);

bootstrapModels();
