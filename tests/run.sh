#!/bin/sh
# Testet aiquota mit nachgebauten CLIs, ohne echte Konten.  Aufruf: tests/run.sh [Programm]
D=$(cd "$(dirname "$0")" && pwd); M=$D/mock; BIN=${1:-$D/../aiquota}
T=$(mktemp -d); python3 -I "$M/srv.py" & SRV=$!
trap 'kill $SRV 2>/dev/null; rm -rf "$T"' EXIT
sleep 1; bad=0
H="[hermes]
url=http://127.0.0.1:18765
auth_file=$M"
# check NAME EXITCODE CONFIG TEXT...
check() {
    n=$1; rc=$2; printf '%s\n' "$3" > "$T/$n.conf"; shift 3
    "$BIN" -d -n -c "$T/$n.conf" > "$T/$n.out" 2>&1; got=$?; ok=1
    [ $got = $rc ] || { ok=0; echo "  $n: Exit-Code $got statt $rc"; }
    for t; do grep -qF -- "$t" "$T/$n.out" || { ok=0; echo "  $n: fehlt: $t"; }; done
    [ $ok = 1 ] && echo "ok     $n" || { echo "FEHLER $n"; bad=1; }
}
check claude 0 "[claude]
command=$M/claude" "Tarif: pro" "49.0 / 100 %" "LIMIT ERREICHT" "02.01."
"$BIN" -c "$T/claude.conf" | grep -q "$(printf '\033')\[" || { echo "FEHLER: keine Farben ohne Terminal"; bad=1; }
"$BIN" -n -c "$T/claude.conf" | grep -q "$(printf '\033')" && { echo "FEHLER: Farben trotz -n"; bad=1; }
check claude-verbose 0 "[claude]
command=$M/claude-verbose" "49.0 / 100 %"
check claude-login 1 "[claude]
command=$M/nologin" "Not logged in"
check claude-kaputt 1 "[claude]
command=$M/bad" "kaputt"
check codex 0 "[chatgpt]
command=$M/codex" "Tarif: plus" "37.0 / 100 %" "40.00 / 100.00 Credits"
check timeout 1 "timeout=2
[chatgpt]
command=$M/hang" "Zeitlimit"
check gemini 0 "[gemini]
command=$M/agy
plan = Google AI Pro (Test)" "Tarif: Google AI Pro (Test)" "62.3 / 100 %" "keine Angabe"
grep -q "^  Claude and GPT" "$T/gemini.out" && { echo "FEHLER: Claude-Gruppe bei Gemini angezeigt"; bad=1; }
grep -E '^  (5 Stunden|Woche)' "$T/gemini.out" | head -1 | grep -q '5 Stunden' || { echo "FEHLER: 5 Stunden steht nicht zuerst"; bad=1; }
check fehlt 1 "[gemini]
command=/nix/da" "No such file"
check hermes 0 "$H/ok.json" "Heute" "25.5 / 100 %" "Woche" "50.0 / 100 %" "Monat" "Grosse Modelle (Monat)" "6.50 / 22.00 USD"
check hermes-gesperrt 0 "$H/lock.json" "GESPERRT" "PAUSIERT"
check hermes-401 1 "$H/old.json" "HTTP 401"
check hermes-token 1 "$H/evil.json" "ungueltiges Format"
check hermes-cli 0 "[hermes]
provider=openai-codex
command=$M/hermes" "Sitzung" "37.0 / 100 %"
check kimi 0 "[kimi]
command=$M/kimi" "30.0 / 100 %" "5.00 von 10.00 CNY"
check kimi-leer 1 "[kimi]
command=$M/kimi-leer" "kein verwaltetes Kontingent"
check kimi-login 1 "[kimi]
command=$M/kimi
home=/x/bad" "Authorization failed"
check kimi-alt 0 "[kimi]
command=$M/kimi-old" "22.5 / 100 %" "in 2d 3h" "wieder frei: in 1h 5m" "5.00 von 10.00 CNY"
mkdir "$T/logs"; cp "$M/ok.json" "$T/"
printf '%s,1 ERROR x: ChatGPT plan sharing limit reached. Manage\n2020-01-01 00:00:00,1 ERROR RESOURCE_EXHAUSTED\n' "$(date '+%Y-%m-%d %H:%M:%S')" > "$T/logs/errors.log"
check hermes-log 0 "[hermes]
url=http://127.0.0.1:18765
auth_file=$T/ok.json" "Hermes-Limit war erreicht" "25.5 / 100 %"
grep -q abgelehnt "$T/hermes-log.out" && { echo "FEHLER: alte Log-Meldung angezeigt"; bad=1; }
check config 2 "[foo]" "unbekannter Abschnitt"
grep -q GEHEIM "$T/hermes-gesperrt.out" "$T/claude.out" && { echo "FEHLER: -d zeigt Konto-ID"; bad=1; }
[ $bad = 0 ] && echo "Alle Tests bestanden"
exit $bad
