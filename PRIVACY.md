# Privacy

Arong Study IME (阿龍学习输入法) processes keystrokes, pinyin segmentation, candidate ranking, and CET-4/6 vocabulary lookup **locally on your machine** on both Windows and Linux/Omarchy.

Every statement below is verifiable directly against this repository. Where a default matters, the exact file and key that set it are named.

---

## Default Offline Posture (Explicit Opt-In)

On a fresh install of **both** the Windows edition and the Linux/Omarchy edition, **no typed text leaves your device**:

- **Windows**: `[general] sentence_translation` defaults to `false` in `installer/default_config/config.default.toml`, `server/assets/config/config.toml`, and `server/src/config/ime_config.cpp`. `[general] candidate_translations` also defaults to `false`.
- **Linux / Omarchy (`fcitx5-arong-study`)**: `Config::sentence_translation` defaults to `false` in `omarchy/src/core/config.h`.

Until you explicitly opt in and configure an OpenAI-compatible endpoint + model, the input method operates strictly as a local Chinese Pinyin IME.

---

## Network Features (All Opt-In)

### 1. Sentence Translation (Windows & Linux / Omarchy)

- **Default**: **Off** (`sentence_translation = false`).
- **Target endpoint**: Only the OpenAI-compatible Chat Completions endpoint you explicitly configure (e.g., a local loopback/LAN server such as `http://127.0.0.1:8317/v1` or a remote HTTPS provider such as OpenAI, DeepSeek, SiliconFlow, Groq, or a custom HTTPS endpoint).
- **Transport security**: Public remote endpoints **must use `https://`**. Plaintext `http://` is permitted only for direct local/LAN/Tailscale hosts (`127.0.0.1`, `localhost`, `::1`, RFC 1918 private networks, RFC 6598/Tailscale, `.local`/`.lan`/`.internal`/`.ts.net`, or single-label local hostnames) and is rejected for public remote hosts.
- **What is sent**: Only the **committed/selected Chinese clause text** and the **active system prompt**.
- **What is never sent**: Raw keystrokes, uncommitted pinyin buffers, password/sensitive fields (automatically suppressed when the host reports a password/sensitive input context), surrounding document text, user dictionaries, or learned frequencies.
- **Caching & logging**: Translations are held only in a bounded in-memory LRU cache (`128` entries / `256 KiB` on Linux; bounded cache on Windows) and are never written to logs or disk. API keys and `Bearer` tokens are never printed in logs, diagnostics, or error dialogs.

### 2. Optional Candidate Word Gloss Translation (Windows Only)

- **Default**: **Off** (`candidate_translations = false`).
- **What is sent**: Only candidate words that cannot be glossed by the local dictionary, sent to the same user-configured OpenAI-compatible endpoint.

### 3. Manual Model Discovery & Connection Test (Settings App / CLI)

- **Trigger**: Runs **only** when you explicitly click **Fetch Models** (`/models`) or **Test Connection** (`/chat/completions`) in the settings app or run `arong-studyctl --test-api` / `--config`. There are no background or scheduled network probes.

### 4. Manual Update Check (Windows Settings → About)

- **Trigger**: Runs **only** when you click **Check for Updates**, fetching public release metadata from GitHub. There is no background or scheduled update check.

---

## No Telemetry & No Cloud Candidates

Arong Study IME contains **no telemetry, analytics, crash reporting, usage metrics, or cloud candidate services** (Google input tools, third-party candidate routers, Tencent TMT, and cloud voice upload are not present in this repository).

---

## Local Data & Credential Protection

### Linux / Omarchy (`fcitx5-arong-study`)
- **Configuration & API key**: Stored at `~/.config/arong-study-ime/config.toml`, written atomically with owner-only permissions (`0600`). You may also supply `ARONG_API_KEY` via environment variable instead of storing it on disk.
- **User dictionary & history**: Stored locally under `~/.local/share/arong-study-ime/` (`user.dict`, `user.history`).
- **CET-4/6 vocabulary**: Read-only memory-mapped binary table (`cet.bin`) installed under `/usr/share/arong-study-ime/` (zero network access).
- **State & backups**: Fcitx5 rollback backups live under `~/.local/state/community.arong-study-ime/backups/`.

### Windows (`ArongStudyIme`)
- **Configuration & credentials**: Stored in `%LOCALAPPDATA%\ArongStudyIme\config.toml`. API tokens are encrypted at rest with **Windows DPAPI** (`server/src/config/credential_protection.cpp`) scoped to the current Windows user account.
- **User dictionary**: Learned frequencies and user words live locally in `%LOCALAPPDATA%\ArongStudyIme\msime_user.db`.
- **Diagnostic logs**: Disabled by default (`diagnostic_log = false`, `tsf_diagnostic_log = false`). When enabled, logs under `%LOCALAPPDATA%\ArongStudyIme\log\` record lifecycle and error states only, never typed content or API keys.

---

## General & Reporting

Arong Study IME does not sell or share personal data and does not require an account. If any future change introduces a new network-backed capability, this document and the in-app privacy disclosures must be updated before that change ships.

Security or privacy concerns should be reported privately via the repository's security advisory channel.
