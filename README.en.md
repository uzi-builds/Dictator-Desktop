<p align="center">
  <img src="docs/assets/dictator-banner.png" width="1120" alt="Dictator">
</p>

<p align="center">
  <strong>Chat, code and notes in one Windows app.</strong><br>
  <a href="https://dictatorx.xyz/">Download for Windows x64</a> ·
  <a href="docs/development.md">Build &amp; tests (RU)</a> ·
  <a href="CHANGELOG.md">Release notes (RU)</a> ·
  <a href="README.md" lang="ru">Русский</a>
</p>

## Get started

Download **Dictator-Setup.exe** from [the Dictator website](https://dictatorx.xyz/) and run it on Windows 10 or 11 x64. To try UltraCode, start in guest mode. Provider limits apply to the bundled OpenCode Free option.

| Mode | Try this |
| :--- | :--- |
| **Dictator** | Attach a document, ask a model about it and save the answer. |
| **UltraCode** | Link a local repository, review the context of a request and ask an agent to work on files. |
| **Obsidian Prism** | Open Markdown notes and use them as context for a model. |

### Your first UltraCode task

Type `/windows` in an empty chat without attachments. In the **Create folder and files** card, choose **Documents**, name a new folder and select **+ Add file**. Name the file `plan.md`, enter some text and check the path before confirming. This example does not need a connected model.

**Full Access does not grant drive permission.** Use `/disk` to choose a drive. You can allow the current model to create new `.txt` and `.md` files in permitted directories for up to 30 minutes. Replacing files, moving them to recovery and launching applications still require confirmation. Use `/disk` to revoke access.

## Build from source

Open PowerShell 7 in the root of a fresh checkout. Install Visual Studio 2022 with the x64 C++ tools and Windows SDK, Node.js 22.13+ and npm.

```powershell
npm ci
.\build.ps1 -RebuildStyles
node tests/login-singleflight.cjs
```

Run `dist/Dictator.exe` with `dist/WebView2Loader.dll` beside it. The interface requires the WebView2 Runtime. See the [development guide (RU)](docs/development.md) for the source map and test commands.

---

[Contributing (RU)](CONTRIBUTING.md) · [Security (RU)](SECURITY.md) · [Third-party notices](licenses/)
