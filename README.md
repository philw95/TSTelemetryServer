# TSTelemetryServer Plus

Erweiterte Fassung von [TSTelemetryServer](https://github.com/OrkenWhite/TSTelemetryServer) (OrkenWhite):
ein Telemetrie-Plugin für *Euro Truck Simulator 2* und *American Truck Simulator*, das auf
TCP-Port **3101** einen Server startet und die Telemetrie als JSON an alle Clients sendet.

Läuft mit der **nativen Linux-Version**, unter **Proton/Wine** und unter **Windows**.

## Download

Fertige Dateien gibt es unter **Releases**:

| Datei | Für |
|---|---|
| `libTSTelemetryServer.dll` | Windows und Proton |
| `libTSTelemetryServer.so` | native Linux-Version |
| `TSTelemetryServer_channels.example.txt` | optionale Zusatzkanäle |

Die DLL ist statisch gelinkt und braucht unter Proton **keine** zusätzlichen MinGW-DLLs
(`libstdc++-6.dll` usw.). Der Build prüft das automatisch.

## Installation

1. Datei in den Plugin-Ordner des Spiels legen (Ordner `plugins` ggf. anlegen):
   - Windows/Proton: `<Spielordner>/bin/win_x64/plugins/`
   - native Linux-Version: `<Spielordner>/bin/linux_x64/plugins/`
2. Spiel starten und die Abfrage zu den SDK-Funktionen bestätigen.
3. Test: `python3 -c 'import socket; s=socket.create_connection(("127.0.0.1",3101)); print(s.recv(2000).decode())'`

Wer vorher die MinGW-DLLs (`libstdc++-6.dll`, `libwinpthread-1.dll`, `libgcc_s_seh-1.dll`)
neben die `eurotrucks2.exe` kopiert hat, kann sie mit dieser DLL wieder entfernen.

## Neu gegenüber dem Original

- **SCS SDK 1.16** (ETS2 Telemetrie 1.21 / ATS 1.08, Spielversion 1.61)
- **`mandatoryBreak`**: Zeit bis zur nächsten Pflichtpause in Spielminuten (neuer SDK-Kanal)
- **`configs`**: alle Konfigurationen ohne eigene Struktur, mit allen Attributen, z. B.
  - `configs.car_job`: Fahrzeugüberführungen (Ziel, Firma, Einnahme, Kundenwünsche, …)
  - `configs.bus_job`: Bus-Aufträge der Coaches-Erweiterung. SCS hat die Attribute noch
    nicht dokumentiert; sie erscheinen hier ungefiltert, sobald das Spiel sie liefert.
  - Leere Konfiguration (Auftrag beendet) entfernt den Eintrag wieder.
- **`extra`**: frei wählbare Zusatzkanäle aus `TSTelemetryServer_channels.txt`
  (siehe unten), z. B. um undokumentierte Bus-Kanäle zu testen
- **Gameplay-Events** übertragen jetzt auch Vektor-Attribute; neue Events wie
  `car_job.delivered` (mit `vehicle.damage`) und alle Bus-Events kommen ungefiltert an
- **Fehlerbehebungen**
  - MinGW-Build: doppelte Definition von `ssize_t`
  - Anhänger-Kanalnamen zeigten bei der Registrierung auf bereits freigegebenen Speicher
- **nlohmann/json** wird beim Build automatisch geladen, kein Submodul nötig
- **GitHub Actions** bauen DLL und .so bei jedem Push und veröffentlichen sie bei Tags `v*`

## Zusatzkanäle und Bus-Daten finden

Das SDK 1.16 kündigt Bus-Kanäle an, dokumentiert sie aber nicht. Einen Kanal für den
Türstatus gibt es in den Headern nicht. Ob das Spiel einen anbietet, lässt sich so prüfen:

```bash
tools/find_channel_names.sh ".../Euro Truck Simulator 2/bin/win_x64/eurotrucks2.exe" \
    > TSTelemetryServer_channels.txt
```

Die Datei neben die DLL legen und das Spiel starten. In `game.log.txt` steht dann für
jeden Namen `registered as <Typ>` (Kanal existiert) oder `not found`. Gefundene Kanäle
erscheinen in jedem Frame unter `extra`. Nicht gefundene Zeilen kann man löschen.

## Selbst bauen

### Windows-DLL unter Linux (MinGW)

```bash
cmake -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-win -j
```

Arch/CachyOS: `sudo pacman -S mingw-w64-gcc cmake`

### Linux

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

### Release veröffentlichen

```bash
git tag v1.0.0
git push origin v1.0.0
```

GitHub Actions baut dann beide Dateien und hängt sie an ein neues Release.

## JSON-Ausgabe

Jede Nachricht hat die Form `{"payloadType": "frame" | "gameplayEvent", "payload": {...}}`.
Ein Beispiel-Frame steht in `example_frame.json`, die Struktur in `include/telemetry_*.h`.

## Lizenz

LGPL-3.0 wie das Original, siehe `COPYING` und `COPYING.LESSER`.
Die Änderungen gegenüber dem Original sind in der Git-Historie nachvollziehbar.

Das SCS Telemetry SDK steht unter der MIT-Lizenz (`include/scs_sdk/LICENSE`),
nlohmann/json ebenfalls unter MIT.
