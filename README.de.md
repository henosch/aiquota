# aiquota

[English](README.md) | **Deutsch**

Zeigt, wie viel von deinen KI-Abos verbraucht ist, was noch übrig ist und wann die Limits zurückgesetzt werden. Unterstützt werden Claude, ChatGPT (Codex), Gemini (Antigravity), Hermes und Kimi, als Kommandozeilenprogramm und als native macOS-App.

API-Keys brauchst du nicht: aiquota nutzt die Logins der CLIs, die auf deinem Rechner schon installiert sind.

```
Claude
  Tarif: pro
  Sitzung (5 Stunden)               [####################] 100.0 / 100 % verbraucht,   0.0 % uebrig
                                    LIMIT ERREICHT, wieder frei: 30.12.2026 23:59 (in 19h 36m)
  Woche (alle Modelle)              [#########-----------]  49.0 / 100 % verbraucht,  51.0 % uebrig
                                    Reset: 02.01.2027 11:00 (in 3d 6h)
```

*Beispielausgabe aus den Testdaten.*

## Voraussetzungen

- **CLI:** macOS oder Linux, ein C-Compiler und `make`. Hermes und Kimi brauchen zusätzlich `curl`.
- **App:** Apple Silicon, macOS 12 oder neuer. Zum Bauen brauchst du Xcode oder die Command Line Tools (`xcode-select --install`).
- **Tests:** `python3`

Für jeden Dienst muss die zugehörige CLI auf demselben Gerät installiert und angemeldet sein:

| Dienst | CLI | Anmeldung |
|---|---|---|
| Claude | `claude` | einmal starten und anmelden |
| ChatGPT | `codex` | `codex login` |
| Gemini | `agy` ab 1.5.22 | `agy login` |
| Hermes | `hermes` | `hermes auth` |
| Kimi | `kimi` | `kimi login` |

## Bauen

```sh
git clone git@github.com:henosch/aiquota.git
cd aiquota
./build.sh           # CLI und App (unter Linux nur die CLI)
./build.sh cli       # nur die CLI
./build.sh app       # nur die App
./build.sh --test    # bauen und mit nachgebauten CLIs testen, ohne echte Konten
```

Ein statisches Programm für Linux ARM64 baut `make arm64` per Cross-Compiler (Paket `gcc-aarch64-linux-gnu`).

## Benutzung

```sh
./aiquota                      # alle aktiven Dienste abfragen
./aiquota -n                   # ohne Farben, z. B. für Dateien
./aiquota -c meine.conf        # andere Config verwenden
./aiquota -d                   # zusätzlich Rohdaten von Gemini und Hermes
open build/AIQuota.app         # macOS-App
```

Exit-Codes: `0` alles abgefragt, `1` mindestens ein Dienst fehlgeschlagen, `2` Config-Fehler.

Die App ist ad hoc signiert und nicht notarisiert, also für den Mac gedacht, auf dem du sie baust.

## Konfiguration

Die CLI nimmt die mit `-c` angegebene Datei, sonst `aiquota.conf` neben dem Programm, sonst `~/.config/aiquota.conf`. Eine Config im aktuellen Verzeichnis wird absichtlich ignoriert, weil sie bestimmt, welche Programme gestartet werden.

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

| Schlüssel | Bedeutung |
|---|---|
| `timeout` | Sekunden, die ein Dienst höchstens brauchen darf (1 bis 600) |
| `enabled` | `yes` oder `no` |
| `command` | Programm, bei Bedarf mit Pfad. `ssh meinpc claude` geht auch, nur nicht bei Kimi |
| `home` | Ordner mit dem Login, z. B. für ein Zweitkonto |
| `plan` | Tarifname für Gemini, weil `agy` keinen liefert. Hier den eigenen eintragen |
| `provider`, `auth_file` | nur Hermes: Modell-Anbieter und Login-Datei |

Die App liest die Kopie der `aiquota.conf` in ihrem Paket. Zum Ändern die Datei im Projekt bearbeiten und `./build.sh app` neu ausführen. Direktes Bearbeiten im App-Paket macht die Signatur ungültig.

## Sicherheit

- In der Config stehen keine Passwörter oder API-Keys.
- aiquota erneuert selbst keine Tokens, das bleibt Sache der offiziellen CLIs.
- Tokens für Hermes und Kimi gehen über stdin an `curl` und stehen deshalb nicht in der Prozessliste.

## Grenzen

- Die meisten Abos nennen nur Prozentwerte, keine Tokenzahlen. Was ein Anbieter nicht meldet, schätzt aiquota nicht.
- Das Programm hängt von der Ausgabe der CLIs ab. Ein CLI-Update kann eine Abfrage kaputt machen.

Dies ist ein privates Projekt ohne Verbindung zu den Anbietern.

## Tags

#ki #ai #claude #chatgpt #codex #gemini #antigravity #hermes #kimi #kontingent #quota #ratelimit #cli #c #swift #swiftui #macos #applesilicon #linux #arm64

## Lizenz

[MIT](LICENSE)
