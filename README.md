# t4lk

Push-to-talk dictation for Linux. Hold a key, speak English or German, and the text appears in the window you are typing in, while you talk. It runs on your own NVIDIA GPU and works without the internet.

Written in C++ and CUDA, for desktops with X11.

## Features

- **Live text:** words appear while you speak, typed as real key presses, so it works in editors, browsers and terminals.
- **Hands-free sending:** end with "send", "submit" or "transmit" (German: "senden", "absenden", "übermitteln") and t4lk presses Enter for you.
- **Three speech models:** Nemotron 3.5 ASR, Parakeet TDT 0.6B v3 and Whisper large-v3-turbo. Choose one in Settings.
- **Several triggers:** a keyboard shortcut, a mouse button, or the microphone button of an EPOS IMPACT 60 headset.
- **MCP server:** AI command line tools can check and configure t4lk, but never listen or read what you said.

## Install

You need an NVIDIA GPU with CUDA, GCC 12, CMake 3.25 or newer, git, curl, libxapp, and the development files of GTK 3, X11, XInput, XTest and PulseAudio.

```bash
git clone https://github.com/v0xlcom/t4lk.git
cd t4lk
tools/build.sh        # about 10 minutes the first time
tools/get-models.sh   # downloads about 4.5 GB
```

`tools/build.sh` compiles for RTX 20 cards. For another GPU, change `CMAKE_CUDA_ARCHITECTURES=75` in it first, for example to `86` for RTX 30 or `89` for RTX 40.

Add t4lk to the application menu:

```bash
sed "s|@FOLDER@|$PWD|" data/t4lk.desktop > ~/.local/share/applications/t4lk.desktop
```

Only for the headset button:

```bash
sudo install -m644 udev/70-t4lk-headset.rules /etc/udev/rules.d/
sudo udevadm control --reload
sudo udevadm trigger --subsystem-match=hidraw
```

## Use

1. Start **t4lk** from the menu. Its icon appears in the taskbar.
2. Hold **Ctrl+`** (the key under Esc) and speak.
3. Let go to stop.

| Icon | Meaning |
| --- | --- |
| White, crossed out | Microphone off |
| Blinking magenta | Listening |
| Blinking grey | Loading the model |
| Yellow | A problem; hover over it to read more |

Click the icon for Settings: model, language, keys, mouse, headset and microphone.

## MCP server

```bash
claude mcp add --scope user t4lk_mcp -- "$PWD/build/app/t4lk-mcp"
```

## Privacy

- The microphone is used for dictation only while you hold the key or have switched it on with the button.
- After the start, the Linux kernel blocks internet access for t4lk, and writing files outside its settings folder. If this lock cannot be set, t4lk does not start.
- Speech and text stay in memory. There is no history and no log of what you said.
- The program you dictate into may still save the text.

## License

t4lk is free software under the [GNU Lesser General Public License v2.1](LICENSE).

It builds on [parakeet.cpp](https://github.com/mudler/parakeet.cpp) (MIT) and [whisper.cpp](https://github.com/ggml-org/whisper.cpp) (MIT). The models have their own licenses: Nemotron 3.5 ASR (OpenMDW-1.1), Parakeet TDT 0.6B v3 (CC-BY-4.0), Whisper large-v3-turbo (MIT).
