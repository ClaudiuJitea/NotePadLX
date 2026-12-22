# NppAIAssistant for NotePadLX

A port of [NppAIAssistant](https://github.com/pingqLIN/NppAIAssistant) 0.3.0.0 by pingqLIN (GPL-3.0): an AI
workspace docked beside the editor. It talks to OpenAI, Google Gemini, Anthropic Claude, OpenRouter, LM Studio or
up to two OpenAI-compatible services, and every prompt can be previewed and edited before it is sent.

## Menu

- **Open workspace**: shows or hides the Workbench panel.
- **New conversation**, **Branch conversation**, **Previous conversation**, **Next conversation**: local
  conversations, kept in memory for the session.
- **Edit prompt...**, **Edit context templates...**, **Settings...**: the Settings dialog, opened at the Prompt tab,
  the Right-click tab or the Providers tab.
- **Help / About**, **GitHub project**.

## Workbench panel

Provider and model, prompt profile and reply format, conversation buttons, text size (A-/A+), reasoning effort,
temperature and Top-P (only where the model supports them), a request status line, the chat (rendered Markdown and
JSON, or the raw reply), the replies with **Insert reply**, the input with **Send** (Enter, or Ctrl+Enter when set),
**Preview** (the prompt composer before sending), **Attach active document** (the current buffer, up to 256 KiB),
and where the reply goes: the chat, the cursor, the selection or a new document. The **Menu** button lists the plugin
commands and the **Connection Log**, which shows connection metadata for the session only.

## Editor context menu

Right-click a selection while holding the modifier set in Settings (Ctrl by default; Shift, Alt, Ctrl+Shift or
disabled): Explain, Refactor, Add Comments and Fix (the last three replace the selection), plus the enabled custom
templates from the Right-click tab.

## Network and privacy

Requests go only to the provider you choose, and only when you send a prompt, list models or test a connection.
When Settings opens, it looks for models at the LM Studio address (by default on this computer only), as upstream does.
Services that are not on this computer must be confirmed before their first use. There is no telemetry.

## Settings

- `<plugins config dir>/NppAIAssistant.ini`: section `[Settings]`, the same keys and value escaping as upstream.
  `$NPPAI_CONFIG_DIR` overrides the directory, as upstream.
- API keys are never written to the ini file. They go to the desktop keyring (libsecret, schema
  `org.notepadlx.NppAIAssistant`) when one is running. Otherwise they go to
  `<plugins config dir>/NppAIAssistant/keys/<name>.key`, a file only you can read.
  `$NPPAI_SECURE_STORAGE_ROOT` isolates them for tests, as upstream.
- Prompt groups (`*.npprompt`) live in `<plugins config dir>/PromptGroups`.

## Not ported

GitHub Copilot sign-in (upstream disables it) and the toolbar icon.
