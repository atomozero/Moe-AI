# Moe-AI

> *Your Haiku desktop mascot just got smarter.*

AI-powered desktop mascot for Haiku OS. Chat with Claude, control your system, hear responses spoken aloud.

Fork of [Moe](https://github.com/HaikuArchives/Moe), a classic BeOS window sitter originally created by Okada Jun in 2001. Moe-AI extends it with AI chat, text-to-speech, and system control capabilities.

![Moe-AI Screenshot](documentation/img/sc1.png)

---

## What is Moe-AI?

Moe-AI is a cute mascot that lives on your active window. But unlike the original Moe, this one can **talk back**. Double-click the mascot and a speech bubble appears where you can chat with an AI assistant powered by Claude. Moe can answer questions, help with tasks, and even control your Haiku system.

### Key Features

| Feature | Description |
|---------|-------------|
| Speech Bubble Chat | Double-click the mascot to chat. Minimal, clean UI |
| Claude AI | Sonnet 5.5, Opus 5.5, or Haiku 5.5 models; screenshots from Pippo are sent as images |
| System Control | Launch apps, manage files, query system info via [Pippo MCP](https://github.com/atomozero/pippo) |
| Text-to-Speech | Piper neural voices (natural) or espeak (fast) |
| Smart Positioning | Bubble positions itself around the mascot automatically |
| Conversation Memory | History persists across sessions |
| Context Awareness | Moe knows which app you're currently using |
| Multiple Mascots | 5 included mascots, or use your own images |

---

## Quick Start

### 1. Build

```bash
cd source
make -j4
```

> **Requirements:** Haiku OS, development headers for `netservices2`, `libnetwork`, `libbnetapi`, `libtracker`

### 2. Run

```bash
source/objects.x86_64-cc13-release/Moe-AI mascots/moe.png
```

### 3. Set up AI

1. Get an API key from [console.anthropic.com](https://console.anthropic.com)
2. Right-click mascot > **Settings** > **AI** tab
3. Paste key, click **Save**
4. **Double-click** the mascot to chat!

---

## Text-to-Speech (optional)

Moe can read responses aloud. Two engines are available:

| Engine | Quality | Speed | Install |
|--------|---------|-------|---------|
| **espeak** | Robotic | Instant | `pkgman install espeak` |
| **Piper** | Natural | ~6s/sentence | `pkgman install pipertts espeak` |

For Piper, download a voice model:

```bash
mkdir -p ~/config/non-packaged/data/pipertts/models/
cd ~/config/non-packaged/data/pipertts/models/
wget https://huggingface.co/gyroing/PiperTTS-NCNN-Models/resolve/main/it_IT-dii.zip
unzip it_IT-dii.zip
```

Enable in **Settings** > **Voice** tab. Language is detected automatically from the AI response.

---

## Usage

| Action | How |
|--------|-----|
| Chat with Moe | Double-click mascot |
| Close bubble | Escape, or wait 30s |
| Open settings | Right-click > Settings |
| Change mascot | Settings > Mascot > Change mascot |
| Close mascot | Right-click > Close |
| Quit all | Right-click > Quit |

---

## Hands-free voice assistant

Moe can be used without hands: say the wake word, then the request.
Moe hears it, looks at the screen (through Pippo) and answers aloud; if
you allow it, she also clicks, types and opens programs for you. The
model is Google Gemini, or a local Ollama server on your own network.

| Say | What Moe does |
|-----|---------------|
| "Moe, what time is it?" / "what is on the screen?" | Answers aloud |
| "Moe, open the browser" / "press Send" | Does it; asks first for anything that deletes, sends, pays or closes |
| "Moe, write hello to everyone, then press Enter" | Clicks, types and presses keys in one go |
| "Moe, remind me in 20 minutes to take the medicine" | A reminder, said aloud when due |
| "Moe, remember that I prefer short answers" | Keeps it, and tells the model with every question |
| "Moe, remember that in StyledEdit I save letters as plain text" | A note told only while that program is in front |
| "Moe, forget what you remember about StyledEdit" | Removes it |
| "Moe, save what you just did as *mail*" | Saves the last steps as a routine |
| "Moe, do *mail*" | Does the routine again, finding each button by its name |
| "Moe, check yourself" | Says whether the microphone, Pippo, the model and the voice work |

### Safety

- A command that deletes, sends, pays, logs in, quits or closes is done
  only after a spoken yes, also when the model gives a point on the
  screen rather than a button; the question expires after 30 seconds,
  and the button is checked again at the yes.
- The same action is not repeated more than three times in a row.
- Moe never clicks on her own windows, and tells the model where they
  are in the screenshot.
- After a click Moe checks, with no model, whether the screen around it
  changed, and tells the model when it did not.
- A routine stops when a button is missing, is there twice, or would
  delete or send something.

### Privacy

- The screen goes only to Gemini or to a model server on this computer
  or the home network (127/8, 10/8, 172.16/12, 192.168/16, link-local);
  other addresses are refused.
- Gemini never gets the clipboard or the Wi-Fi network name.
- Passwords, PINs, IBANs and long numbers are never remembered, and a
  question that contains one is not kept in the conversation.
- What Moe remembers and the routines are in `~/config/settings/Moe-AI/`
  (`memory`, `routines`), readable by you only.
- API keys are hidden in the log, and requests that carry them follow
  no redirects.

### Voice

Gemini's voices are used while the daily quota lasts; then Moe speaks
with [eSpeak NG](https://github.com/espeak-ng/espeak-ng) if it is
installed in `~/config/non-packaged/bin/`.

### Tests

See [tests/README.md](tests/README.md): unit tests that need no network,
and a replay of recorded voice questions against the real model.

---

## Included Mascots

Five ready-to-use mascot images in `mascots/`:

| Image | Name | Author |
|-------|------|--------|
| moe.png | Moe | Yu-Ki |
| kano.png | Kano | BeBits community |
| SleepyQuatre.png | Sleepy Quatre | BeBits community |
| toheartserika.png | ToHeart Serika | BeBits community |
| yuno.png | Yuno | BeBits community |

You can use any PNG image as a mascot. Transparent backgrounds work best.

---

## Settings Reference

### AI
| Setting | Description | Default |
|---------|-------------|---------|
| API Key | Claude API key | *(none)* |
| Model | Claude model to use | Sonnet 5.5 |
| MCP URL | Pippo MCP server | `http://127.0.0.1:2607/mcp` |
| System prompt | Moe's personality | Built-in prompt |

### Mascot
| Setting | Description |
|---------|-------------|
| Change mascot | Pick a new mascot image |
| Wink | Eye blink interval |
| Polling | Window tracking speed |
| Redraw | Rendering speed |
| Debug frame | Show window boundaries |

### Voice
| Setting | Description | Default |
|---------|-------------|---------|
| Read responses aloud | Enable TTS | Off |
| Voice | espeak or Piper model | espeak |
| Speed | Speech rate | Normal |

All settings are stored in `~/config/settings/Moe-AI/`.

---

## Architecture

```
                    +------------------+
                    |  MoeBubbleWindow |  Speech bubble UI
                    +--------+---------+
                             |
                    +--------v---------+
  Double-click ---->|  MoeClaudeClient |  BLooper (async thread)
                    +--------+---------+
                             |
              +--------------+--------------+
              |              |              |
     +--------v---+  +------v------+  +----v-----+
     | Claude API |  | Pippo MCP   |  | PiperTTS |
     | (HTTPS)    |  | (JSON-RPC)  |  | (local)  |
     +------------+  +-------------+  +----------+
```

| Component | Role |
|-----------|------|
| **MoeBubbleWindow** | Speech bubble UI, TTS playback, auto-positioning |
| **MoeClaudeClient** | API calls, tool loop, conversation history |
| **MoeJsonHelper** | Lightweight JSON parser for API responses |
| **MoeSettingsWindow** | Tabbed settings UI (AI, Mascot, Voice) |
| **MoeActiveWindowWatcher** | Tracks active window for context awareness |
| **MoeMascot** | Mascot rendering, double-click detection |

---

## Credits

| Who | What | When |
|-----|------|------|
| **Okada Jun** (Yun) | Original Moe programming | 2001 |
| **Yu-Ki** | Original mascot illustration | 2001 |
| **Cafeina** | Haiku OS port | 2021 |
| **atomozero** | AI chat, TTS, settings, bubble UI | 2026 |

---

## License

GNU General Public License v2 or later.

Based on [Moe](https://github.com/HaikuArchives/Moe) by Kamnagi Software. See [full license text](documentation/en/gpl.html).
