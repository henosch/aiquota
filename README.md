# aiquota

**English** | [Deutsch](README.de.md)

Shows how much of your AI subscriptions you have used, what is left and when the limits reset. It covers Claude, ChatGPT (Codex), Gemini (Antigravity), Hermes and Kimi, as a command-line tool and as a native macOS app.

You don't need API keys: aiquota uses the logins of the CLIs already installed on your machine. The program output and the app are in German.

```
Claude
  Tarif: pro
  Sitzung (5 Stunden)               [####################] 100.0 / 100 % verbraucht,   0.0 % uebrig
                                    LIMIT ERREICHT, wieder frei: 30.12.2026 23:59 (in 19h 36m)
  Woche (alle Modelle)              [#########-----------]  49.0 / 100 % verbraucht,  51.0 % uebrig
                                    Reset: 02.01.2027 11:00 (in 3d 6h)
```

*Sample output from the test data.*

## Requirements

- **CLI:** macOS or Linux, a C compiler and `make`. Hermes and Kimi also need `curl`.
- **App:** Apple Silicon, macOS 12 or later. Building it needs Xcode or the Command Line Tools (`xcode-select --install`).
- **Tests:** `python3`

Each service you want to query needs its CLI installed and logged in on the same machine:

| Service | CLI | Login |
|---|---|---|
| Claude | `claude` | start it once and sign in |
| ChatGPT | `codex` | `codex login` |
| Gemini | `agy` 1.5.22 or later | `agy login` |
| Hermes | `hermes` | `hermes auth` |
| Kimi | `kimi` | `kimi login` |

## Build

```sh
git clone git@github.com:henosch/aiquota.git
cd aiquota
./build.sh           # CLI and app (CLI only on Linux)
./build.sh cli       # CLI only
./build.sh app       # app only
./build.sh --test    # build, then test against mock CLIs, no real accounts needed
```

To cross-compile a static Linux ARM64 binary, run `make arm64` (needs `gcc-aarch64-linux-gnu`).

## Usage

```sh
./aiquota                      # query all enabled services
./aiquota -n                   # no colours, e.g. when writing to a file
./aiquota -c my.conf           # use another config file
./aiquota -d                   # also print raw data from Gemini and Hermes
open build/AIQuota.app         # macOS app
```

Exit codes: `0` all services answered, `1` at least one service failed, `2` config error.

The app is signed ad hoc and not notarized, so it is meant for the Mac you build it on.

## Configuration

The CLI uses the file given with `-c`, then `aiquota.conf` next to the program, then `~/.config/aiquota.conf`. A config in the current directory is ignored on purpose, because it decides which programs get started.

```ini
timeout = 45

[claude]
enabled = yes
command = claude

[gemini]
enabled = yes
command = agy
plan = Google AI Pro

[kimi]
enabled = no
```

| Key | Meaning |
|---|---|
| `timeout` | seconds each service may take (1 to 600) |
| `enabled` | `yes` or `no` |
| `command` | program to run, with path if needed. `ssh myhost claude` also works, but not for Kimi |
| `home` | login folder, e.g. for a second account |
| `plan` | plan name to show for Gemini, because `agy` doesn't report one. Set it to your own plan |
| `provider`, `auth_file` | Hermes only: model provider and login file |

The app reads the copy of `aiquota.conf` inside its bundle. To change it, edit the file in the project and run `./build.sh app` again. Editing it inside the bundle breaks the signature.

## Security

- The config holds no passwords or API keys.
- aiquota never refreshes tokens itself. That stays with the official CLIs.
- Tokens for Hermes and Kimi are passed to `curl` over stdin, so they don't show up in the process list.

## Limitations

- Most subscriptions only report percentages, not token counts. aiquota doesn't estimate what a provider doesn't report.
- It depends on the output of the CLIs, so a CLI update can break a query.

This is a private project, not affiliated with any of the providers.

## Tags

#ai #claude #chatgpt #codex #gemini #antigravity #hermes #kimi #quota #usage #ratelimit #cli #c #swift #swiftui #macos #applesilicon #linux #arm64

## License

[MIT](LICENSE)
